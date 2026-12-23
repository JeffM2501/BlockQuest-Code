// Stage 15 milestone 7: raids, ready checks and target markers (docs/SOCIAL.md#raids): protocol v25
// round trips, and over real ENet: forming a raid, inviting a party, raid chat, assistants, a raid
// ready check, raid and party markers, and the raid disbanding when a party leaves or breaks up.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/net/ItemMessages.h"
#include "bq/net/SocialMessages.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

struct RaidHarness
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
    sim::GameServerConfig config;

    RaidHarness(u16 p, const std::function<void(sim::GameServerConfig&)>& tweak)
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
        config = cfg;
        startServer();
    }
    void startServer()
    {
        server = std::make_unique<sim::GameServer>(*content, 1337, jobs, config);
        REQUIRE(server->start());
    }
    void restart()
    {
        server->shutdown();
        server.reset();
        bots.clear();
        startServer();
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

bool heard(const sim::BotClient& b, net::ChatChannel ch, std::string_view text)
{
    for (const auto& m : b.chat())
        if (m.channel == ch && m.text.find(text) != std::string::npos) return true;
    return false;
}

size_t raidSize(const sim::BotClient& b)
{
    size_t n = 0;
    if (b.raid())
        for (const auto& p : b.raid()->parties) n += p.members.size();
    return n;
}

net::TargetMarker markOn(const sim::BotClient& b, net::NetId e)
{
    for (const auto& m : b.markers())
        if (m.entity == e) return m.marker;
    return net::TargetMarker::None;
}

} // namespace

TEST_CASE("Raid protocol (v25): raid state, ready checks, markers, raid invites and raid chat round trip")
{
    net::RaidState rs;
    rs.raidId = 4;
    rs.leader = "Ann";
    for (u32 id : {10u, 11u})
    {
        net::PartyState ps;
        ps.partyId = id;
        net::PartyMember lead;
        lead.name = id == 10 ? "Ann" : "Ben";
        lead.leader = true;
        net::PartyMember other;
        other.name = id == 10 ? "Cal" : "Dee";
        other.assistant = id == 11;
        ps.members = {lead, other};
        rs.parties.push_back(ps);
    }
    const auto r = net::decodeRaidState(net::encode(rs));
    REQUIRE(r);
    CHECK(r->raidId == 4);
    CHECK(r->leader == "Ann");
    REQUIRE(r->parties.size() == 2);
    CHECK(r->parties[1].members[1].name == "Dee");
    CHECK(r->parties[1].members[1].assistant);
    CHECK_FALSE(r->parties[0].members[1].assistant);
    CHECK(net::decodeRaidState(net::encode(net::RaidState{}))->raidId == 0);

    net::ReadyCheckState rc;
    rc.from = "Ann";
    rc.timeLeft = 12.0f;
    rc.answers = {{"Ann", net::ReadyAnswer::Ready}, {"Ben", net::ReadyAnswer::NotReady}, {"Cal", net::ReadyAnswer::Waiting}};
    const auto c = net::decodeReadyCheckState(net::encode(rc));
    REQUIRE(c);
    CHECK(c->from == "Ann");
    CHECK_FALSE(c->done);
    REQUIRE(c->answers.size() == 3);
    CHECK(c->answers[1].answer == net::ReadyAnswer::NotReady);
    CHECK(c->answers[2].answer == net::ReadyAnswer::Waiting);

    net::MarkerState ms;
    ms.marks = {{7, net::TargetMarker::Skull}, {9, net::TargetMarker::Diamond}};
    const auto m = net::decodeMarkerState(net::encode(ms));
    REQUIRE(m);
    REQUIRE(m->marks.size() == 2);
    CHECK(m->marks[1].entity == 9);
    CHECK(m->marks[1].marker == net::TargetMarker::Diamond);
    auto bad = net::encode(ms);
    bad.back() = 7; // no seventh marker
    CHECK_FALSE(net::decodeMarkerState(bad));
    CHECK(net::targetMarkerFromString("moon") == net::TargetMarker::Moon);
    CHECK(net::targetMarkerFromString("clear") == net::TargetMarker::None);
    CHECK_FALSE(net::targetMarkerFromString("heart"));

    const auto inv = net::decodePartyInvite(net::encode(net::PartyInvite{"Ann", true}));
    REQUIRE(inv);
    CHECK(inv->raid);
    const auto chat = net::decodeChatMessage(net::encode(net::ChatMessage{net::ChatChannel::Raid, "Ann", "", 0, "pull in 5"}));
    REQUIRE(chat);
    CHECK(chat->channel == net::ChatChannel::Raid);
}

