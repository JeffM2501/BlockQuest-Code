// Stage 15 milestone 6: party loot modes and the group loot box (docs/SOCIAL.md#loot-modes):
// protocol v24 round trips, and over real ENet: Group (the looter, the gold split, the box, votes,
// rolls, the timeout, mail when the bag is full) and Personal (a pool each).
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/net/ItemMessages.h"
#include "bq/net/SocialMessages.h"
#include "bq/script/ScriptHost.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <algorithm>
#include <format>
#include <functional>
#include <sol/sol.hpp>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

struct LootHarness
{
    vfs::AssetSystem assets;
    std::optional<GameContent> content;
    JobSystem jobs;
    std::unique_ptr<sim::GameServer> server;
    std::vector<std::unique_ptr<sim::BotClient>> bots;
    Clock::time_point start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;
    u16 port = 0;

    LootHarness(u16 p, const std::function<void(sim::GameServerConfig&)>& tweak)
        : port(p)
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        content = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(content, err);
        sim::GameServerConfig cfg;
        cfg.host.port = port;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content->contentHash;
        cfg.host.tickRate = 20;
        cfg.allowDebugSpawn = true;
        cfg.devCommands = true;
        cfg.vfs = &assets.vfs;
        tweak(cfg);
        server = std::make_unique<sim::GameServer>(*content, 1337, jobs, cfg);
        REQUIRE(server->start());
    }
    sim::BotClient& addBot(const char* name, glm::vec2 spawn)
    {
        sim::BotConfig b;
        b.port = port;
        b.name = name;
        b.contentHash = content->contentHash;
        b.streamRadius = 2;
        b.stationary = true;
        b.spawn = spawn;
        bots.push_back(std::make_unique<sim::BotClient>(b));
        REQUIRE(bots.back()->start());
        return *bots.back();
    }
    bool pumpUntil(double timeout, const std::function<bool()>& done)
    {
        const double until = secondsSince(start) + timeout;
        while (secondsSince(start) < until)
        {
            const double now = secondsSince(start);
            server->service(now, tick);
            if (now >= nextTick)
            {
                server->tick(tick++, now);
                nextTick += 0.05;
            }
            for (auto& b : bots) b->update(now);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
    void settle(double seconds)
    {
        pumpUntil(seconds, []
        { return false; });
    }
    net::ActionResult act(sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints = {}, std::vector<std::string> strs = {})
    {
        const u32 id = b.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        return *b.result(id);
    }
};

bool chatHas(const sim::BotClient& b, std::string_view text)
{
    for (const auto& m : b.chat())
        if (m.text.find(text) != std::string::npos) return true;
    return false;
}

int uniques(const sim::BotClient& b, std::string_view affix)
{
    int n = 0;
    for (int i = 0; i < kInventorySlots; ++i)
        if (const auto* g = std::get_if<GearInstance>(&b.inventory().at(i)); g && !g->affixes.empty() && g->affixes[0] == affix) ++n;
    return n;
}

} // namespace

TEST_CASE("Group loot protocol (v24): party loot mode and looter, and the loot box, round trip")
{
    net::PartyState ps;
    ps.partyId = 7;
    ps.lootMode = net::LootMode::Personal;
    net::PartyMember a;
    a.name = "Alice";
    a.leader = true;
    net::PartyMember b;
    b.name = "Bob";
    b.looter = true;
    ps.members = {a, b};
    const auto pd = net::decodePartyState(net::encode(ps));
    REQUIRE(pd);
    CHECK(pd->lootMode == net::LootMode::Personal);
    CHECK_FALSE(pd->members[0].looter);
    CHECK(pd->members[1].looter);

    net::GroupLootState st;
    net::GroupLootBox box;
    box.id = 3;
    box.title = "Greyjaw";
    box.timeLeft = 42.5f;
    box.voters = 4;
    GearInstance g;
    g.uid = 99;
    g.gear = "ring";
    g.affixes = {"greyjaws"};
    box.items.push_back({1, g, net::LootVote::Need, 2});
    box.items.push_back({2, ItemStack{"ruby", {}, 1}, net::LootVote::None, 0});
    st.boxes.push_back(box);
    const auto d = net::decodeGroupLootState(net::encode(st));
    REQUIRE(d);
    REQUIRE(d->boxes.size() == 1);
    CHECK(d->boxes[0].id == 3);
    CHECK(d->boxes[0].title == "Greyjaw");
    CHECK(d->boxes[0].timeLeft == doctest::Approx(42.5f));
    CHECK(d->boxes[0].voters == 4);
    REQUIRE(d->boxes[0].items.size() == 2);
    CHECK(std::get<GearInstance>(d->boxes[0].items[0].content) == g);
    CHECK(d->boxes[0].items[0].mine == net::LootVote::Need);
    CHECK(d->boxes[0].items[0].votes == 2);
    CHECK(std::get<ItemStack>(d->boxes[0].items[1].content).item == "ruby");
    // An empty state (no boxes) is how the window closes.
    CHECK(net::decodeGroupLootState(net::encode(net::GroupLootState{}))->boxes.empty());
    // A vote past Need is refused.
    auto bad = net::encode(st);
    bad[bad.size() - 2] = 9; // the second item's vote
    CHECK_FALSE(net::decodeGroupLootState(bad));
}

