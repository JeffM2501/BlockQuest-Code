// Wandering mobs (docs/AI_AND_NAVIGATION.md, "Wandering mobs"): biomes.json "mobs" tables and the
// game.json settings are read and checked; on a real server, mobs from the biome's table appear
// near a player in the wild (out of sight, never near a town), cave mobs appear in the caves
// around a player underground, and they leave when nobody is near.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/items/GearRoller.h"
#include "bq/net/ItemMessages.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/worldgen/TownPlanner.h"
#include "bq/worldgen/WorldGenerator.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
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

struct WanderHarness
{
    JobSystem jobs;
    std::unique_ptr<sim::GameServer> server;
    std::unique_ptr<sim::BotClient> bot;
    Clock::time_point start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;

    WanderHarness(u16 port, glm::vec2 spawn, const std::function<void(sim::GameServerConfig&)>& tweak = {})
    {
        sim::GameServerConfig cfg;
        cfg.host.port = port;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content().contentHash;
        cfg.host.tickRate = 20;
        cfg.allowDebugSpawn = true;
        cfg.vfs = &assets().vfs;
        cfg.startHour = 10.0;
        cfg.townFolk = false;
        cfg.wanderingMobs = true;
        if (tweak) tweak(cfg);
        server = std::make_unique<sim::GameServer>(content(), 1337, jobs, cfg);
        REQUIRE(server->start());
        sim::BotConfig b;
        b.port = port;
        b.name = "rambler";
        b.contentHash = content().contentHash;
        b.streamRadius = 3;
        b.stationary = true;
        b.spawn = spawn;
        bot = std::make_unique<sim::BotClient>(b);
        REQUIRE(bot->start());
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
            bot->update(now);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
};

float flat(glm::vec3 a, glm::vec3 b) { return glm::length(glm::vec2(a.x - b.x, a.z - b.z)); }

// Is any town square within `margin` of (x, z)?
bool townNear(const WorldGenerator& gen, float x, float z, float margin)
{
    const i32 m = static_cast<i32>(margin), ix = static_cast<i32>(std::floor(x)), iz = static_cast<i32>(std::floor(z));
    for (const auto& p : gen.placer().towns().plansTouching(ix - m, iz - m, ix + m, iz + m))
        if (p && p->site.def) return true;
    return false;
}

// A spot in the wild near the origin whose biome has surface mobs: no town within reach.
glm::vec2 wildSpot(const WorldGenerator& gen)
{
    const auto& w = content().config.wandering;
    for (int ring = 0; ring < 40; ++ring)
        for (int k = 0; k < 8; ++k)
        {
            const float a = static_cast<float>(k) * 0.785398f, r = 200.0f + static_cast<float>(ring) * 96.0f;
            const float x = std::cos(a) * r, z = std::sin(a) * r;
            if (townNear(gen, x, z, static_cast<float>(w.spawnMax + w.townMargin + 32.0))) continue;
            const auto& biome = content().worldgen.biomes[static_cast<size_t>(gen.biomeAt(static_cast<i32>(x), static_cast<i32>(z)))];
            if (biome.surfaceMobs.empty() || biome.mobDensity <= 0.0f || gen.wetAt(static_cast<i32>(x), static_cast<i32>(z))) continue;
            return {x, z};
        }
    FAIL("no wild spot near the origin");
    return {};
}

bool inList(const std::vector<BiomeMob>& list, const std::string& creature)
{
    return std::any_of(list.begin(), list.end(), [&](const BiomeMob& m)
    { return m.creature == creature; });
}

// Stage 14: is it in the list for a spot this far out and this deep (with some slack for followers)?
bool fitsList(const std::vector<BiomeMob>& list, const std::string& creature, float distance, float depth)
{
    return std::any_of(list.begin(), list.end(), [&](const BiomeMob& m)
    { return m.creature == creature && m.fits(distance + 8.0f, depth + 4.0f); });
}

} // namespace

