#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <memory>
#include <thread>

using namespace bq;

TEST_CASE("Loopback: a real GameServer and 16 bots see and replicate each other")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);

    JobSystem jobs;
    sim::GameServerConfig cfg;
    cfg.host.port = 27216;
    cfg.host.bindLoopbackOnly = true;
    cfg.host.contentHash = content->contentHash;
    cfg.host.tickRate = 20;
    cfg.allowDebugSpawn = true;
    sim::GameServer server(*content, 1337, jobs, cfg);
    REQUIRE(server.start());

    constexpr int kBots = 16;
    std::vector<std::unique_ptr<sim::BotClient>> bots;
    for (int i = 0; i < kBots; ++i)
    {
        sim::BotConfig b;
        b.port = 27216;
        b.name = "lb" + std::to_string(i);
        b.contentHash = content->contentHash;
        b.streamRadius = 4;
        b.hub = true;
        b.hubRadius = 20.0f;
        b.spawn = {static_cast<float>(i % 4) * 4.0f - 6.0f, static_cast<float>(i / 4) * 4.0f - 6.0f};
        b.seed = static_cast<u32>(i + 1);
        bots.push_back(std::make_unique<sim::BotClient>(b));
        REQUIRE(bots.back()->start());
    }

    const auto start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;
    double down = 0.0, up = 0.0;
    u32 seconds = 0;
    while (secondsSince(start) < 8.0)
    {
        const double now = secondsSince(start);
        server.service(now, tick);
        if (now >= nextTick)
        {
            server.tick(tick++, now);
            nextTick += 0.05;
            for (const auto& s : server.takeSeconds())
            {
                if (s.time < 3.0 || s.players == 0) continue; // skip the join burst
                down += (static_cast<double>(s.wireSent) + 28.0 * static_cast<double>(s.datagramsSent)) / 1024.0 / s.players;
                up += (static_cast<double>(s.wireReceived) + 28.0 * static_cast<double>(s.datagramsReceived)) / 1024.0 / s.players;
                ++seconds;
            }
        }
        for (auto& b : bots) b->update(now);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    CHECK(server.playerCount() == kBots);
    for (const auto& b : bots)
    {
        CHECK(b->connected());
        CHECK(b->knownEntities() == kBots - 1); // everyone is within everyone's area of interest
        const auto s = b->stats();
        CHECK(s.snapshots > 100);
        CHECK(s.distanceWalked > 5.0f);       // the server moved them from their input
        CHECK(s.generateTokens + s.hashInfos > 40); // chunk stream arrived
        CHECK(s.badChunks == 0);
    }
    REQUIRE(seconds > 0);
    MESSAGE("steady state per player: down ", down / seconds, " KB/s, up ", up / seconds, " KB/s");
    CHECK(down / seconds <= content->config.loadTest.downKBps);
    CHECK(up / seconds <= content->config.loadTest.upKBps);

    // Every bot's entity id is known by every other bot.
    for (const auto& a : bots)
        for (const auto& b : bots)
            if (a != b) CHECK(a->knows(b->entityId()));

    // Stage 17: one player's view distance goes from 4 to 9 columns while it plays; the rest keep theirs.
    const auto columns = [&](size_t i)
    { return bots[i]->stats().generateTokens + bots[i]->stats().hashInfos; };
    const u64 before0 = columns(0), before1 = columns(1);
    bots[0]->sendAction(net::ActionKind::ViewDistance, {9});
    for (const double until = secondsSince(start) + 6.0; secondsSince(start) < until && columns(0) < before0 + 180;)
    {
        const double now = secondsSince(start);
        server.service(now, tick);
        if (now >= nextTick)
        {
            server.tick(tick++, now);
            nextTick += 0.05;
        }
        for (auto& b : bots) b->update(now);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(columns(0) >= before0 + 180); // a circle of 9 holds 253 columns, one of 4 holds 49
    CHECK(columns(1) < before1 + 100);

    for (auto& b : bots) b->stop();
    const auto stopAt = Clock::now();
    while (server.playerCount() > 0 && secondsSince(stopAt) < 3.0)
    {
        server.service(secondsSince(start), tick);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(server.playerCount() == 0);
    server.shutdown();
}
