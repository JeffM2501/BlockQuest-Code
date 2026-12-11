// Quests over real ENet (docs/QUESTS.md): talk to an NPC, accept, make progress by talking to
// another, hand it in for the rewards; read an item for a quest; abandon; and the checks that
// keep accepting and handing in tied to the dialog the server sent.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/sim/BotClient.h"
#include "bq/script/ScriptHost.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/worldgen/WorldGenerator.h"

#include <glm/geometric.hpp>
#include <sol/sol.hpp>

#include <functional>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

// Quests just for these tests, next to the game's own: two for the dialog, one to visit each kind
// of POI, and one a script drives.
constexpr const char* kTestQuests = R"({"quests":[
  {"id":"test_visit_camp_small","name":"V","giver":{"npc":"town_guard"},"objectives":[{"visit":"camp_small"}]},
  {"id":"test_visit_crypt_entrance","name":"V","giver":{"npc":"town_guard"},"objectives":[{"visit":"crypt_entrance"}]},
  {"id":"test_visit_outpost","name":"V","giver":{"npc":"town_guard"},"objectives":[{"visit":"outpost"}]},
  {"id":"test_visit_ruined_tower","name":"V","giver":{"npc":"town_guard"},"objectives":[{"visit":"ruined_tower"}]},
  {"id":"test_visit_shrine","name":"V","giver":{"npc":"town_guard"},"objectives":[{"visit":"shrine"}]},
  {"id":"test_visit_wolf_den","name":"V","giver":{"npc":"town_guard"},"objectives":[{"visit":"wolf_den"}]},
  {"id":"test_visit2_camp_small","name":"V2","giver":{"npc":"town_guard"},"objectives":[{"visit":"camp_small","count":2}]},
  {"id":"test_visit2_crypt_entrance","name":"V2","giver":{"npc":"town_guard"},"objectives":[{"visit":"crypt_entrance","count":2}]},
  {"id":"test_visit2_outpost","name":"V2","giver":{"npc":"town_guard"},"objectives":[{"visit":"outpost","count":2}]},
  {"id":"test_visit2_ruined_tower","name":"V2","giver":{"npc":"town_guard"},"objectives":[{"visit":"ruined_tower","count":2}]},
  {"id":"test_visit2_shrine","name":"V2","giver":{"npc":"town_guard"},"objectives":[{"visit":"shrine","count":2}]},
  {"id":"test_visit2_wolf_den","name":"V2","giver":{"npc":"town_guard"},"objectives":[{"visit":"wolf_den","count":2}]},
  {"id":"test_party","name":"Together","giver":{"npc":"town_guard"},"turn_in":{"npc":"town_guard"},
   "objectives":[{"script":"test_shared","party":true},{"script":"test_mine"},{"talk":"town_guard"},{"talk":"trader_npc","party":false}]},
  {"id":"test_scripted","name":"Scripted","giver":{"npc":"town_guard"},"turn_in":{"npc":"town_guard"},"level":50,"requires":["test_report_in"],
   "objectives":[{"script":"test_bells","count":3},{"kill":"wolf","count":2},{"collect":"coal","count":99}],
   "rewards":{"gold":11,"gear":[{"gear":"sword","parts":{"hilt":"hilt:oak","blade":"blade:steel"},"affixes":["glowing"],"upgrade":2}]}},
  {"id":"test_report_in","name":"Report In","giver":{"npc":"town_guard"},"turn_in":{"npc":"town_guard"},
   "objectives":[{"talk":"trader_npc"}],"rewards":{"xp":10,"gold":7,"items":[{"item":"coal","count":3}]}},
  {"id":"test_read_me","name":"Read Me","giver":{"item":"weathered_letter"},"turn_in":{"npc":"town_guard"},
   "objectives":[{"collect":"weathered_letter"}],"rewards":{"gold":5}}]})";