TEST_CASE("wandering mobs: biome tables and settings are read and checked")
{
    auto biomes = parseBiomes(R"({"biomes":[{"name":"a","climate":[0,0],
        "mobs":{"density":0.5,"surface":[{"creature":"wolf","weight":3,"count":[2,3]},{"creature":"bandit"}],
                "cave":[{"creature":"skeleton","count":2}]}}]})");
    REQUIRE(biomes);
    const BiomeDef& b = (*biomes)[0];
    CHECK(b.mobDensity == doctest::Approx(0.5f));
    REQUIRE(b.surfaceMobs.size() == 2);
    CHECK(b.surfaceMobs[0].weight == doctest::Approx(3.0f));
    CHECK(b.surfaceMobs[0].countMin == 2);
    CHECK(b.surfaceMobs[0].countMax == 3);
    CHECK(b.surfaceMobs[1].weight == doctest::Approx(1.0f)); // defaults: weight 1, one at a time
    CHECK(b.surfaceMobs[1].countMax == 1);
    REQUIRE(b.caveMobs.size() == 1);
    CHECK(b.caveMobs[0].countMin == 2);

    std::string err;
    CHECK_FALSE(parseBiomes(R"({"biomes":[{"name":"a","climate":[0,0],"mobs":{"surface":[{"weight":1}]}}]})", &err));
    CHECK(err.find("no creature") != std::string::npos);
    CHECK_FALSE(parseBiomes(R"({"biomes":[{"name":"a","climate":[0,0],"mobs":{"cave":[{"creature":"wolf","count":[3,1]}]}}]})", &err));
    CHECK(err.find("count") != std::string::npos);
    CHECK_FALSE(parseBiomes(R"({"biomes":[{"name":"a","climate":[0,0],"mobs":{"density":-1}}]})", &err));

    // game.json settings, with their checks.
    auto cfg = parseGameConfig(R"({"wandering_mobs":{"per_player":4,"spawn_min":20,"spawn_max":50,"despawn":80}})");
    REQUIRE(cfg);
    CHECK(cfg->wandering.perPlayer == doctest::Approx(4.0));
    CHECK(cfg->wandering.despawn == doctest::Approx(80.0));
    CHECK_FALSE(parseGameConfig(R"({"wandering_mobs":{"spawn_max":50,"despawn":40}})", &err));
    CHECK(err.find("despawn") != std::string::npos);

    // Every shipped biome has mobs, all of them real, hostile creatures (content loading checks it).
    for (const auto& biome : content().worldgen.biomes)
    {
        INFO(biome.name);
        CHECK_FALSE(biome.surfaceMobs.empty());
        CHECK_FALSE(biome.caveMobs.empty());
        for (const auto* list : {&biome.surfaceMobs, &biome.caveMobs})
            for (const auto& m : *list)
            {
                const CreatureDef* c = content().combat.creature(m.creature);
                REQUIRE(c);
                CHECK_FALSE(c->npc);
            }
    }
}