TEST_CASE("Raids (Stage 15 milestone 7, ENet): forming, inviting a party, raid chat, assistants, a ready check, markers, disbanding")
{
    RaidHarness h(27367, [](sim::GameServerConfig&) {});
    auto& a1 = h.addBot("Arla", {0.5f, 0.5f});
    auto& a2 = h.addBot("Abner", {1.5f, 0.5f});
    auto& b1 = h.addBot("Bryn", {2.5f, 0.5f});
    auto& b2 = h.addBot("Bodo", {3.5f, 0.5f});
    auto& solo = h.addBot("Cass", {4.5f, 0.5f});
    REQUIRE(h.pumpUntil(15.0, [&]
    {
        for (auto* b : {&a1, &a2, &b1, &b2, &solo})
            if (!b->character() || b->self().maxHealth <= 0) return false;
        return true;
    }));
    auto pair = [&](sim::BotClient& lead, sim::BotClient& mate, const char* name)
    {
        REQUIRE(h.act(lead, net::ActionKind::PartyInvite, {}, {name}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return mate.partyInvite().has_value(); }));
        REQUIRE(h.act(mate, net::ActionKind::PartyRespond, {1}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return lead.party() && lead.party()->members.size() == 2; }));
    };
    pair(a1, a2, "Abner");
    pair(b1, b2, "Bodo");

    // Only party leaders form raids and bring their parties in.
    CHECK(h.act(a2, net::ActionKind::RaidForm).message == "Only the party leader can do that");
    CHECK(h.act(a1, net::ActionKind::RaidInvite, {}, {"Bodo"}).message.find("doesn't lead a party") != std::string::npos);
    CHECK(h.act(a1, net::ActionKind::RaidInvite, {}, {"Cass"}).message.find("doesn't lead a party") != std::string::npos);
    REQUIRE(h.act(a1, net::ActionKind::RaidInvite, {}, {"Bryn"}).ok); // forms the raid, then invites
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b1.partyInvite().has_value() && b1.partyInvite()->raid; }));
    CHECK(h.act(b2, net::ActionKind::RaidRespond, {1}).message == "No raid invite to answer");
    REQUIRE(h.act(b1, net::ActionKind::RaidRespond, {1}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return raidSize(a1) == 4 && raidSize(a2) == 4 && raidSize(b1) == 4 && raidSize(b2) == 4; }));
    CHECK(b2.raid()->leader == "Arla");
    CHECK(b2.raid()->parties.size() == 2);
    CHECK(b2.raid()->parties[0].members[0].name == "Arla"); // the leader's party first
    CHECK_FALSE(solo.raid());
    // Each party keeps its own members and party chat; raid chat reaches everyone.
    CHECK(b2.party()->members.size() == 2);
    b2.sendChat(net::ChatChannel::Raid, "tank here");
    b2.sendChat(net::ChatChannel::Party, "just us");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return heard(a2, net::ChatChannel::Raid, "tank here") && heard(b1, net::ChatChannel::Party, "just us"); }));
    h.settle(0.3);
    CHECK_FALSE(heard(a1, net::ChatChannel::Party, "just us"));
    CHECK_FALSE(heard(solo, net::ChatChannel::Raid, "tank here"));
    solo.sendChat(net::ChatChannel::Raid, "hello?");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return heard(solo, net::ChatChannel::System, "You're not in a raid."); }));

    // Assistants: the raid leader names them.
    CHECK(h.act(b1, net::ActionKind::RaidAssist, {1}, {"Bodo"}).message == "Only the raid leader can do that");
    REQUIRE(h.act(a1, net::ActionKind::RaidAssist, {1}, {"Bodo"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    {
        for (const auto& p : a2.raid()->parties)
            for (const auto& m : p.members)
                if (m.name == "Bodo") return m.assistant;
        return false;
    }));

    // A raid ready check: the raid leader or an assistant starts it; everyone answers.
    CHECK(h.act(b1, net::ActionKind::ReadyCheck).message == "Only the raid leader or an assistant can do that");
    REQUIRE(h.act(b2, net::ActionKind::ReadyCheck).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a1.readyCheck() && a2.readyCheck() && b1.readyCheck() && a1.readyCheck()->answers.size() == 4; }));
    CHECK(a1.readyCheck()->from == "Bodo");
    CHECK(a1.readyCheck()->timeLeft > 25.0f);
    CHECK(h.act(b2, net::ActionKind::ReadyCheck).message == "A ready check is already running");
    for (const auto& ans : a1.readyCheck()->answers) CHECK(ans.answer == (ans.name == "Bodo" ? net::ReadyAnswer::Ready : net::ReadyAnswer::Waiting));
    CHECK(h.act(a1, net::ActionKind::ReadyAnswer, {1}).ok);
    CHECK(h.act(a2, net::ActionKind::ReadyAnswer, {0}).ok);
    CHECK(h.act(b1, net::ActionKind::ReadyAnswer, {1}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b2.readyCheck() && b2.readyCheck()->done; }));
    CHECK(heard(a1, net::ChatChannel::System, "Ready check: not ready: Abner."));
    CHECK(h.act(a1, net::ActionKind::ReadyAnswer, {1}).message == "No ready check to answer");

    // Markers: the raid's (its leader and assistants) everyone in the raid sees; a party leader's
    // only their party sees. One symbol per creature, one creature per symbol.
    const glm::vec3 at = h.server->combatantOf(a1.entityId())->position;
    const net::NetId d1 = h.server->spawnCreature("training_dummy", at + glm::vec3(0.0f, 0.3f, -4.0f));
    const net::NetId d2 = h.server->spawnCreature("training_dummy", at + glm::vec3(3.0f, 0.3f, -4.0f));
    REQUIRE(d1);
    REQUIRE(d2);
    h.settle(0.5);
    CHECK(h.act(a2, net::ActionKind::SetMarker, {static_cast<i32>(d1), 1}).message.find("can mark targets") != std::string::npos);
    CHECK_FALSE(h.act(a1, net::ActionKind::SetMarker, {static_cast<i32>(a2.entityId()), 1}).ok); // not a player
    REQUIRE(h.act(a1, net::ActionKind::SetMarker, {static_cast<i32>(d1), static_cast<i32>(net::TargetMarker::Skull)}).ok);
    REQUIRE(h.act(b1, net::ActionKind::SetMarker, {static_cast<i32>(d2), static_cast<i32>(net::TargetMarker::Cross)}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return markOn(b2, d1) == net::TargetMarker::Skull && markOn(b2, d2) == net::TargetMarker::Cross && markOn(a2, d1) == net::TargetMarker::Skull; }));
    h.settle(0.3);
    CHECK(markOn(a2, d2) == net::TargetMarker::None); // Bryn's party's own marker
    // The skull moves: it leaves the first dummy.
    REQUIRE(h.act(b2, net::ActionKind::SetMarker, {static_cast<i32>(d2), static_cast<i32>(net::TargetMarker::Skull)}).ok); // an assistant
    REQUIRE(h.pumpUntil(3.0, [&]
    { return markOn(a1, d2) == net::TargetMarker::Skull && markOn(a1, d1) == net::TargetMarker::None; }));
    CHECK(markOn(b1, d2) == net::TargetMarker::Skull); // the raid's wins over the party's on the same creature
    REQUIRE(h.act(a1, net::ActionKind::SetMarker, {static_cast<i32>(d1), static_cast<i32>(net::TargetMarker::Moon)}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return markOn(b2, d1) == net::TargetMarker::Moon; }));
    // A dead creature loses its markers.
    h.server->debugKill(d1, a1.entityId());
    REQUIRE(h.pumpUntil(3.0, [&]
    { return markOn(a1, d1) == net::TargetMarker::None && markOn(b2, d1) == net::TargetMarker::None; }));

    // A party leaving takes its party out; one party left is no raid.
    CHECK(h.act(b2, net::ActionKind::RaidLeave).message == "Only your party leader can take the party out of the raid");
    REQUIRE(h.act(b1, net::ActionKind::RaidLeave).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return !a1.raid() && !a2.raid() && !b1.raid() && !b2.raid(); }));
    CHECK(heard(a2, net::ChatChannel::System, "Your raid has disbanded."));
    CHECK(a1.markers().empty());

    // Again, and a party that breaks up leaves the raid with it.
    REQUIRE(h.act(a1, net::ActionKind::RaidInvite, {}, {"Bryn"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b1.partyInvite().has_value() && b1.partyInvite()->raid; }));
    REQUIRE(h.act(b1, net::ActionKind::RaidRespond, {1}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return raidSize(a1) == 4; }));
    REQUIRE(h.act(b2, net::ActionKind::PartyLeave).ok); // Bryn's party is down to one: it disbands
    REQUIRE(h.pumpUntil(3.0, [&]
    { return !a1.raid() && !b1.raid(); }));
    CHECK(a1.party()); // Arla's party is still a party
}