struct Harness
{
    vfs::AssetSystem assets;
    std::optional<GameContent> content;
    JobSystem jobs;
    std::unique_ptr<sim::GameServer> server;
    std::vector<std::unique_ptr<sim::BotClient>> bots;
    Clock::time_point start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;
    u16 port;

    explicit Harness(u16 p) : port(p)
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        auto overlay = std::make_unique<vfs::MemoryFileSource>("test quests");
        overlay->addText("data/quests/zz_test.json", kTestQuests);
        assets.vfs.mount("assets", std::move(overlay), 1000);
        std::string err;
        content = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(content, err);
        REQUIRE(content->quests.find("test_report_in"));
        sim::GameServerConfig cfg;
        cfg.host.port = port;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content->contentHash;
        cfg.host.tickRate = 20;
        cfg.allowDebugSpawn = true;
        cfg.devCommands = true;
        cfg.devVendors = true;
        cfg.starterKit = sim::demoStarterKit();
        cfg.vfs = &assets.vfs;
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
    void settle(double s)
    {
        pumpUntil(s, [] { return false; });
    }
    net::ActionResult act(sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints = {}, std::vector<std::string> strs = {})
    {
        const u32 id = b.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(pumpUntil(5.0, [&] { return b.result(id).has_value(); }));
        settle(0.2);
        return *b.result(id);
    }
};

const net::QuestOffer::Entry* entry(const sim::BotClient& b, const std::string& quest)
{
    if (!b.questOffer()) return nullptr;
    for (const auto& e : b.questOffer()->entries)
        if (e.quest == quest) return &e;
    return nullptr;
}

const net::QuestLogState::Active* active(const sim::BotClient& b, const std::string& quest)
{
    if (!b.questLog()) return nullptr;
    for (const auto& a : b.questLog()->active)
        if (a.id == quest) return &a;
    return nullptr;
}

bool done(const sim::BotClient& b, const std::string& quest)
{
    return b.questLog() && std::find(b.questLog()->done.begin(), b.questLog()->done.end(), quest) != b.questLog()->done.end();
}

} // namespace