TEST_CASE("wandering mobs: remote and deep creatures for levels 21-30 (Stage 14 milestone 10)")
{
    // min_distance and min_depth are read and checked.
    auto biomes = parseBiomes(R"({"biomes":[{"name":"a","climate":[0,0],
        "mobs":{"surface":[{"creature":"wolf","weight":3},{"creature":"ogre","min_distance":500}],
                "cave":[{"creature":"skeleton"},{"creature":"troll","weight":2,"min_depth":30}]}}]})");
    REQUIRE(biomes);
    const BiomeDef& b = (*biomes)[0];
    CHECK(b.surfaceMobs[0].minDistance == 0.0f);
    CHECK(b.surfaceMobs[1].minDistance == doctest::Approx(500.0f));
    CHECK(b.caveMobs[1].minDepth == doctest::Approx(30.0f));
    std::string err;
    CHECK_FALSE(parseBiomes(R"({"biomes":[{"name":"a","climate":[0,0],"mobs":{"surface":[{"creature":"wolf","min_depth":10}]}}]})", &err));
    CHECK(err.find("min_depth is for the cave list") != std::string::npos);
    CHECK_FALSE(parseBiomes(R"({"biomes":[{"name":"a","climate":[0,0],"mobs":{"cave":[{"creature":"wolf","min_distance":-1}]}}]})", &err));
    CHECK(err.find("must be >= 0") != std::string::npos);

    // The pick: entries that don't fit the spot are left out, and the others share the odds.
    const auto& s = b.surfaceMobs;
    CHECK(pickBiomeMob(s, 100.0f, 0.0f, 0.0)->creature == "wolf");
    CHECK(pickBiomeMob(s, 100.0f, 0.0f, 0.99)->creature == "wolf");
    CHECK(pickBiomeMob(s, 100.0f, 0.0f, 1.0)->creature == "wolf");
    CHECK(pickBiomeMob(s, 600.0f, 0.0f, 0.5)->creature == "wolf");  // 3 of 4
    CHECK(pickBiomeMob(s, 600.0f, 0.0f, 0.8)->creature == "ogre");  // the last quarter
    CHECK(pickBiomeMob(s, 500.0f, 0.0f, 0.99)->creature == "ogre"); // from exactly min_distance
    const auto& c = b.caveMobs;
    CHECK(pickBiomeMob(c, 0.0f, 10.0f, 0.9)->creature == "skeleton");
    CHECK(pickBiomeMob(c, 0.0f, 40.0f, 0.2)->creature == "skeleton"); // 1 of 3
    CHECK(pickBiomeMob(c, 0.0f, 40.0f, 0.5)->creature == "troll");
    const std::vector<BiomeMob> onlyRemote{BiomeMob{"ogre", 1.0f, 1, 1, 500.0f, 0.0f}};
    CHECK(pickBiomeMob(onlyRemote, 100.0f, 0.0f, 0.5) == nullptr);
    CHECK(pickBiomeMob({}, 0.0f, 0.0f, 0.5) == nullptr);

    // The shipped levels: the cap is 30, with an XP step for every level under it.
    const ProgressionDef& prog = content().combat.progression();
    CHECK(prog.levelCap == 30);
    CHECK(prog.xpToNext.size() == 29);
    CHECK(prog.xpFor(29) > prog.xpFor(20));
    CHECK(prog.xpFor(30) == 0);

    // Creatures for every level 21 to 30 but 29, each placed somewhere remote or deep, with loot
    // that drops seals, and tougher than the level 18 Mountain Reaver.
    const CreatureDef* reaver = content().combat.creature("mountain_reaver");
    REQUIRE(reaver);
    const std::map<std::string, int> fresh{{"rime_stalker", 21}, {"storm_archer", 22}, {"tomb_guardian", 23}, {"storm_reaver", 24}, {"glacier_ogre", 25},
        {"dune_sorcerer", 26}, {"deep_troll", 27}, {"deep_wight", 28}, {"bone_colossus", 30}};
    std::set<int> levels;
    for (const auto& [id, level] : fresh)
    {
        CAPTURE(id);
        const CreatureDef* cr = content().combat.creature(id);
        REQUIRE(cr);
        CHECK(cr->level == level);
        CHECK_FALSE(cr->npc);
        CHECK(cr->xp > reaver->xp);
        CHECK(cr->health > 540);
        levels.insert(cr->level);
        const LootTable* t = content().items.lootTable(cr->loot);
        REQUIRE(t);
        for (const auto& set : content().items.sets())
            CHECK(std::any_of(t->entries.begin(), t->entries.end(), [&](const LootEntry& e)
            { return e.item == set.seal; }));
        bool placed = false;
        for (const auto& biome : content().worldgen.biomes)
        {
            for (const auto& m : biome.surfaceMobs)
                if (m.creature == id)
                {
                    placed = true;
                    CHECK(m.minDistance >= 600.0f);
                }
            for (const auto& m : biome.caveMobs)
                if (m.creature == id)
                {
                    placed = true;
                    CHECK(m.minDepth >= 24.0f);
                }
        }
        CHECK(placed);
    }
    CHECK(levels.size() == 9);
    // Melee ones grow with level.
    const CreatureDef* troll = content().combat.creature("deep_troll");
    const CreatureDef* colossus = content().combat.creature("bone_colossus");
    CHECK(troll->damage > reaver->damage);
    CHECK(colossus->health > troll->health);
    CHECK(colossus->armor > troll->armor);
    // No level 21+ creature near the start or in shallow caves.
    for (const auto& biome : content().worldgen.biomes)
    {
        for (const auto& m : biome.surfaceMobs)
            if (content().combat.creature(m.creature)->level > 20) CHECK(m.minDistance >= 600.0f);
        for (const auto& m : biome.caveMobs)
            if (content().combat.creature(m.creature)->level > 20) CHECK(m.minDepth >= 24.0f);
        // Every cave list has the deep ones.
        CHECK(inList(biome.caveMobs, "bone_colossus"));
    }
}

