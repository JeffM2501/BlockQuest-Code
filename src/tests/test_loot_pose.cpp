// Checking a corpse shows: the looter crouches for everybody near (net::kEntityLooting), over real ENet.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/net/ItemMessages.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <functional>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

struct PoseHarness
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

    explicit PoseHarness(u16 p)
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

} // namespace

TEST_CASE("Looting a corpse crouches (ENet): while the window is open, for a moment when taking all, never for the dead")
{
    PoseHarness h(27393);
    auto& looter = h.addBot("Looter", {0.5f, 0.5f});
    auto& other = h.addBot("Other", {3.5f, 0.5f});
    REQUIRE(h.pumpUntil(15.0, [&]
    { return looter.character() && other.character() && looter.self().maxHealth > 0 && other.knows(looter.entityId()); }));
    const auto shows = [&]
    { return (looter.selfFlags() & net::kEntityLooting) && (other.flagsOf(looter.entityId()) & net::kEntityLooting); };
    const auto gone = [&]
    { return !(looter.selfFlags() & net::kEntityLooting) && !(other.flagsOf(looter.entityId()) & net::kEntityLooting); };
    const auto corpse = [&]
    {
        const net::NetId id = h.server->spawnCreature("greyjaw", h.server->combatantOf(looter.entityId())->position + glm::vec3(1.5f, 0.0f, 0.0f));
        REQUIRE(id);
        h.server->debugKill(id, looter.entityId());
        h.settle(0.2);
        return static_cast<i32>(id);
    };
    h.settle(0.5);
    CHECK(gone());

    // The window: crouched as long as it is open.
    const i32 first = corpse();
    REQUIRE(h.act(looter, net::ActionKind::LootCreature, {first, 0}).ok);
    REQUIRE(h.pumpUntil(2.0, shows));
    h.settle(sim::kLootPoseSeconds + 0.5);
    CHECK(shows());
    REQUIRE(h.act(looter, net::ActionKind::LootClose).ok);
    CHECK(h.pumpUntil(2.0, gone));

    // Everything at once: there is no window, but a look at the corpse shows.
    REQUIRE(h.act(looter, net::ActionKind::LootCreature, {first, 1}).ok);
    REQUIRE(h.pumpUntil(1.0, shows));
    CHECK(h.pumpUntil(sim::kLootPoseSeconds + 1.0, gone));

    // Nothing to loot: no crouch.
    CHECK_FALSE(h.act(looter, net::ActionKind::LootCreature, {first, 1}).ok);
    h.settle(0.3);
    CHECK(gone());

    // Killed over an open corpse: the dead don't crouch (the bit would call them lootable).
    const i32 second = corpse();
    REQUIRE(h.act(looter, net::ActionKind::LootCreature, {second, 0}).ok);
    REQUIRE(h.pumpUntil(2.0, shows));
    h.server->debugKill(looter.entityId(), 0);
    CHECK(h.pumpUntil(2.0, gone));
}