TEST_CASE("quests over the network: talk, accept, progress, hand in, read, abandon")
{
    Harness h(27270);
    auto& a = h.addBot("Quester", {-6.5f, 2.5f}); // the dev trader stands at (-6.5, 4.5)
    REQUIRE(h.pumpUntil(10.0, [&] { return a.connected() && a.character() && a.haveInventory() && a.questLog() && h.server->vendors().size() == 2; }));
    h.settle(0.5);
    net::NetId trader = 0;
    for (net::NetId v : h.server->vendors())
        if (const sim::Combatant* c = h.server->combatantOf(v); c && std::abs(c->position.x + 6.5f) < 0.6f) trader = v;
    REQUIRE(trader);
    glm::vec3 me{0.0f};
    for (const auto& p : h.server->players())
        if (p.id == a.entityId()) me = p.position;
    const net::NetId guard = h.server->spawnCreature("town_guard", me + glm::vec3(2.0f, 0.0f, 0.0f));
    const net::NetId farGuard = h.server->spawnCreature("town_guard", me + glm::vec3(30.0f, 0.0f, 0.0f));
    REQUIRE(guard);
    REQUIRE(farGuard);
    for (net::NetId g : {guard, farGuard}) h.server->combatantOf(g)->npc = true; // as town anchors spawn them
    h.settle(0.3);

    // Talking: the guard's quests, not too far away, and not a mob.
    CHECK_FALSE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(farGuard)}).ok);
    CHECK_FALSE(h.act(a, net::ActionKind::QuestAccept, {}, {"test_report_in"}).ok); // nothing was offered yet
    REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(guard)}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return entry(a, "test_report_in") != nullptr; }));
    CHECK(a.questOffer()->name == "Town Guard");
    CHECK(entry(a, "test_report_in")->state == net::QuestOfferState::Offer);
    CHECK_FALSE(h.act(a, net::ActionKind::QuestAccept, {}, {"test_read_me"}).ok); // not this giver's
    CHECK_FALSE(h.act(a, net::ActionKind::QuestComplete, {}, {"test_report_in"}).ok);
    REQUIRE(h.act(a, net::ActionKind::QuestAccept, {}, {"test_report_in"}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return active(a, "test_report_in") != nullptr; }));
    CHECK(active(a, "test_report_in")->progress == std::vector<u16>{0});
    CHECK_FALSE(h.act(a, net::ActionKind::QuestAccept, {}, {"test_report_in"}).ok); // already on it

    // Talking to the trader is the objective; it has no quests, so its shop opens instead.
    REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(trader)}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return active(a, "test_report_in") && active(a, "test_report_in")->progress == std::vector<u16>{1}; }));
    CHECK(h.pumpUntil(2.0, [&] { return a.vendor().has_value(); }));
    CHECK_FALSE(h.act(a, net::ActionKind::QuestComplete, {}, {"test_report_in"}).ok); // the trader isn't who it goes back to

    // Back to the guard: ready to hand in.
    const u64 gold = h.server->goldOf(a.entityId());
    const u32 coal = h.server->inventoryOf(a.entityId())->count("coal");
    REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(guard)}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return entry(a, "test_report_in") && entry(a, "test_report_in")->state == net::QuestOfferState::TurnIn; }));
    REQUIRE(h.act(a, net::ActionKind::QuestComplete, {}, {"test_report_in"}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return done(a, "test_report_in"); }));
    CHECK_FALSE(active(a, "test_report_in"));
    CHECK(h.server->goldOf(a.entityId()) == gold + 7);
    CHECK(h.server->inventoryOf(a.entityId())->count("coal") == coal + 3);
    CHECK_FALSE(h.act(a, net::ActionKind::QuestComplete, {}, {"test_report_in"}).ok); // only once
    REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(guard)}).ok);
    h.settle(0.2);
    CHECK_FALSE(entry(a, "test_report_in")); // done: not offered again

    // An item gives a quest: read it from the bag.
    Inventory* inv = h.server->inventoryOf(a.entityId());
    REQUIRE(inv);
    REQUIRE(inv->add({"weathered_letter", "", 1}, h.content->items) == 0);
    h.settle(0.3);
    int slot = -1;
    for (int i = 0; i < kInventorySlots && slot < 0; ++i)
        if (const auto* st = std::get_if<ItemStack>(&inv->at(i)); st && st->item == "weathered_letter") slot = i;
    REQUIRE(slot >= 0);
    CHECK_FALSE(h.act(a, net::ActionKind::UseItem, {static_cast<i32>(slot == 0 ? 1 : 0)}).ok); // not that slot
    REQUIRE(h.act(a, net::ActionKind::UseItem, {slot}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return entry(a, "test_read_me") != nullptr; }));
    CHECK(a.questOffer()->source == static_cast<u8>(QuestSourceKind::Item));
    REQUIRE(h.act(a, net::ActionKind::QuestAccept, {}, {"test_read_me"}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return active(a, "test_read_me") != nullptr; }));
    CHECK(h.act(a, net::ActionKind::QuestAbandon, {}, {"test_read_me"}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return active(a, "test_read_me") == nullptr; }));
    CHECK_FALSE(h.act(a, net::ActionKind::QuestAbandon, {}, {"test_read_me"}).ok);

    // Read it again, take it to the guard: the letter is handed over.
    REQUIRE(h.act(a, net::ActionKind::UseItem, {slot}).ok);
    REQUIRE(h.act(a, net::ActionKind::QuestAccept, {}, {"test_read_me"}).ok);
    REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(guard)}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return entry(a, "test_read_me") && entry(a, "test_read_me")->state == net::QuestOfferState::TurnIn; }));
    REQUIRE(h.act(a, net::ActionKind::QuestComplete, {}, {"test_read_me"}).ok);
    CHECK(h.pumpUntil(2.0, [&] { return done(a, "test_read_me"); }));
    CHECK(inv->count("weathered_letter") == 0);
}