TEST_CASE("wandering mobs: they spawn near a player in the wild, never by a town, and leave when nobody is near")
{
    WorldGenerator gen(1337, content().worldgen, content().blockRegistry, content().stamps);
    const auto& w = content().config.wandering;
    const glm::vec2 spot = wildSpot(gen);
    INFO("wild spot " << spot.x << ", " << spot.y);
    WanderHarness h(27264, spot);
    REQUIRE(h.pumpUntil(15.0, [&]
    { return h.bot->connected(); }));

    // The first group appears within a few spawn intervals, out of sight but not far.
    std::vector<sim::GameServer::WandererInfo> seen;
    REQUIRE(h.pumpUntil(w.interval * 4.0 + 10.0, [&]
    {
        seen = h.server->wanderers();
        return !seen.empty();
    }));
    const glm::vec3 player{spot.x, 0.0f, spot.y};
    std::set<int> groups;
    for (const auto& m : seen)
    {
        INFO(m.creature << " at " << m.position.x << ", " << m.position.y << ", " << m.position.z);
        const float d = flat(m.position, player);
        CHECK(d >= static_cast<float>(w.spawnMin) - 4.0f); // followers stand up to ~2 m from their leader
        CHECK(d <= static_cast<float>(w.spawnMax) + 4.0f);
        CHECK_FALSE(townNear(gen, m.position.x, m.position.z, static_cast<float>(w.townMargin)));
        // On the surface (not in a cave under the player).
        CHECK(m.position.y >= gen.surfaceHeight(static_cast<i32>(std::floor(m.position.x)), static_cast<i32>(std::floor(m.position.z))) - 1.0f);
        // From the table of the biome where it spawned (the first sighting: it hasn't roamed far).
        const auto& biome = content().worldgen.biomes[static_cast<size_t>(gen.biomeAt(static_cast<i32>(m.position.x), static_cast<i32>(m.position.z)))];
        bool fromNearby = inList(biome.surfaceMobs, m.creature);
        for (int dx = -1; dx <= 1 && !fromNearby; ++dx) // a follower may stand just over a border
            for (int dz = -1; dz <= 1 && !fromNearby; ++dz)
                fromNearby = inList(content().worldgen.biomes[static_cast<size_t>(gen.biomeAt(static_cast<i32>(m.position.x) + dx * 4, static_cast<i32>(m.position.z) + dz * 4))].surfaceMobs, m.creature);
        CHECK(fromNearby);
        // Stage 14: level 21+ creatures only this far out.
        bool fits = false;
        for (int dx = -1; dx <= 1 && !fits; ++dx)
            for (int dz = -1; dz <= 1 && !fits; ++dz)
                fits = fitsList(content().worldgen.biomes[static_cast<size_t>(gen.biomeAt(static_cast<i32>(m.position.x) + dx * 4, static_cast<i32>(m.position.z) + dz * 4))].surfaceMobs,
                    m.creature, glm::length(glm::vec2(m.position.x, m.position.z)), 0.0f);
        CHECK(fits);
        groups.insert(m.group);
    }
    // A group's followers name its leader.
    for (const auto& m : seen)
        if (m.leader)
            CHECK(std::any_of(seen.begin(), seen.end(), [&](const auto& o)
            { return o.id == m.leader && o.group == m.group; }));

    // The player goes far away: the wanderers left behind leave.
    std::set<net::NetId> before;
    for (const auto& m : h.server->wanderers()) before.insert(m.id);
    h.server->debugTeleport(h.bot->entityId(), {spot.x + 2000.0f, gen.surfaceHeight(static_cast<i32>(spot.x) + 2000, static_cast<i32>(spot.y)) + 1.0f, spot.y});
    CHECK(h.pumpUntil(5.0, [&]
    {
        for (const auto& m : h.server->wanderers())
            if (before.contains(m.id)) return false;
        return true;
    }));
}

