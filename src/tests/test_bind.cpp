// Bind points and recall (Stage 10; docs/WORLD_MAP_AND_TRAVEL.md): who binds, the dialog's Bind
// here, the save (schema v6), and over real ENet a Temple Priest binding a player, death bringing
// them back there instead of the world spawn, Recall (broken by moving and by damage, then home,
// then on a cooldown that a restart keeps), and a restart keeping the bind point.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/net/QuestMessages.h"
#include "bq/persist/CharacterStore.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <glm/geometric.hpp>

#include <cmath>
#include <filesystem>
#include <functional>
#include <algorithm>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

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
    std::filesystem::path dataDir; // set: a persistent server (restart() keeps the saves)

    explicit Harness(u16 p, std::filesystem::path dir = {}) : port(p), dataDir(std::move(dir))
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        content = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(content, err);
        startServer();
    }
    void restart()
    {
        bots.clear();
        server->shutdown();
        server.reset();
        startServer();
    }
    void startServer()
    {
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
        cfg.dataDir = dataDir;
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
    net::ActionResult act(sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints = {})
    {
        const u32 id = b.sendAction(kind, std::move(ints), {});
        REQUIRE(pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        pumpUntil(0.15, []
        { return false; });
        return *b.result(id);
    }
};

// The dev Temple Priest stands at (-15.5, 4.5), beside the dev merchants.
net::NetId findPriest(const sim::GameServer& s)
{
    for (net::NetId id : s.creatures())
        if (const sim::Combatant* c = s.combatantOf(id); c && std::abs(c->position.x + 15.5f) < 0.6f && std::abs(c->position.z - 4.5f) < 0.6f) return id;
    return 0;
}

} // namespace

TEST_CASE("bind points: who binds, the dialog message and the save")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    const auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    REQUIRE(content->combat.creature("priest_npc"));
    CHECK(content->combat.creature("priest_npc")->binds);
    REQUIRE(content->combat.creature("innkeeper_npc"));
    CHECK(content->combat.creature("innkeeper_npc")->binds);
    CHECK_FALSE(content->combat.creature("merchant_npc")->binds);
    REQUIRE(content->items.vendor("innkeeper"));
    CHECK(content->items.vendor("innkeeper")->creature == "innkeeper_npc");

    // The dialog carries Bind here and where the player is bound now.
    net::QuestOffer o;
    o.source = 1;
    o.entity = 7;
    o.name = "Temple Priest";
    o.bind = true;
    o.boundTo = "Ashford";
    const auto d = net::decodeQuestOffer(net::encode(o));
    REQUIRE(d);
    CHECK(d->bind);
    CHECK(d->boundTo == "Ashford");
    CHECK(d->entries.empty());
    o.bind = false;
    const auto plain = net::decodeQuestOffer(net::encode(o));
    REQUIRE(plain);
    CHECK_FALSE(plain->bind);
    CHECK(plain->boundTo.empty());

    // The save keeps it (characters.has_bind, bind_x/y/z, bind_name: schema v6).
    persist::Database pdb;
    REQUIRE(pdb.open(":memory:"));
    REQUIRE(persist::store::migrate(pdb));
    REQUIRE(persist::store::upsertAccount(pdb, {"binder", "Binder", "", "", 0, 0}));
    persist::CharacterRecord c;
    c.hasBind = true;
    c.bindX = -15.5f;
    c.bindY = 12.0f;
    c.bindZ = 3.25f;
    c.bindName = "Ashford";
    const persist::store::SaveRow row{"binder", c, false};
    REQUIRE(persist::store::saveCharacters(pdb, std::span(&row, 1)));
    const auto back = persist::store::loadCharacter(pdb, "binder");
    REQUIRE(back);
    CHECK(back->hasBind);
    CHECK(back->bindX == doctest::Approx(-15.5f));
    CHECK(back->bindY == doctest::Approx(12.0f));
    CHECK(back->bindZ == doctest::Approx(3.25f));
    CHECK(back->bindName == "Ashford");
}

