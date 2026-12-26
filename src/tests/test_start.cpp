// Where new characters start (Stage 17 milestone 5; docs/TOWNS.md#where-new-characters-start): the
// inn of the nearest walled town, the same for every player of a world, indoors on a floor inside the
// walls, for several seeds; world spawn when no town is in reach. Over real ENet: a new character
// stands there and is bound there, a second one stands beside it, death brings it back, a character
// that has a place keeps it, and a server that isn't asked for a town still starts at the origin.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/persist/CharacterStore.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/worldgen/TownPlanner.h"
#include "bq/worldgen/TownStart.h"
#include "bq/worldgen/WorldGenerator.h"

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <thread>

using namespace bq;

namespace
{

vfs::AssetSystem& assets()
{
    static vfs::AssetSystem a;
    static bool init = false;
    if (!init)
    {
        REQUIRE(vfs::initAssetSystem(a, CommandLine{}));
        init = true;
    }
    return a;
}

const GameContent& content()
{
    static std::optional<GameContent> c;
    if (!c)
    {
        std::string err;
        c = loadGameContent(assets().vfs, &err);
        REQUIRE_MESSAGE(c, err);
    }
    return *c;
}

bool walled(const TownDef& d) { return std::find(d.districts.begin(), d.districts.end(), "wall") != d.districts.end(); }

struct World // the generated voxels
{
    const WorldGenerator& gen;
    std::map<std::pair<i32, i32>, std::vector<Chunk>> cache;
    Voxel at(i32 x, i32 y, i32 z)
    {
        const std::pair key{floorDiv(x, kChunkSize), floorDiv(z, kChunkSize)};
        auto it = cache.find(key);
        if (it == cache.end()) it = cache.emplace(key, gen.generateColumn({key.first, key.second})).first;
        const i32 up = y - kWorldMinY;
        return it->second[static_cast<size_t>(up / kChunkSize)].get(x - key.first * kChunkSize, up % kChunkSize, z - key.second * kChunkSize);
    }
};

struct Harness
{
    GameContent content;
    JobSystem jobs;
    std::unique_ptr<sim::GameServer> server;
    std::vector<std::unique_ptr<sim::BotClient>> bots;
    Clock::time_point start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;
    u16 port;
    std::filesystem::path dataDir;