TEST_CASE("wandering mobs: a player in a cave meets cave mobs in the caves around them")
{
    WorldGenerator gen(1337, content().worldgen, content().blockRegistry, content().stamps);
    const auto& w = content().config.wandering;
    const BlockRegistry& blocks = content().blockRegistry;
    // A cave floor, deep enough to count as a cave, near a wild spot.
    const glm::vec2 wild = wildSpot(gen);
    std::optional<glm::vec3> cave;
    const i32 cx0 = static_cast<i32>(std::floor(wild.x / kChunkSize)), cz0 = static_cast<i32>(std::floor(wild.y / kChunkSize));
    for (i32 r = 0; r <= 4 && !cave; ++r)
        for (i32 dz = -r; dz <= r && !cave; ++dz)
            for (i32 dx = -r; dx <= r && !cave; ++dx)
            {
                if (std::max(std::abs(dx), std::abs(dz)) != r) continue;
                const ColumnCoord col{cx0 + dx, cz0 + dz};
                const auto chunks = gen.generateColumn(col);
                auto at = [&](i32 lx, i32 y, i32 lz) -> Voxel
                {
                    const i32 row = static_cast<i32>(std::floor(static_cast<float>(y) / kChunkSize)) - kMinChunkY;
                    if (row < 0 || row >= kChunkRows) return Voxel{};
                    return chunks[static_cast<size_t>(row)].get(lx, y - (row + kMinChunkY) * kChunkSize, lz);
                };
                auto clear = [&](Voxel v)
                { return v.isEmpty() || (!blocks.solid(v.material()) && !blocks.liquid(v.material())); };
                for (i32 lz = 4; lz < kChunkSize - 4 && !cave; lz += 2)
                    for (i32 lx = 4; lx < kChunkSize - 4 && !cave; lx += 2)
                    {
                        const i32 wx = col.x * kChunkSize + lx, wz = col.z * kChunkSize + lz;
                        if (townNear(gen, static_cast<float>(wx), static_cast<float>(wz), static_cast<float>(w.spawnMax + w.townMargin + 16.0))) continue;
                        const float surface = gen.surfaceHeight(wx, wz);
                        for (i32 y = static_cast<i32>(surface) - static_cast<i32>(w.caveDepth) - 4; y > kWorldMinY + 2; --y)
                        {
                            const Voxel floor = at(lx, y - 1, lz);
                            if (!floor.isEmpty() && blocks.solid(floor.material()) && clear(at(lx, y, lz)) && clear(at(lx, y + 1, lz)))
                            {
                                cave = glm::vec3(static_cast<float>(wx) + 0.5f, static_cast<float>(y), static_cast<float>(wz) + 0.5f);
                                break;
                            }
                        }
                    }
            }
    REQUIRE_MESSAGE(cave, "no cave near " << wild.x << ", " << wild.y);
    INFO("cave at " << cave->x << ", " << cave->y << ", " << cave->z);

    WanderHarness h(27266, {cave->x, cave->z});
    REQUIRE(h.pumpUntil(15.0, [&]
    { return h.bot->connected(); }));
    // (Surface mobs may have come while the bot stood on the ground above: only newcomers count.)
    std::set<net::NetId> surface;
    for (const auto& m : h.server->wanderers()) surface.insert(m.id);
    h.server->debugTeleport(h.bot->entityId(), *cave);
    // Caves are sparse, so give it a while: each attempt tries a handful of spots.
    std::vector<sim::GameServer::WandererInfo> seen;
    REQUIRE(h.pumpUntil(w.interval * 10.0 + 10.0, [&]
    {
        seen.clear();
        for (const auto& m : h.server->wanderers())
            if (!surface.contains(m.id)) seen.push_back(m);
        return !seen.empty();
    }));
    for (const auto& m : seen)
    {
        INFO(m.creature << " at " << m.position.x << ", " << m.position.y << ", " << m.position.z);
        const i32 mx = static_cast<i32>(std::floor(m.position.x)), mz = static_cast<i32>(std::floor(m.position.z));
        CHECK(m.position.y < gen.surfaceHeight(mx, mz) - 2.0f); // underground
        CHECK(std::abs(m.position.y - cave->y) <= 13.0f);
        bool fromNearby = false;
        for (int dx = -1; dx <= 1 && !fromNearby; ++dx)
            for (int dz = -1; dz <= 1 && !fromNearby; ++dz)
                fromNearby = inList(content().worldgen.biomes[static_cast<size_t>(gen.biomeAt(mx + dx * 4, mz + dz * 4))].caveMobs, m.creature);
        CHECK(fromNearby);
        // Stage 14: deep creatures only this deep.
        bool fits = false;
        for (int dx = -1; dx <= 1 && !fits; ++dx)
            for (int dz = -1; dz <= 1 && !fits; ++dz)
                fits = fitsList(content().worldgen.biomes[static_cast<size_t>(gen.biomeAt(mx + dx * 4, mz + dz * 4))].caveMobs, m.creature,
                    glm::length(glm::vec2(m.position.x, m.position.z)), gen.surfaceHeight(mx, mz) - m.position.y);
        CHECK(fits);
    }
}