TEST_CASE("bind points over the network: a priest binds, death brings you back there, a restart keeps it")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_bind";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27295, dir);
        REQUIRE(h.server->persistent());
        auto* a = &h.addBot("Binder", {-15.5f, 2.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && a->character() && a->haveInventory() && h.server->vendors().size() == 3 && findPriest(*h.server); }));
        h.pumpUntil(1.0, []
        { return false; });
        const net::NetId priest = findPriest(*h.server);
        const net::NetId me = a->entityId();
        auto dieAndRespawn = [&]
        {
            h.server->debugKill(me, 0);
            h.pumpUntil(0.3, []
            { return false; });
            REQUIRE(h.act(*a, net::ActionKind::Respawn).ok);
            h.pumpUntil(0.3, []
            { return false; });
            return h.server->combatantOf(me)->position;
        };

        // Not bound: death sends you to the world spawn, well away from the priest.
        CHECK(dieAndRespawn().x > -10.0f);

        // A merchant doesn't bind; the priest's dialog offers it.
        CHECK_FALSE(h.act(*a, net::ActionKind::Bind, {static_cast<i32>(h.server->vendors().front())}).ok);
        h.server->debugTeleport(me, h.server->combatantOf(priest)->position + glm::vec3(0.0f, 0.0f, -2.0f));
        h.pumpUntil(0.5, []
        { return false; });
        const auto talk = h.act(*a, net::ActionKind::Talk, {static_cast<i32>(priest)});
        REQUIRE_MESSAGE(talk.ok, talk.message);
        INFO(talk.message);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return a->questOffer().has_value(); }));
        CHECK(a->questOffer()->bind);
        CHECK(a->questOffer()->boundTo.empty());
        const glm::vec3 boundAt = h.server->combatantOf(me)->position;
        const auto r = h.act(*a, net::ActionKind::Bind, {static_cast<i32>(priest)});
        REQUIRE_MESSAGE(r.ok, r.message);
        CHECK(r.message.find("Temple Priest") != std::string::npos); // no town here: the npc names it

        // Far away, a death brings you back to where you bound.
        h.server->debugTeleport(me, boundAt + glm::vec3(30.0f, 0.0f, 30.0f));
        h.pumpUntil(0.5, []
        { return false; });
        CHECK(glm::length(dieAndRespawn() - boundAt) < 1.0f);
        REQUIRE(h.act(*a, net::ActionKind::Talk, {static_cast<i32>(priest)}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return a->questOffer().has_value() && !a->questOffer()->boundTo.empty(); }));
        CHECK(a->questOffer()->boundTo == "Temple Priest");

        // Too far to bind.
        h.server->debugTeleport(me, boundAt + glm::vec3(12.0f, 0.0f, 0.0f));
        h.pumpUntil(0.5, []
        { return false; });
        CHECK_FALSE(h.act(*a, net::ActionKind::Bind, {static_cast<i32>(priest)}).ok);

        // A restart keeps it.
        a->stop();
        REQUIRE(h.pumpUntil(5.0, [&]
        { return h.server->playerCount() == 0; }));
        h.restart();
        a = &h.addBot("Binder", {6.5f, 6.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && a->haveInventory(); }));
        h.pumpUntil(0.5, []
        { return false; });
        const net::NetId again = a->entityId();
        h.server->debugKill(again, 0);
        h.pumpUntil(0.3, []
        { return false; });
        REQUIRE(h.act(*a, net::ActionKind::Respawn).ok);
        h.pumpUntil(0.3, []
        { return false; });
        CHECK(glm::length(h.server->combatantOf(again)->position - boundAt) < 1.0f);
        a->stop();
        h.pumpUntil(0.5, []
        { return false; });
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}

namespace
{

const net::CastEvent* lastCast(const sim::BotClient& b, u32 seq)
{
    const net::CastEvent* found = nullptr;
    for (const auto& e : b.castEvents())
        if (e.seq == seq && e.caster == b.entityId()) found = &e;
    return found;
}

} // namespace

