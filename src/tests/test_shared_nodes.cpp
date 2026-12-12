// Timed shared harvest nodes (Stage 10 milestone 8; docs/SKILLS.md#shared-nodes): the first harvest
// leaves a node standing for game.json gathering.shared_seconds; every player may harvest it once
// in that time; then it turns into its depleted block and regrows. Its lifetime survives a restart.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <cmath>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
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
    std::function<void(sim::GameServerConfig&)> tweak;

    explicit Harness(u16 p, std::filesystem::path dir = {}, std::function<void(sim::GameServerConfig&)> t = {}) : port(p), dataDir(std::move(dir)), tweak(std::move(t))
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
        if (tweak) tweak(cfg);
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
    net::ActionResult act(sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints = {}, std::vector<std::string> strs = {})
    {
        const u32 id = b.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        pumpUntil(0.15, []
        { return false; });
        return *b.result(id);
    }
};

} // namespace

TEST_CASE("Shared harvest nodes: once per player while it lasts, then depleted, regrown, and kept over a restart")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_shared_nodes";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        double scale = 0.02; // copper regrows in 240 s -> 4.8 s
        Harness h(27301, dir, [&](sim::GameServerConfig& cfg)
        { cfg.timerScale = scale; });
        const auto& reg = h.content->blockRegistry;
        CHECK(h.content->config.gathering.sharedSeconds == 60.0f);
        h.content->config.gathering.sharedSeconds = 300.0f; // -> 6 s: room for two harvests (the server reads it live)
        auto* a = &h.addBot("Miner", {0.5f, 0.5f});
        auto* b = &h.addBot("Rival", {2.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && b->connected() && a->haveInventory() && b->haveInventory(); }));
        REQUIRE(h.pumpUntil(20.0, [&]
        { return h.server->world().columnReadyAt(a->position().x, a->position().z); }));
        h.pumpUntil(1.5, []
        { return false; });
        const glm::vec3 pa = a->position();
        const glm::ivec3 node{static_cast<i32>(std::floor(pa.x)) + 1, static_cast<i32>(std::floor(pa.y)), static_cast<i32>(std::floor(pa.z)) - 1};
        const glm::ivec3 node2{node.x - 2, node.y, node.z};
        auto at = [&](glm::ivec3 c)
        { return h.server->world().voxelAt(c.x, c.y, c.z).material(); };
        const auto copperId = *reg.find("copper_ore"), stoneId = *reg.find("stone");
        REQUIRE(h.server->world().setVoxel(node.x, node.y, node.z, Voxel::make(copperId)));
        auto harvest = [&](sim::BotClient& who, glm::ivec3 c)
        {
            const u32 before = who.inventory().count("copper_ore");
            INFO("harvesting at ", c.x, ",", c.y, ",", c.z, " as ", &who == a ? "Miner" : "Rival", "; messages: ", who.messages().empty() ? std::string() : who.messages().back());
            auto r = h.act(who, net::ActionKind::GatherStart, {c.x, c.y, c.z});
            REQUIRE_MESSAGE(r.ok, r.message);
            const bool got = h.pumpUntil(6.0, [&]
            { return who.inventory().count("copper_ore") > before; });
            INFO("last harvest: ", who.lastGather() ? who.lastGather()->message : std::string("none"));
            REQUIRE(got);
        };

        // The first pull: the node stays for everyone else.
        harvest(*a, node);
        CHECK(at(node) == copperId);
        auto r = h.act(*a, net::ActionKind::GatherStart, {node.x, node.y, node.z});
        CHECK_FALSE(r.ok);
        CHECK(r.message.find("already harvested") != std::string::npos);
        harvest(*b, node); // the other player gets theirs
        CHECK(at(node) == copperId);

        // Then it runs out (both see the stone) and regrows; a new cycle lets the first player in again.
        REQUIRE(h.pumpUntil(8.0, [&]
        { return at(node) == stoneId; }));
        auto saw = [&](sim::BotClient& who, MaterialId id)
        {
            for (const auto& u : who.blockUpdates())
                if (u.x == node.x && u.y == node.y && u.z == node.z && Voxel{u.voxel}.material() == id) return true;
            return false;
        };
        REQUIRE(h.pumpUntil(2.0, [&]
        { return saw(*a, stoneId) && saw(*b, stoneId); }));
        CHECK_FALSE(h.act(*b, net::ActionKind::GatherStart, {node.x, node.y, node.z}).ok); // plain stone now
        REQUIRE(h.pumpUntil(10.0, [&]
        { return at(node) == copperId; }));
        harvest(*a, node);

        // ---- Over a restart: a node pulled just before keeps running out, then regrows.
        REQUIRE(h.pumpUntil(8.0, [&]
        { return at(node) == stoneId; })); // let the first node's cycle finish
        scale = 0.2;                       // shared 60 s: it outlasts the restart
        h.restart();
        a = &h.addBot("Miner", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && a->haveInventory() && h.server->world().columnReadyAt(static_cast<float>(node2.x), static_cast<float>(node2.z)); }));
        h.pumpUntil(1.0, []
        { return false; });
        REQUIRE(h.server->world().setVoxel(node2.x, node2.y, node2.z, Voxel::make(copperId)));
        harvest(*a, node2);
        CHECK(at(node2) == copperId);
        a->stop();
        REQUIRE(h.pumpUntil(5.0, [&]
        { return h.server->playerCount() == 0; }));
        scale = 0.02; // after the restart: the rest of its life is ~5 s
        h.restart();
        a = &h.addBot("Miner", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && h.server->world().columnReadyAt(static_cast<float>(node2.x), static_cast<float>(node2.z)); }));
        CHECK(at(node2) == copperId);
        REQUIRE(h.pumpUntil(10.0, [&]
        { return at(node2) == stoneId; }));
        REQUIRE(h.pumpUntil(10.0, [&]
        { return at(node2) == copperId; }));
        a->stop();
        h.pumpUntil(0.3, []
        { return false; });
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}