// ---- rare creatures (Stage 15 milestone 5; docs/COMBAT.md#rare-creatures) -----------------------

TEST_CASE("rare creatures: eight, two per band, places and uniques checked; unique affixes are never rolled")
{
    const auto& c = content();
    std::map<int, int> bands; // 8-12, 13-18, 19-24, 25-30
    std::vector<const CreatureDef*> rares;
    for (const auto& d : c.combat.creatures())
        if (d.rare)
        {
            CAPTURE(d.id);
            rares.push_back(&d);
            CHECK(d.level >= 8);
            CHECK(d.level <= 30);
            ++bands[d.level <= 12 ? 0 : d.level <= 18 ? 1 :
                    d.level <= 24                     ? 2 :
                                                        3];
            CHECK(d.rare->respawnMin == doctest::Approx(3600.0));
            CHECK(d.rare->respawnMax == doctest::Approx(10800.0));
            CHECK(d.rare->uniqueChance == doctest::Approx(0.2));
            CHECK(c.items.lootTable(d.loot) != nullptr);
            // Its unique: the roller puts the affix first.
            GearRoll roll;
            roll.slot = *equipSlotFromString(d.rare->uniqueSlot);
            roll.level = d.level;
            for (const auto& f : d.rare->uniqueFocus) roll.focus.push_back(*gearFocusFromString(f));
            roll.affix = d.rare->uniqueAffix;
            roll.seed = 42;
            std::string why;
            const auto g = rollGear(c.items, roll, &why);
            REQUIRE_MESSAGE(g, why);
            REQUIRE_FALSE(g->affixes.empty());
            CHECK(g->affixes[0] == d.rare->uniqueAffix);
        }
    CHECK(rares.size() == 8);
    for (int b = 0; b < 4; ++b) CHECK(bands[b] == 2);
    CHECK(rareContentError(c).empty());
    // Ordinary rolled gear never gets a unique or Heroic affix.
    for (u64 seed = 1; seed <= 300; ++seed)
    {
        GearRoll roll;
        roll.slot = kRollSlots[seed % kRollSlots.size()];
        roll.level = 30;
        roll.focus = {static_cast<GearFocus>(seed % 4)};
        roll.seed = seed;
        if (auto g = rollGear(c.items, roll, nullptr))
            for (const auto& a : g->affixes)
            {
                const AffixDef* ad = c.items.affix(a);
                REQUIRE(ad);
                CHECK_FALSE(ad->unique);
                CHECK_FALSE(ad->heroic);
            }
    }
    // The checks: a biome that doesn't exist, an affix that isn't unique.
    GameContent bad = c;
    auto edit = [&](const std::string& id, const std::function<void(RareDef&)>& fn)
    {
        bad = c;
        for (auto& d : const_cast<std::vector<CreatureDef>&>(bad.combat.creatures()))
            if (d.id == id) fn(*d.rare);
        return rareContentError(bad);
    };
    CHECK(edit("greyjaw", [](RareDef& r)
    { r.biomes = {"lava_sea"}; })
              .find("is not a biome") != std::string::npos);
    CHECK(edit("greyjaw", [](RareDef& r)
    { r.uniqueAffix = "swift"; })
              .find("needs \"unique\": true") != std::string::npos);
    CHECK(edit("greyjaw", [](RareDef& r)
    { r.uniqueSlot = "chest"; })
              .find("not allowed in chest") != std::string::npos);
}

