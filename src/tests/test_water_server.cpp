// Breath and drowning over real ENet (docs/WATER.md): breath drains with the eye under water,
// reaches the client in the snapshot (v10), and at 0 the player takes drowning damage and dies
// with the cause "drowned". Server flow: an opened pool wall spills, and drains once it is closed.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/world/Water.h"

#include <cmath>
#include <functional>
#include <memory>
#include <thread>

using namespace bq;

TEST_CASE("Water on the server: flow spills and drains; breath drains, drowning kills with the cause \"drowned\"")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    content->config.breathSeconds = 2.0; // keep the test short
    const auto waterId = content->blockRegistry.find("water");
    const auto stoneId = content->blockRegistry.find("stone");
    REQUIRE(waterId);
    REQUIRE(stoneId);

    constexpr u16 kPort = 27391;
    JobSystem jobs;
    sim::GameServerConfig cfg;
    cfg.host.port = kPort;
    cfg.host.bindLoopbackOnly = true;
    cfg.host.contentHash = content->contentHash;
    cfg.host.tickRate = 20;
    cfg.allowDebugSpawn = true;
    cfg.vfs = &assets.vfs;
    auto server = std::make_unique<sim::GameServer>(*content, 1337, jobs, cfg);
    REQUIRE(server->start());
    std::string cause;
    server->events().subscribe(sim::GameEvent::OnPlayerDied, [&](const script::ScriptTable& t)
    {
        if (auto it = t.find("cause"); it != t.end())
            if (auto s = std::get_if<std::string>(&it->second)) cause = *s;
    });

    sim::BotConfig b;
    b.port = kPort;
    b.name = "diver";
    b.contentHash = content->contentHash;
    b.streamRadius = 2;
    b.stationary = true;
    b.spawn = {20.5f, -12.5f};
    sim::BotClient bot(b);
    REQUIRE(bot.start());

    const Clock::time_point start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;
    auto pumpUntil = [&](double timeout, const std::function<bool()>& done)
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
            bot.update(now);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    };
    REQUIRE(pumpUntil(15.0, [&]
    { return bot.connected() && bot.self().maxHealth > 0 && !server->players().empty(); }));
    REQUIRE(pumpUntil(5.0, [&]
    { return bot.self().breath == 255; }));
    CHECK(bot.self().maxBreath == 2);

    const auto info = server->players().front();
    const glm::ivec3 base{static_cast<int>(std::floor(info.position.x)), static_cast<int>(std::floor(info.position.y)) + 1,
        static_cast<int>(std::floor(info.position.z))};
    const Voxel waterV = Voxel::make(*waterId), stone = Voxel::make(*stoneId);

    // Flow on the server: a walled pool beside the player spills when a wall goes (through
    // editVoxel and the 4 Hz flow tick), and drains when it's put back.
    {
        const glm::ivec3 p0{base.x + 5, base.y, base.z};
        REQUIRE(pumpUntil(10.0, [&]
        { return server->world().columnReadyAt(static_cast<float>(p0.x + 8), static_cast<float>(p0.z)); }));
        // A stone trough (x -1..8, z -2..2, walls round it), sources at x = 0 and a wall at x = 1.
        for (int dz = -2; dz <= 2; ++dz)
            for (int dx = -1; dx <= 8; ++dx)
            {
                REQUIRE(server->debugSetVoxel(sim::GameServer::kOverworld, p0 + glm::ivec3(dx, -1, dz), stone));
                const bool rim = dx == -1 || dx == 8 || std::abs(dz) == 2;
                for (int dy = 0; dy <= 2; ++dy)
                    REQUIRE(server->debugSetVoxel(sim::GameServer::kOverworld, p0 + glm::ivec3(dx, dy, dz),
                        rim || (dx == 1 && dy == 0) ? stone : dx == 0 && dy == 0 ? waterV :
                                                                                   Voxel::air()));
            }
        auto levelAt = [&](int dx)
        { return server->world().voxelAt(p0.x + dx, p0.y, p0.z); };
        pumpUntil(0.5, []
        { return false; });
        CHECK(levelAt(2).isEmpty()); // walled in: nothing moves
        REQUIRE(server->debugSetVoxel(sim::GameServer::kOverworld, p0 + glm::ivec3(1, 0, 0), Voxel::air()));
        REQUIRE(pumpUntil(3.0, [&]
        { return levelAt(3).material() == *waterId; }));
        CHECK(water::level(levelAt(1)) == 1);
        CHECK(water::level(levelAt(3)) == 3);
        pumpUntil(0.6, []
        { return false; });
        CHECK(levelAt(4).isEmpty());
        REQUIRE(server->debugSetVoxel(sim::GameServer::kOverworld, p0 + glm::ivec3(1, 0, 0), stone));
        REQUIRE(pumpUntil(3.0, [&]
        { return levelAt(2).isEmpty() && levelAt(3).isEmpty(); }));
        CHECK(levelAt(0).material() == *waterId); // the source is still there
    }

    // A sealed tank around the player: stone walls and lid, four cells of water inside.
    REQUIRE(pumpUntil(10.0, [&]
    {
        for (int dz = -2; dz <= 2; dz += 4)
            for (int dx = -2; dx <= 2; dx += 4)
                if (!server->world().columnReadyAt(static_cast<float>(base.x + dx), static_cast<float>(base.z + dz))) return false;
        return true;
    }));
    for (int dz = -2; dz <= 2; ++dz)
        for (int dx = -2; dx <= 2; ++dx)
            for (int dy = -1; dy <= 5; ++dy)
            {
                const bool wall = std::abs(dx) == 2 || std::abs(dz) == 2 || dy == -1 || dy == 5;
                REQUIRE(server->debugSetVoxel(sim::GameServer::kOverworld, base + glm::ivec3(dx, dy, dz), wall ? stone : waterV));
            }
    server->debugTeleport(info.id, {static_cast<float>(base.x) + 0.5f, static_cast<float>(base.y) + 0.1f, static_cast<float>(base.z) + 0.5f});

    // Breath runs out (it reaches the client), then drowning takes 10 % of max health a second.
    REQUIRE(pumpUntil(5.0, [&]
    { return bot.self().breath == 0; }));
    const u16 full = bot.self().maxHealth;
    REQUIRE(pumpUntil(3.0, [&]
    { return bot.self().health < full; }));
    CHECK(bot.self().health == doctest::Approx(full * 0.9).epsilon(0.02));
    CHECK(server->combatantOf(info.id)->vitals.breath == 0.0);

    // Nearly dead: the next drowning hit kills, with the cause in the event and the message.
    server->combatantOf(info.id)->vitals.health = 1.0;
    REQUIRE(pumpUntil(3.0, [&]
    { return bot.self().health == 0; }));
    pumpUntil(0.5, []
    { return false; });
    CHECK(cause == "drowned");
    bool told = false;
    for (const auto& m : bot.messages()) told = told || m.find("You drowned") != std::string::npos;
    CHECK(told);
    // Breath is full again while dead (ready for the respawn).
    CHECK(server->combatantOf(info.id)->vitals.breath == doctest::Approx(2.0));

    bot.stop();
    server->shutdown();
}