    Harness(u16 p, bool inTown, std::filesystem::path dir = {}, bool towns = true) : content(::content()), port(p), dataDir(std::move(dir))
    {
        content.worldgen.params.towns.enabled = content.worldgen.params.towns.enabled && towns;
        startServer(inTown);
    }
    void startServer(bool inTown)
    {
        sim::GameServerConfig cfg;
        cfg.host.port = port;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content.contentHash;
        cfg.host.tickRate = 20;
        cfg.devCommands = true;
        cfg.startInTown = inTown;
        cfg.vfs = &assets().vfs;
        cfg.dataDir = dataDir;
        server = std::make_unique<sim::GameServer>(content, 1337, jobs, cfg);
        REQUIRE(server->start());
    }
    void restart(bool inTown)
    {
        for (auto& b : bots) b->stop();
        REQUIRE(pumpUntil(10.0, [&]
        { return server->playerCount() == 0; }));
        bots.clear();
        server->shutdown();
        server.reset();
        startServer(inTown);
    }
    sim::BotClient& join(const char* name)
    {
        sim::BotConfig b;
        b.port = port;
        b.name = name;
        b.contentHash = content.contentHash;
        b.streamRadius = 2;
        b.stationary = true;
        bots.push_back(std::make_unique<sim::BotClient>(b));
        sim::BotClient& bot = *bots.back();
        REQUIRE(bot.start());
        REQUIRE(pumpUntil(30.0, [&]
        { return bot.connected() && bot.character() && bot.haveInventory(); }));
        wait(2.0); // the ground loads and it comes to rest
        return bot;
    }
    glm::vec3 where(const sim::BotClient& b) const { return server->combatantOf(b.entityId())->position; }
    void wait(double seconds)
    {
        pumpUntil(seconds, []
        { return false; });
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
    // Dies where it stands; where it comes back.
    glm::vec3 dieAndRespawn(sim::BotClient& b)
    {
        server->debugKill(b.entityId(), 0);
        wait(0.3);
        const u32 id = b.sendAction(net::ActionKind::Respawn, {}, {});
        REQUIRE(pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        CHECK(b.result(id)->ok);
        wait(1.0);
        return where(b);
    }
};

float nearestSpot(const TownStart& s, const glm::vec3& at)
{
    float best = 1e9f;
    for (const auto& p : s.spots) best = std::min(best, glm::length(p - at));
    return best;
}

} // namespace

TEST_CASE("start: game.json says where new characters appear")
{
    CHECK(content().config.start.inTown); // the shipped game
    CHECK_FALSE(sim::GameServerConfig{}.startInTown); // tests that don't ask stay at the origin
    CHECK_FALSE(parseGameConfig("{}")->start.inTown);
    const auto town = parseGameConfig(R"({"start":{"place":"town","reach":500}})");
    REQUIRE(town);
    CHECK(town->start.inTown);
    CHECK(town->start.reach == doctest::Approx(500.0));
    CHECK_FALSE(parseGameConfig(R"({"start":{"place":"origin"}})")->start.inTown);
    for (const char* bad : {R"({"start":{"place":"moon"}})", R"({"start":{"place":3}})", R"({"start":{"reach":-1}})", R"({"start":{"reach":"far"}})", R"({"start":"town"})"})
    {
        std::string err;
        CHECK_MESSAGE(!parseGameConfig(bad, &err), bad);
        CHECK(err.find("start.place") != std::string::npos);
    }
}

TEST_CASE("start: the inn of the nearest walled town, on a floor inside the walls, for several seeds")
{
    const auto& c = content();
    for (const u64 seed : {u64{1337}, u64{1}, u64{3}, u64{42}, u64{12345}})
    {
        CAPTURE(seed);
        const WorldGenerator gen(seed, c.worldgen, c.blockRegistry, c.stamps);
        const auto s = findTownStart(gen, 8192.0f);
        REQUIRE(s);
        CHECK(s->spots.size() >= 8); // room for a few who start together

        // The same town whoever asks, whatever was looked at before.
        const WorldGenerator other(seed, c.worldgen, c.blockRegistry, c.stamps);
        for (i32 r = 6; r >= -6; --r) (void)other.placer().towns().siteInRegion(r, -r);
        const auto again = findTownStart(other, 8192.0f);
        REQUIRE(again);
        CHECK(again->town == s->town);
        CHECK(again->keeper == s->keeper);
        CHECK(again->spots == s->spots);

        // Every walled town that is nearer has no inn with room (none is, so far).
        const auto& towns = gen.placer().towns();
        const auto plans = towns.plansTouching(floorToInt(s->keeper.x), floorToInt(s->keeper.z), floorToInt(s->keeper.x), floorToInt(s->keeper.z));
        REQUIRE(plans.size() == 1);
        const TownPlan& plan = *plans.front();
        CHECK(plan.site.name == s->town);
        CHECK(walled(*plan.site.def));
        const double mine = std::hypot(plan.site.centerX, plan.site.centerZ);
        for (i32 rz = -5; rz <= 5; ++rz)
            for (i32 rx = -5; rx <= 5; ++rx)
                if (const auto o = towns.siteInRegion(rx, rz); o && walled(*o->def) && std::hypot(o->centerX, o->centerZ) < mine)
                {
                    const auto p = towns.planInRegion(rx, rz);
                    CHECK_FALSE((p && startInTown(*p)));
                }

        // Inside the ring of the town's wall pieces, on a full block, with room for a body and a roof.
        i32 minX = 1 << 30, minZ = 1 << 30, maxX = -(1 << 30), maxZ = -(1 << 30);
        for (const auto& part : plan.parts)
            if (part.stamp->meta.town && part.stamp->meta.town->district == "wall")
            {
                minX = std::min(minX, part.minX + part.sizeX);
                minZ = std::min(minZ, part.minZ + part.sizeZ);
                maxX = std::max(maxX, part.minX - 1);
                maxZ = std::max(maxZ, part.minZ - 1);
            }
        World world{gen, {}};
        for (const auto& p : s->spots)
        {
            CAPTURE(p.x);
            CAPTURE(p.z);
            const i32 x = floorToInt(p.x), y = floorToInt(p.y), z = floorToInt(p.z);
            CHECK(x >= minX);
            CHECK(x <= maxX);
            CHECK(z >= minZ);
            CHECK(z <= maxZ);
            CHECK(world.at(x, y - 1, z).shape() == VoxelShape::Full);
            bool clear = true, roof = false;
            for (i32 dz = -1; dz <= 1; ++dz)
                for (i32 dx = -1; dx <= 1; ++dx) clear = clear && world.at(x + dx, y, z + dz).isEmpty() && world.at(x + dx, y + 1, z + dz).isEmpty();
            for (i32 up = 2; up < 16; ++up) roof = roof || !world.at(x, y + up, z).isEmpty();
            CHECK(clear);
            CHECK(roof);
        }
    }
}

TEST_CASE("start: no walled town in reach means no town start")
{
    const auto& c = content();
    const WorldGenerator gen(1337, c.worldgen, c.blockRegistry, c.stamps);
    CHECK_FALSE(findTownStart(gen, 0.0f));
    CHECK_FALSE(findTownStart(gen, 100.0f)); // towns keep clear of the origin
    WorldGenData none = c.worldgen;
    none.params.towns.enabled = false;
    const WorldGenerator wild(1337, none, c.blockRegistry, c.stamps);
    CHECK_FALSE(findTownStart(wild, 8192.0f));
}

TEST_CASE("start over the network: a new character stands in the inn, bound there, and keeps its place later")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_start";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    const auto& c = content();
    const WorldGenerator gen(1337, c.worldgen, c.blockRegistry, c.stamps);
    const auto s = findTownStart(gen, static_cast<float>(c.config.start.reach));
    REQUIRE(s);
    {
        Harness h(27388, true, dir);
        auto* a = &h.join("Newcomer");
        const glm::vec3 first = h.where(*a);
        CHECK(nearestSpot(*s, first) < 0.3f); // it neither fell nor was pushed up
        auto* b = &h.join("Neighbour");
        CHECK(nearestSpot(*s, h.where(*b)) < 0.3f);
        CHECK(glm::length(h.where(*b) - first) > 0.9f); // beside, not inside

        // Bound there before talking to anyone: a death far away comes back to it.
        h.server->debugTeleport(a->entityId(), first + glm::vec3(120.0f, 40.0f, 0.0f));
        h.wait(1.0);
        CHECK(glm::length(h.dieAndRespawn(*a) - first) < 0.5f);

        // A restart: one that has walked off is where it was, with its bind point.
        const glm::vec2 dry = gen.dryNear(40.5f, 40.5f);
        const glm::vec3 away{dry.x, gen.surfaceHeight(floorToInt(dry.x), floorToInt(dry.y)) + 1.0f, dry.y};
        h.server->debugTeleport(a->entityId(), away);
        h.wait(2.0);
        const glm::vec3 left = h.where(*a);
        REQUIRE(glm::length(glm::vec2(left.x - away.x, left.z - away.z)) < 2.0f);
        h.restart(true);
        a = &h.join("Newcomer");
        CHECK(glm::length(h.where(*a) - left) < 1.5f);
        CHECK(glm::length(h.dieAndRespawn(*a) - first) < 0.5f);
        h.server->shutdown();
    }
    persist::Database db;
    REQUIRE(db.open(dir / "game.db"));
    const auto rec = persist::store::loadCharacter(db, "newcomer");
    REQUIRE(rec);
    CHECK(rec->hasBind);
    CHECK(rec->bindName == s->town);
    db.close();
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("start over the network: characters from before are not moved, and the origin is still the origin")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_start_old";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27389, false, dir); // as a load test runs it
        const auto fromOrigin = [&](const sim::BotClient& b)
        { return glm::length(glm::vec2(h.where(b).x, h.where(b).z)); };
        auto* a = &h.join("Oldtimer");
        CHECK(fromOrigin(*a) < 40.0f);
        const glm::vec3 left = h.where(*a);
        h.restart(true); // now the server starts people in a town
        a = &h.join("Oldtimer");
        CHECK(glm::length(h.where(*a) - left) < 1.5f);
        CHECK(glm::length(glm::vec2(h.dieAndRespawn(*a))) < 100.0f); // never bound: still world spawn
        auto& b = h.join("Younger");
        CHECK(fromOrigin(b) > 100.0f);
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27390, true, {}, false); // no towns in this world: world spawn, and no bind point
        auto& a = h.join("Pioneer");
        CHECK(glm::length(glm::vec2(h.where(a).x, h.where(a).z)) < 40.0f);
        h.server->shutdown();
    }
}