TEST_CASE("quests over the network: visit objectives, and scripts give, advance, check and complete quests")
{
    Harness h(27271);
    // A POI near the origin (any kind): the bot arrives in the middle of it.
    const StampPlacer& placer = h.server->generator().placer();
    std::optional<PlacedStamp> poi;
    for (i32 r = 0; r <= 4 && !poi; ++r)
        for (i32 rz = -r; rz <= r && !poi; ++rz)
            for (i32 rx = -r; rx <= r && !poi; ++rx)
                if (auto p = placer.placementInRegion(rx, rz); p && h.content->quests.find("test_visit_" + p->stamp->meta.id)) poi = p;
    REQUIRE(poi);
    const std::string here = poi->stamp->meta.id;
    const std::string elsewhere = here == "shrine" ? "outpost" : "shrine";
    const glm::vec2 centre{static_cast<float>(poi->minX) + static_cast<float>(poi->sizeX) * 0.5f, static_cast<float>(poi->minZ) + static_cast<float>(poi->sizeZ) * 0.5f};
    auto& a = h.addBot("Visitor", centre);
    REQUIRE(h.pumpUntil(10.0, [&] { return a.connected() && a.character() && a.questLog(); }));
    h.settle(0.5);
    script::ScriptHost& lua = *h.server->scripts();
    const double me = static_cast<double>(a.entityId());
    lua.lua()["me"] = me;
    sol::table out = lua.lua().create_table();
    lua.lua()["out"] = out;
    // runString gives each chunk its own environment: its assignments land in `out` instead.
    auto run = [&](const std::string& src)
    {
        const auto err = lua.runString("local _ENV = setmetatable({}, {__index = _ENV, __newindex = out})\n" + src, "test");
        CHECK_MESSAGE(!err, src << ": " << err.value_or(""));
    };

    // Visit: standing in the POI counts for its kind, not for another.
    run("ok1 = bq.quests.give(me, 'test_visit_" + here + "'); ok2 = bq.quests.give(me, 'test_visit_" + elsewhere + "'); ok3 = bq.quests.give(me, 'test_visit2_" + here + "')");
    CHECK(out["ok1"].get<bool>());
    CHECK(out["ok2"].get<bool>());
    CHECK(h.pumpUntil(3.0, [&] { return done(a, "test_visit_" + here); })); // no turn_in: completes by itself
    // Two different places of the kind: standing in this one counts once, however long you stay.
    CHECK(out["ok3"].get<bool>());
    CHECK(h.pumpUntil(3.0, [&] { return active(a, "test_visit2_" + here) && active(a, "test_visit2_" + here)->progress == std::vector<u16>{1}; }));
    h.settle(1.0);
    CHECK(active(a, "test_visit_" + elsewhere));
    CHECK(active(a, "test_visit_" + elsewhere)->progress == std::vector<u16>{0});
    CHECK(active(a, "test_visit2_" + here)->progress == std::vector<u16>{1});

    // give skips level and requires, and refuses what's in the log or done.
    run("g1, why1 = bq.quests.give(me, 'test_scripted'); g2, why2 = bq.quests.give(me, 'test_scripted'); g3, why3 = bq.quests.give(me, 'test_visit_" + here + "')");
    CHECK(out["g1"].get<bool>());
    CHECK_FALSE(out["g2"].get<bool>());
    CHECK(out["why2"].get<std::string>() == "already on it");
    CHECK_FALSE(out["g3"].get<bool>());
    CHECK(out["why3"].get<std::string>() == "already done");
    REQUIRE(h.pumpUntil(2.0, [&] { return active(a, "test_scripted") != nullptr; }));

    // Script objectives: advance by key, clamped at the count; other keys do nothing.
    run("s0 = bq.quests.status(me, 'test_scripted'); a1 = bq.quests.advance(me, 'test_bells'); a2 = bq.quests.advance(me, 'nobody_uses_this'); "
        "a3 = bq.quests.advance(me, 'test_bells', 5); a4 = bq.quests.advance(me, 'test_bells')");
    CHECK(out["s0"].get<std::string>() == "active");
    CHECK(out["a1"].get<bool>());
    CHECK_FALSE(out["a2"].get<bool>());
    CHECK(out["a3"].get<bool>());
    CHECK_FALSE(out["a4"].get<bool>()); // already at 3
    CHECK(h.pumpUntil(2.0, [&] { return active(a, "test_scripted") && active(a, "test_scripted")->progress == std::vector<u16>{3, 0, 0}; }));

    // setProgress any kind but collect; progress reads every objective (collect: the bag).
    run("p1 = bq.quests.setProgress(me, 'test_scripted', 2, 7); p2 = bq.quests.setProgress(me, 'test_scripted', 3, 99); "
        "pr = bq.quests.progress(me, 'test_scripted'); none = bq.quests.progress(me, 'test_report_in') == nil; info = bq.quests.info('test_scripted')");
    CHECK(out["p1"].get<bool>());
    CHECK_FALSE(out["p2"].get<bool>());
    sol::table pr = out["pr"];
    CHECK(pr.size() == 3);
    CHECK(pr[1].get<int>() == 3);
    CHECK(pr[2].get<int>() == 2); // clamped to the kill count
    CHECK(pr[3].get<int>() == static_cast<int>(h.server->inventoryOf(a.entityId())->count("coal")));
    CHECK(out["none"].get<bool>()); // not on it: nil
    sol::table info = out["info"];
    CHECK(info["name"].get<std::string>() == "Scripted");
    CHECK(info["objectives"][1]["kind"].get<std::string>() == "script");
    CHECK(info["objectives"][2]["text"].get<std::string>() == "Kill Wolf");

    // complete hands it in anywhere, unmet collect and all, takes nothing, and gives the rewards.
    const u64 gold = h.server->goldOf(a.entityId());
    const u32 coal = h.server->inventoryOf(a.entityId())->count("coal");
    run("c1, cwhy = bq.quests.complete(me, 'test_scripted'); c2 = bq.quests.complete(me, 'test_scripted'); s1 = bq.quests.status(me, 'test_scripted')");
    CHECK(out["c1"].get<bool>());
    CHECK_FALSE(out["c2"].get<bool>());
    CHECK(out["s1"].get<std::string>() == "done");
    CHECK(h.server->goldOf(a.entityId()) == gold + 11);
    CHECK(h.server->inventoryOf(a.entityId())->count("coal") == coal);
    // The gear reward: built as the file says, parts in the template's order, with a fresh uid.
    const GearInstance* sword = nullptr;
    for (int i = 0; i < kInventorySlots; ++i)
        if (const auto* g = std::get_if<GearInstance>(&h.server->inventoryOf(a.entityId())->at(i)); g && g->gear == "sword") sword = g;
    REQUIRE(sword);
    CHECK(sword->uid != 0);
    CHECK(sword->upgrade == 2);
    CHECK(sword->affixes == std::vector<std::string>{"glowing"});
    REQUIRE(sword->parts.size() == 2);
    CHECK(sword->parts[0] == GearPartInstance{"blade", "blade", "steel"});
    CHECK(sword->parts[1] == GearPartInstance{"hilt", "hilt", "oak"});
    CHECK(gearName(*sword, h.content->items) == "Glowing Steel Sword +2");
    CHECK(h.pumpUntil(2.0, [&] { return done(a, "test_scripted"); }));

    // abandon; unknown quests are script errors, unknown players aren't.
    run("ab1 = bq.quests.abandon(me, 'test_visit_" + elsewhere + "'); ab2 = bq.quests.abandon(me, 'test_visit_" + elsewhere + "'); "
        "gone = bq.quests.give(999999, 'test_scripted'); st = bq.quests.status(999999, 'test_scripted')");
    CHECK(out["ab1"].get<bool>());
    CHECK_FALSE(out["ab2"].get<bool>());
    CHECK_FALSE(out["gone"].get<bool>());
    CHECK(out["st"].get<std::string>() == "none");
    CHECK(lua.runString("bq.quests.give(me, 'no_such_quest')", "test").has_value());
    CHECK(lua.runString("bq.quests.setProgress(me, 'test_scripted', 4, 1)", "test").has_value());
    CHECK(lua.runString("bq.quests.advance(me, 'test_bells', 0)", "test").has_value());
    CHECK(h.pumpUntil(2.0, [&] { return !active(a, "test_visit_" + elsewhere); }));
}