namespace
{

// A spot in the wild whose surroundings (out past the spawn ring) are all in `biomes`.
std::optional<glm::vec2> biomeSpot(const WorldGenerator& gen, const std::vector<std::string>& biomes)
{
    const auto& w = content().config.wandering;
    auto in = [&](float x, float z)
    {
        const auto& b = content().worldgen.biomes[static_cast<size_t>(gen.biomeAt(static_cast<i32>(x), static_cast<i32>(z)))];
        return std::find(biomes.begin(), biomes.end(), b.name) != biomes.end() && !gen.wetAt(static_cast<i32>(x), static_cast<i32>(z));
    };
    for (int ring = 0; ring < 60; ++ring)
        for (int k = 0; k < 16; ++k)
        {
            const float a = static_cast<float>(k) * 0.3927f, r = 150.0f + static_cast<float>(ring) * 64.0f;
            const float x = std::cos(a) * r, z = std::sin(a) * r;
            if (!in(x, z) || townNear(gen, x, z, static_cast<float>(w.spawnMax + w.townMargin + 32.0))) continue;
            bool all = true;
            for (int j = 0; j < 12 && all; ++j)
                for (float d : {static_cast<float>(w.spawnMin), static_cast<float>(w.spawnMax)})
                    all = all && in(x + std::cos(j * 0.5236f) * d, z + std::sin(j * 0.5236f) * d);
            if (all) return glm::vec2(x, z);
        }
    return std::nullopt;
}

} // namespace

TEST_CASE("rare creatures: one appears in its biome, at most one at a time; a kill starts its timer and may drop its unique")
{
    WorldGenerator gen(1337, content().worldgen, content().blockRegistry, content().stamps);
    const auto spot = biomeSpot(gen, {"forest", "plains"});
    REQUIRE(spot);
    INFO("spot " << spot->x << ", " << spot->y);
    WanderHarness h(27365, *spot, [](sim::GameServerConfig& cfg)
    {
        cfg.rareChance = 1.0;
        cfg.rareTimerScale = 0.001; // 3.6 .. 10.8 s
        cfg.rareUniqueChance = 1.0;
    });
    auto& b = *h.bot;
    REQUIRE(h.pumpUntil(15.0, [&]
    { return b.connected() && b.self().maxHealth > 0; }));
    // Greyjaw: ready within 3.6 s, then the next wandering spawn is it.
    const double interval = content().config.wandering.interval;
    REQUIRE(h.pumpUntil(interval * 4.0 + 10.0, [&]
    { return h.server->rareInfo("greyjaw").alive != 0; }));
    const net::NetId rare = h.server->rareInfo("greyjaw").alive;
    CHECK(h.server->rareInfo("hrimfang").alive == 0); // snow only
    REQUIRE(h.pumpUntil(5.0, [&]
    {
        const auto& known = b.knownCreatures();
        return std::find(known.begin(), known.end(), rare) != known.end();
    }));
    CHECK(b.archetypeOf(rare) == ItemDatabase::hashId("greyjaw"));
    // At most one: more spawns come, but no second Greyjaw.
    h.pumpUntil(interval * 2.0, []
    { return false; });
    size_t greyjaws = 0;
    for (const auto& m : h.server->wanderers()) greyjaws += m.creature == "greyjaw";
    CHECK(greyjaws == 1);
    // The kill: its timer starts (1-3 hours, scaled), and its unique is in the corpse.
    const glm::vec3 at = h.server->combatantOf(rare)->position;
    h.server->debugKill(rare, b.entityId());
    const auto info = h.server->rareInfo("greyjaw");
    CHECK(info.alive == 0);
    CHECK(info.readyIn >= 3.5);
    CHECK(info.readyIn <= 10.9);
    h.server->debugTeleport(b.entityId(), at + glm::vec3(1.0f, 0.5f, 0.0f));
    h.pumpUntil(1.0, []
    { return false; });
    const u32 open = b.sendAction(net::ActionKind::LootCreature, {static_cast<i32>(rare), 0});
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.result(open).has_value(); }));
    REQUIRE_MESSAGE(b.result(open)->ok, b.result(open)->message);
    const u32 all = b.sendAction(net::ActionKind::LootAll);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.result(all).has_value(); }));
    bool unique = false;
    REQUIRE(h.pumpUntil(3.0, [&]
    {
        for (int i = 0; i < kInventorySlots; ++i)
            if (const auto* g = std::get_if<GearInstance>(&b.inventory().at(i)); g && !g->affixes.empty() && g->affixes[0] == "greyjaws") unique = true;
        return unique;
    }));
}