TEST_CASE("Raids: a restart keeps the raid, its parties, leader and assistants (Stage 16 milestone 12, ENet)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_raids";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        RaidHarness h(27367, [&](sim::GameServerConfig& cfg)
        { cfg.dataDir = dir; });
        std::vector<sim::BotClient*> all;
        const char* const names[] = {"Arla", "Abner", "Bryn", "Bodo"};
        auto join = [&](std::vector<int> who)
        {
            all.assign(4, nullptr);
            for (const int i : who) all[static_cast<size_t>(i)] = &h.addBot(names[i], {static_cast<float>(i) + 0.5f, 0.5f});
            REQUIRE(h.pumpUntil(15.0, [&]
            {
                for (auto* b : all)
                    if (b && (!b->character() || b->self().maxHealth <= 0)) return false;
                return true;
            }));
        };
        join({0, 1, 2, 3});
        for (const int lead : {0, 2})
        {
            auto &a = *all[static_cast<size_t>(lead)], &b = *all[static_cast<size_t>(lead) + 1];
            REQUIRE(h.act(a, net::ActionKind::PartyInvite, {}, {names[lead + 1]}).ok);
            REQUIRE(h.pumpUntil(3.0, [&]
            { return b.partyInvite().has_value(); }));
            REQUIRE(h.act(b, net::ActionKind::PartyRespond, {1}).ok);
        }
        REQUIRE(h.act(*all[0], net::ActionKind::RaidInvite, {}, {"Bryn"}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return all[2]->partyInvite().has_value() && all[2]->partyInvite()->raid; }));
        REQUIRE(h.act(*all[2], net::ActionKind::RaidRespond, {1}).ok);
        REQUIRE(h.act(*all[0], net::ActionKind::RaidAssist, {1}, {"Abner"}).ok);
        REQUIRE(h.act(*all[0], net::ActionKind::RaidPromote, {}, {"Bodo"}).ok); // not a party's leader: it must come from the raid
        h.settle(0.5);

        // Everyone but the raid leader comes back: they wait for him, and the assistant is still one.
        h.restart();
        join({0, 1, 2});
        REQUIRE(h.pumpUntil(3.0, [&]
        { return raidSize(*all[0]) == 4 && raidSize(*all[2]) == 4; }));
        CHECK(all[0]->raid()->leader == "Bodo");
        REQUIRE(all[0]->raid()->parties.size() == 2);
        CHECK(all[0]->raid()->parties[0].members[0].name == "Arla"); // the forming party first
        CHECK(h.act(*all[2], net::ActionKind::ReadyCheck).message == "Only the raid leader or an assistant can do that");
        CHECK(h.act(*all[1], net::ActionKind::ReadyCheck).ok);
        auto& bodo = h.addBot("Bodo", {3.5f, 0.5f});
        REQUIRE(h.pumpUntil(10.0, [&]
        { return raidSize(bodo) == 4; }));
        CHECK(h.act(bodo, net::ActionKind::RaidAssist, {0}, {"Abner"}).ok); // he leads it

        // Left the raid: a restart doesn't bring it back.
        REQUIRE(h.act(*all[2], net::ActionKind::RaidLeave).ok);
        h.settle(0.5);
        h.restart();
        join({0, 1});
        REQUIRE(h.pumpUntil(3.0, [&]
        { return all[0]->party() && all[0]->party()->members.size() == 2; }));
        h.settle(0.5);
        CHECK_FALSE(all[0]->raid());
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}