TEST_CASE("recall over the network: moving or a hit breaks it, then it takes you home and its cooldown outlasts a restart")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_recall";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27296, dir);
        auto* a = &h.addBot("Recaller", {-15.5f, 2.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && a->character() && a->haveInventory() && findPriest(*h.server); }));
        h.pumpUntil(1.0, []
        { return false; });
        const net::NetId me = a->entityId();
        const net::NetId priest = findPriest(*h.server);
        const auto& known = a->character()->abilities;
        CHECK(std::find(known.begin(), known.end(), ItemDatabase::hashId("recall")) != known.end()); // everyone knows it
        h.server->debugTeleport(me, h.server->combatantOf(priest)->position + glm::vec3(0.0f, 0.0f, -2.0f));
        h.pumpUntil(0.5, []
        { return false; });
        REQUIRE(h.act(*a, net::ActionKind::Bind, {static_cast<i32>(priest)}).ok);
        const glm::vec3 home = h.server->combatantOf(me)->position;
        const glm::vec3 away = home + glm::vec3(30.0f, 0.0f, 30.0f);
        h.server->debugTeleport(me, away);
        h.pumpUntil(0.8, []
        { return false; });
        auto recall = [&]
        {
            const glm::vec3 eye = h.server->combatantOf(me)->position + glm::vec3(0.0f, 1.6f, 0.0f);
            const u32 seq = a->sendCast("recall", eye, {0.0f, 0.0f, -1.0f});
            REQUIRE(h.pumpUntil(3.0, [&]
            { return lastCast(*a, seq) != nullptr; }));
            return seq;
        };

        // Moving breaks it, and nothing is spent.
        const u32 first = recall();
        CHECK(lastCast(*a, first)->phase == net::CastPhase::Start);
        h.server->debugTeleport(me, h.server->combatantOf(me)->position + glm::vec3(3.0f, 0.0f, 0.0f));
        REQUIRE(h.pumpUntil(2.0, [&]
        { return lastCast(*a, first)->phase == net::CastPhase::Interrupt; }));

        // So does a hit.
        h.pumpUntil(0.3, []
        { return false; });
        const u32 second = recall();
        CHECK(lastCast(*a, second)->phase == net::CastPhase::Start);
        const net::NetId brute = h.server->spawnCreature("brute", h.server->combatantOf(me)->position + glm::vec3(1.5f, 0.0f, 0.0f));
        REQUIRE(brute);
        REQUIRE(h.pumpUntil(9.0, [&]
        { return lastCast(*a, second)->phase == net::CastPhase::Interrupt; }));
        CHECK(lastCast(*a, second)->reason.find("hit") != std::string::npos);
        h.server->debugKill(brute, me);
        h.pumpUntil(0.5, []
        { return false; });

        // Left alone for ten seconds, it takes you home.
        const u32 third = recall();
        CHECK(lastCast(*a, third)->phase == net::CastPhase::Start);
        REQUIRE(h.pumpUntil(13.0, [&]
        { return lastCast(*a, third)->phase == net::CastPhase::Complete; }));
        h.pumpUntil(0.3, []
        { return false; });
        CHECK(glm::length(h.server->combatantOf(me)->position - home) < 1.0f);

        // Then it waits half an hour.
        const u32 fourth = recall();
        CHECK(lastCast(*a, fourth)->phase == net::CastPhase::Rejected);

        // Even across a restart.
        a->stop();
        REQUIRE(h.pumpUntil(5.0, [&]
        { return h.server->playerCount() == 0; }));
        h.restart();
        a = &h.addBot("Recaller", {6.5f, 6.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && a->character() && a->haveInventory(); }));
        h.pumpUntil(0.5, []
        { return false; });
        float left = 0.0f;
        for (const auto& cd : a->character()->cooldowns)
            if (cd.ability == ItemDatabase::hashId("recall")) left = cd.remaining;
        CHECK(left > 1700.0f);
        CHECK(left <= 1800.0f);
        const glm::vec3 eye = h.server->combatantOf(a->entityId())->position + glm::vec3(0.0f, 1.6f, 0.0f);
        const u32 after = a->sendCast("recall", eye, {0.0f, 0.0f, -1.0f});
        REQUIRE(h.pumpUntil(3.0, [&]
        { return lastCast(*a, after) != nullptr; }));
        CHECK(lastCast(*a, after)->phase == net::CastPhase::Rejected);
        a->stop();
        h.pumpUntil(0.5, []
        { return false; });
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}