TEST_CASE("Group loot (Stage 15 milestone 6, ENet): the looter, the gold split, Need beats Greed, timeouts, mail when full, Personal pools")
{
    LootHarness h(27366, [](sim::GameServerConfig& cfg)
    {
        cfg.rareUniqueChance = 1.0; // Greyjaw always drops its unique (a box item)
        cfg.groupLootSeconds = 4.0;
    });
    auto& lead = h.addBot("Lead", {0.5f, 0.5f});
    auto& mate = h.addBot("Mate", {2.5f, 0.5f});
    REQUIRE(h.pumpUntil(15.0, [&]
    { return lead.character() && mate.character() && lead.self().maxHealth > 0 && mate.self().maxHealth > 0; }));
    REQUIRE(h.act(lead, net::ActionKind::PartyInvite, {}, {"Mate"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return mate.partyInvite().has_value(); }));
    REQUIRE(h.act(mate, net::ActionKind::PartyRespond, {1}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return lead.party() && lead.party()->members.size() == 2 && mate.party() && mate.party()->members.size() == 2; }));

    // New parties loot as a Group, the leader looting; only the leader changes it.
    CHECK(lead.party()->lootMode == net::LootMode::Group);
    for (const auto& m : lead.party()->members) CHECK(m.looter == (m.name == "Lead"));
    const auto notLeader = h.act(mate, net::ActionKind::PartyLootMode, {static_cast<i32>(net::LootMode::FreeForAll)});
    CHECK_FALSE(notLeader.ok);
    CHECK(notLeader.message == "Only the party leader can do that");

    auto kill = [&](const char* creature)
    {
        const glm::vec3 at = h.server->combatantOf(lead.entityId())->position + glm::vec3(1.5f, 0.0f, 0.0f);
        const net::NetId id = h.server->spawnCreature(creature, at);
        REQUIRE(id);
        h.server->debugKill(id, lead.entityId());
        h.server->debugTeleport(mate.entityId(), at + glm::vec3(0.0f, 0.5f, 1.0f));
        return id;
    };

    // Stage 15 milestone 12: scripts hear the box open and each roll.
    sol::state& lua = h.server->scripts()->lua();
    lua["gl"] = lua.create_table_with("opened", lua.create_table(), "rolled", lua.create_table()); // chunks run in their own environment
    REQUIRE_FALSE(h.server->scripts()->runString(R"(
        bq.events.on('OnLootBoxOpened', function(e) gl.opened[#gl.opened + 1] = e.creature .. ':' .. e.items .. ':' .. tostring(e.box > 0 and e.party > 0) end)
        bq.events.on('OnLootRolled', function(e) gl.rolled[#gl.rolled + 1] = e.winner_name .. ':' .. e.vote .. ':' .. tostring(e.item ~= '' and e.winner > 0 and e.roll >= 1 and e.roll <= 100) end)
    )", "test").has_value());
    sol::table gl = lua["gl"];

    // ---- Group: the gold is split at once, the unique goes to the box, only the looter loots ----
    const u64 leadGold = lead.gold(), mateGold = mate.gold();
    const net::NetId first = kill("greyjaw");
    REQUIRE(h.pumpUntil(5.0, [&]
    { return lead.groupLoot().size() == 1 && mate.groupLoot().size() == 1; }));
    const net::GroupLootBox box = mate.groupLoot().front();
    CHECK(box.title == "Old Greyjaw");
    CHECK(box.voters == 2);
    CHECK(box.timeLeft > 3.0f);
    const auto gear = std::find_if(box.items.begin(), box.items.end(), [](const net::GroupLootEntry& e)
    { return std::holds_alternative<GearInstance>(e.content); });
    REQUIRE(gear != box.items.end());
    CHECK(std::get<GearInstance>(gear->content).affixes.front() == "greyjaws");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return lead.gold() > leadGold && mate.gold() > mateGold; }));
    CHECK(lead.gold() - leadGold >= mate.gold() - mateGold); // the looter takes the odd coin
    CHECK(lead.gold() - leadGold - (mate.gold() - mateGold) <= 1);
    CHECK(chatHas(mate, "Old Greyjaw dropped"));
    h.settle(0.5);
    const auto mateLoots = h.act(mate, net::ActionKind::LootCreature, {static_cast<i32>(first), 1});
    CHECK_FALSE(mateLoots.ok);
    CHECK(mateLoots.message == "Lead loots for the group");

    // Votes: Mate needs everything, Lead greeds: Need beats Greed, and the box closes at once.
    for (const auto& e : box.items)
    {
        CHECK(h.act(lead, net::ActionKind::LootVote, {static_cast<i32>(box.id), static_cast<i32>(e.id), static_cast<i32>(net::LootVote::Greed)}).ok);
        CHECK(h.act(mate, net::ActionKind::LootVote, {static_cast<i32>(box.id), static_cast<i32>(e.id), static_cast<i32>(net::LootVote::Need)}).ok);
    }
    REQUIRE(h.pumpUntil(3.0, [&]
    { return lead.groupLoot().empty() && mate.groupLoot().empty(); }));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return uniques(mate, "greyjaws") == 1; }));
    CHECK(uniques(lead, "greyjaws") == 0);
    CHECK(chatHas(lead, "Need rolls for"));
    CHECK(chatHas(lead, "Mate wins it."));
    REQUIRE(gl.get<sol::table>("opened").size() >= 1);
    CHECK(gl.get<sol::table>("opened").get<std::string>(1) == std::format("greyjaw:{}:true", box.items.size()));
    REQUIRE(gl.get<sol::table>("rolled").size() == box.items.size());
    for (size_t i = 1; i <= box.items.size(); ++i) CHECK(gl.get<sol::table>("rolled").get<std::string>(i) == "Mate:need:true");
    const auto late = h.act(lead, net::ActionKind::LootVote, {static_cast<i32>(box.id), static_cast<i32>(gear->id), static_cast<i32>(net::LootVote::Need)});
    CHECK_FALSE(late.ok);

    // Nobody votes: when time is up, it goes to the looter. Lead's bag is full: it comes by mail.
    h.server->debugFillBag(lead.entityId(), "cobblestone");
    kill("greyjaw");
    REQUIRE(h.pumpUntil(5.0, [&]
    { return lead.groupLoot().size() == 1; }));
    REQUIRE(h.pumpUntil(8.0, [&]
    { return lead.groupLoot().empty() && mate.groupLoot().empty(); }));
    CHECK(chatHas(lead, "Everyone passed on"));
    REQUIRE(h.pumpUntil(2.0, [&]
    {
        for (const auto& c : h.server->debugMailedItems("Lead"))
            if (const auto* g = std::get_if<GearInstance>(&c); g && g->affixes.front() == "greyjaws") return true;
        return false;
    }));

    // Another member as the looter: the leader names them.
    REQUIRE(h.act(lead, net::ActionKind::PartyLootMode, {static_cast<i32>(net::LootMode::Group)}, {"Mate"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    {
        for (const auto& m : lead.party()->members)
            if (m.looter) return m.name == "Mate";
        return false;
    }));
    CHECK(chatHas(lead, "Mate loots for the group"));

    // ---- Personal: each member near gets their own pool on the corpse ----
    REQUIRE(h.act(lead, net::ActionKind::PartyLootMode, {static_cast<i32>(net::LootMode::Personal)}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return mate.party()->lootMode == net::LootMode::Personal; }));
    CHECK(chatHas(mate, "Loot mode: Personal"));
    const u64 before = mate.gold();
    const net::NetId third = kill("greyjaw");
    h.settle(0.5);
    CHECK(lead.groupLoot().empty());
    const auto mine = h.act(mate, net::ActionKind::LootCreature, {static_cast<i32>(third), 1});
    REQUIRE_MESSAGE(mine.ok, mine.message);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return mate.gold() > before; })); // their own roll's gold, all of it
    CHECK(uniques(mate, "greyjaws") == 1); // the unique stayed in the killer's pool
    // Mate's pool is empty now, Lead's isn't: the corpse is still there for Lead (whose bag is full).
    const auto again = h.act(mate, net::ActionKind::LootCreature, {static_cast<i32>(third), 1});
    CHECK_FALSE(again.ok);
    CHECK(again.message == "Nothing here for you");
    CHECK(h.server->combatantOf(third) != nullptr);
}