TEST_CASE("quests over the network: party members nearby share the objectives that say so")
{
    Harness h(27272);
    auto& a = h.addBot("Lead", {-6.5f, 2.5f}); // the dev trader stands at (-6.5, 4.5)
    auto& b = h.addBot("Mate", {-5.5f, 2.5f});
    auto& c = h.addBot("Solo", {-7.5f, 2.5f}); // right there, but not in the party
    REQUIRE(h.pumpUntil(10.0, [&] { return a.questLog() && b.questLog() && c.questLog() && h.server->vendors().size() == 2; }));
    h.settle(0.5);
    REQUIRE(h.act(a, net::ActionKind::PartyInvite, {}, {"mate"}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return b.partyInvite().has_value(); }));
    REQUIRE(h.act(b, net::ActionKind::PartyRespond, {1}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return a.party() && b.party() && a.party()->members.size() == 2; }));

    script::ScriptHost& lua = *h.server->scripts();
    lua.lua()["a"] = static_cast<double>(a.entityId());
    lua.lua()["b"] = static_cast<double>(b.entityId());
    lua.lua()["c"] = static_cast<double>(c.entityId());
    for (const char* who : {"a", "b", "c"})
        REQUIRE_FALSE(lua.runString(std::string("assert(bq.quests.give(") + who + ", 'test_party'))", "test").has_value());
    REQUIRE(h.pumpUntil(2.0, [&] { return active(a, "test_party") && active(b, "test_party") && active(c, "test_party"); }));

    // Lead reports both script steps and talks to a guard and to the trader.
    REQUIRE_FALSE(lua.runString("assert(bq.quests.advance(a, 'test_shared')); assert(bq.quests.advance(a, 'test_mine'))", "test").has_value());
    glm::vec3 me{0.0f};
    for (const auto& p : h.server->players())
        if (p.id == a.entityId()) me = p.position;
    const net::NetId guard = h.server->spawnCreature("town_guard", me + glm::vec3(2.0f, 0.0f, 0.0f));
    REQUIRE(guard);
    h.server->combatantOf(guard)->npc = true;
    h.settle(0.3);
    REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(guard)}).ok);
    net::NetId trader = 0;
    for (net::NetId v : h.server->vendors())
        if (const sim::Combatant* cc = h.server->combatantOf(v); cc && std::abs(cc->position.x + 6.5f) < 0.6f) trader = v;
    REQUIRE(trader);
    REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(trader)}).ok);

    const std::vector<u16> lead{1, 1, 1, 1}, mate{1, 0, 1, 0}, solo{0, 0, 0, 0};
    CHECK(h.pumpUntil(2.0, [&] { return active(a, "test_party")->progress == lead; }));
    CHECK(h.pumpUntil(2.0, [&] { return active(b, "test_party")->progress == mate; })); // shared: the script step that says so, and talk
    h.settle(0.3);
    CHECK(active(c, "test_party")->progress == solo);

    // Mate's own talk to the trader still counts for Mate.
    REQUIRE(h.act(b, net::ActionKind::Talk, {static_cast<i32>(trader)}).ok);
    CHECK(h.pumpUntil(2.0, [&] { return active(b, "test_party")->progress == std::vector<u16>{1, 0, 1, 1}; }));
}