TEST_CASE("Lava on the server: emits light, flows with a smaller range, and damages players and mobs that touch it")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    const auto lavaId = content->blockRegistry.find("lava");
    const auto waterId = content->blockRegistry.find("water");
    const auto stoneId = content->blockRegistry.find("stone");
    REQUIRE(lavaId);
    REQUIRE(waterId);
    REQUIRE(stoneId);
    CHECK(content->blockRegistry.liquid(*lavaId));
    CHECK(content->blockRegistry.emissive(*lavaId));
    CHECK(content->blockRegistry.flowRange(*lavaId) < content->blockRegistry.flowRange(*waterId));
    CHECK(content->blockRegistry.contactDamage(*lavaId) > 0.0f);

    constexpr u16 kPort = 27392;
    JobSystem jobs;
    sim::GameServerConfig cfg;
    cfg.host.port = kPort;
    cfg.host.bindLoopbackOnly = true;
    cfg.host.contentHash = content->contentHash;
    cfg.host.tickRate = 20;
    cfg.allowDebugSpawn = true;
    cfg.noAggro = true;
    cfg.vfs = &assets.vfs;
    auto server = std::make_unique<sim::GameServer>(*content, 1337, jobs, cfg);
    REQUIRE(server->start());
    std::string cause;
    server->events().subscribe(sim::GameEvent::OnPlayerDied, [&](const script::ScriptTable& t)
    {
        if (auto it = t.find("cause"); it != t.end())
            if (auto s = std::get_if<std::string>(&it->second)) cause = *s;
    });

    sim::BotConfig b;
    b.port = kPort;
    b.name = "ember";
    b.contentHash = content->contentHash;
    b.streamRadius = 2;
    b.stationary = true;
    b.spawn = {20.5f, -12.5f};
    sim::BotClient bot(b);
    REQUIRE(bot.start());

    const Clock::time_point start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;
    auto pumpUntil = [&](double timeout, const std::function<bool()>& done)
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
            bot.update(now);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    };
    REQUIRE(pumpUntil(15.0, [&]
    { return bot.connected() && bot.self().maxHealth > 0 && !server->players().empty(); }));

    const auto info = server->players().front();
    const glm::ivec3 base{static_cast<int>(std::floor(info.position.x)), static_cast<int>(std::floor(info.position.y)) + 1,
        static_cast<int>(std::floor(info.position.z))};
    const Voxel lavaV = Voxel::make(*lavaId), stone = Voxel::make(*stoneId);

    // 1. Lava trough beside the player: opening the wall spills only 2 cells (smaller than water's 3),
    // and flows onto a mob standing in the trough, damaging and killing the mob!
    {
        const glm::ivec3 p0{base.x + 5, base.y, base.z};
        REQUIRE(pumpUntil(10.0, [&]
        { return server->world().columnReadyAt(static_cast<float>(p0.x + 8), static_cast<float>(p0.z)); }));
        for (int dz = -2; dz <= 2; ++dz)
            for (int dx = -1; dx <= 7; ++dx)
            {
                REQUIRE(server->debugSetVoxel(sim::GameServer::kOverworld, p0 + glm::ivec3(dx, -1, dz), stone));
                const bool rim = dx == -1 || dx == 7 || std::abs(dz) == 2;
                for (int dy = 0; dy <= 2; ++dy)
                    REQUIRE(server->debugSetVoxel(sim::GameServer::kOverworld, p0 + glm::ivec3(dx, dy, dz),
                        rim || (dx == 1 && dy == 0) ? stone : dx == 0 && dy == 0 ? lavaV :
                                                                                   Voxel::air()));
            }

        // Spawn one wolf inside the spill path (dx = 2) and one safe wolf dry beyond lava's range (dx = 4).
        const net::NetId doomedMob = server->spawnCreature("wolf", {static_cast<float>(p0.x + 2) + 0.5f, static_cast<float>(p0.y), static_cast<float>(p0.z) + 0.5f});
        const net::NetId safeMob = server->spawnCreature("wolf", {static_cast<float>(p0.x + 4) + 0.5f, static_cast<float>(p0.y), static_cast<float>(p0.z) + 0.5f});
        REQUIRE(doomedMob != 0);
        REQUIRE(safeMob != 0);
        server->setNoAggro(true); // keep both wolves standing at their spots
        const double safeStartHp = server->combatantOf(safeMob)->vitals.health;

        auto cellAt = [&](int dx)
        { return server->world().voxelAt(p0.x + dx, p0.y, p0.z); };
        REQUIRE(server->debugSetVoxel(sim::GameServer::kOverworld, p0 + glm::ivec3(1, 0, 0), Voxel::air()));
        REQUIRE(pumpUntil(3.0, [&]
        { return cellAt(2).material() == *lavaId; }));
        CHECK(water::level(cellAt(1)) == 1);
        CHECK(water::level(cellAt(2)) == 2);
        pumpUntil(0.6, []
        { return false; });
        CHECK(cellAt(3).isEmpty()); // lava stops at 2 cells

        // The wolf touched by flowing lava takes damage and dies; the wolf at dx = 4 stays unharmed.
        REQUIRE(pumpUntil(6.0, [&]
        {
            const auto* c = server->combatantOf(doomedMob);
            return !c || !c->alive();
        }));
        REQUIRE(server->combatantOf(safeMob));
        CHECK(server->combatantOf(safeMob)->vitals.health == doctest::Approx(safeStartHp));

        // Close the wall: the lava spill drains away.
        REQUIRE(server->debugSetVoxel(sim::GameServer::kOverworld, p0 + glm::ivec3(1, 0, 0), stone));
        REQUIRE(pumpUntil(3.0, [&]
        { return cellAt(2).isEmpty(); }));
        CHECK(cellAt(1) == stone);
        CHECK(cellAt(0).material() == *lavaId);
    }

    // 2. Player touching lava takes burn damage (without losing water breath) and dies with cause "lava".
    for (int dz = -1; dz <= 1; ++dz)
        for (int dx = -1; dx <= 1; ++dx)
        {
            REQUIRE(server->debugSetVoxel(sim::GameServer::kOverworld, base + glm::ivec3(dx, -1, dz), stone));
            const bool wall = std::abs(dx) == 1 || std::abs(dz) == 1;
            REQUIRE(server->debugSetVoxel(sim::GameServer::kOverworld, base + glm::ivec3(dx, 0, dz), wall ? stone : lavaV));
            REQUIRE(server->debugSetVoxel(sim::GameServer::kOverworld, base + glm::ivec3(dx, 1, dz), wall ? stone : lavaV));
        }
    const u16 fullHp = bot.self().maxHealth;
    server->debugTeleport(info.id, {static_cast<float>(base.x) + 0.5f, static_cast<float>(base.y) + 0.05f, static_cast<float>(base.z) + 0.5f});
    REQUIRE(pumpUntil(2.0, [&]
    { return bot.self().health < fullHp; }));
    CHECK(bot.self().breath == 255); // lava burns, it doesn't drain water breath

    server->combatantOf(info.id)->vitals.health = 5.0;
    REQUIRE(pumpUntil(3.0, [&]
    { return bot.self().health == 0; }));
    pumpUntil(0.5, []
    { return false; });
    CHECK(cause == "lava");
    bool told = false;
    for (const auto& m : bot.messages()) told = told || m.find("You burned in lava") != std::string::npos;
    CHECK(told);

    bot.stop();
    server->shutdown();
}
