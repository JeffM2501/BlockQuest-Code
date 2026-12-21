// Dungeon layouts from room stamps (Stage 5; docs/DUNGEONS.md, ADR-0021): deterministic per seed,
// no overlaps, doors joined or walled up, the boss room last, every room reachable on foot, and
// the generated voxels identical wherever they're built.
#include <doctest.h>

#include "bq/game/GameContent.h"
#include "bq/nav/NavGrid.h"
#include "bq/persist/CharacterStore.h"
#include "bq/persist/Database.h"
#include "bq/sim/ServerWorld.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/worldgen/Dungeon.h"
#include "bq/worldgen/WorldGenerator.h"

#include <glm/geometric.hpp>

#include <map>
#include <memory>
#include <set>

using namespace bq;

namespace
{

vfs::AssetSystem& assets()
{
    static vfs::AssetSystem a;
    static bool ready = false;
    if (!ready)
    {
        REQUIRE(vfs::initAssetSystem(a, CommandLine{}));
        ready = true;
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

glm::ivec3 dirVec(Orientation o)
{
    switch (o)
    {
        case Orientation::North: return {0, 0, -1};
        case Orientation::East: return {1, 0, 0};
        case Orientation::South: return {0, 0, 1};
        default: return {-1, 0, 0};
    }
}

// Navigation straight from a generator (columns built on demand).
struct GenSource : nav::NavSource
{
    const ColumnSource& gen;
    mutable std::map<std::pair<i32, i32>, std::vector<Chunk>> cache;
    explicit GenSource(const ColumnSource& g) : gen(g) {}
    const std::vector<Chunk>& col(ColumnCoord c) const
    {
        auto key = std::make_pair(c.x, c.z);
        auto it = cache.find(key);
        if (it == cache.end()) it = cache.emplace(key, gen.generateColumn(c)).first;
        return it->second;
    }
    bool columnReady(ColumnCoord) const override { return true; }
    u32 columnVersion(ColumnCoord) const override { return 0; }
    const std::vector<Chunk>* columnChunks(ColumnCoord c) const override { return &col(c); }
    Voxel voxelAt(i32 x, i32 y, i32 z) const override
    {
        if (y < kWorldMinY || y >= kWorldMaxY) return Voxel::air();
        const auto& chunks = col({floorDiv(x, kChunkSize), floorDiv(z, kChunkSize)});
        const i32 ry = y - kWorldMinY;
        return chunks[static_cast<size_t>(ry / kChunkSize)].get(floorMod(x, kChunkSize), ry % kChunkSize, floorMod(z, kChunkSize));
    }
};

} // namespace

TEST_CASE("dungeon: the crypt's data and room stamps load")
{
    const auto& c = content();
    const DungeonDef* crypt = c.dungeons.find("crypt");
    REQUIRE(crypt);
    CHECK(crypt->boss == "bone_warden");
    for (const auto& [role, list] : crypt->pool)
        for (const auto& id : list)
        {
            const CookedStamp* s = c.stamps.find(id);
            REQUIRE(s);
            REQUIRE(s->meta.room);
            CHECK(s->meta.room->role == role);
        }
    // The overworld entrance stamp defines a dungeon_entry waiting zone, and the entrance & boss
    // room stamps define dungeon_exit waiting zones.
    const CookedStamp* owEntrance = c.stamps.find("crypt_entrance");
    REQUIRE(owEntrance);
    CHECK(std::any_of(owEntrance->meta.zones.begin(), owEntrance->meta.zones.end(),
        [](const StampZone& z)
    { return z.type == StampZoneType::DungeonEntry && z.tag == "crypt"; }));
    const CookedStamp* antechamber = c.stamps.find("crypt_antechamber");
    REQUIRE(antechamber);
    CHECK(std::any_of(antechamber->meta.zones.begin(), antechamber->meta.zones.end(),
        [](const StampZone& z)
    { return z.type == StampZoneType::DungeonExit && z.tag.empty(); }));
    const CookedStamp* bossArena = c.stamps.find("crypt_boss_arena");
    REQUIRE(bossArena);
    CHECK(std::any_of(bossArena->meta.zones.begin(), bossArena->meta.zones.end(),
        [](const StampZone& z)
    { return z.type == StampZoneType::DungeonExit && z.tag == "cleared"; }));

    // Dungeon rooms never show up in the overworld.
    const WorldGenerator gen(1234, c.worldgen, c.blockRegistry, c.stamps);
    for (const auto& p : gen.placer().placementsTouching(-2048, -2048, 2048, 2048)) CHECK_FALSE(p.stamp->meta.isDungeonRoom());
}

TEST_CASE("dungeon: what a dungeon names fits together: boss, rewards, creature levels, entrances (Stage 15 milestone 1)")
{
    const auto& c = content();
    CHECK(dungeonContentError(c, c.dungeons, nullptr).empty());
    // The crypt with one thing changed at a time.
    auto withCrypt = [&](const std::string& change) -> std::string
    {
        std::string json = R"({ "dungeons": [ { "id": "crypt", "name": "The Sunken Crypt", "level": 6, "max_players": 5,
            "rooms": { "min": 7, "max": 9 }, "treasure_rooms": 1,
            "pool": { "entrance": ["crypt_antechamber"], "corridor": ["crypt_hall", "crypt_stairs", "crypt_junction"],
                      "combat": ["crypt_ossuary", "crypt_ledge_hall", "crypt_chapel"], "treasure": ["crypt_vault"], "boss": ["crypt_boss_arena"] },
            "wall_block": "crypt_stone", "chest_block": "crypt_chest", "barrier_block": "barrier",
            "boss": "bone_warden", "rewards": ["warden_core_drop", "warden_spoils"] CHANGE } ] })";
        json.replace(json.find("CHANGE"), 6, change);
        DungeonDatabase db;
        std::vector<std::string> errors;
        db.parse(json, "test", errors);
        // The other shipped dungeons as they are, so their entrances still name a dungeon.
        for (const auto& path : assets().vfs.list("assets:/data/dungeons"))
            if (path.ends_with(".json") && !path.ends_with("/crypt.json")) db.parse(assets().vfs.readText(path).value_or(""), path, errors);
        REQUIRE_MESSAGE(errors.empty(), (errors.empty() ? std::string() : errors.front()));
        return dungeonContentError(c, db, nullptr);
    };
    CHECK(withCrypt("").empty());
    auto refused = [&](const std::string& change, const std::string& part)
    {
        const std::string why = withCrypt(change);
        CHECK_MESSAGE(why.find(part) != std::string::npos, change << " -> " << why);
    };
    // A later key wins in the parser's JSON, so each change overrides the line above.
    refused(R"(, "boss": "wraith_lord")", "names no creature");
    refused(R"(, "boss": "skeleton")", "is not a boss creature");
    refused(R"(, "level": 12)", "a level 12 dungeon's boss must be 12 to 17");
    refused(R"(, "level": 9)", "spawns skeleton (level 6); a level 9 dungeon's creatures must be 7 to 12");
    refused(R"(, "rewards": ["no_such_table"])", "reward 'no_such_table' names no loot table");
    refused(R"(, "pool": { "entrance": ["crypt_antechamber"], "corridor": ["crypt_hall"], "boss": ["crypt_chapel"] })", "no boss room spawns its boss");
    refused(R"(, "id": "nowhere")", "no overworld stamp has a dungeon_entry zone");
    // With the crypt gone, the crypt entrance's zone names no dungeon.
    {
        DungeonDatabase none;
        CHECK(dungeonContentError(c, none, nullptr).find("_entrance: dungeon_entry zone names no dungeon") != std::string::npos);
    }
}

TEST_CASE("dungeon: layouts are deterministic, joined door to door, never overlap, boss last")
{
    const auto& c = content();
    for (const DungeonDef& def : c.dungeons.dungeons()) // Stage 15: every dungeon, not just the crypt
    {
        CAPTURE(def.id);
        std::set<std::string> shapes;
        for (u64 seed = 1; seed <= 150; ++seed)
        {
            CAPTURE(seed);
            std::string err;
            const auto L = assembleDungeon(def, c.stamps, seed, &err);
            REQUIRE_MESSAGE(L, err);
            const auto again = assembleDungeon(def, c.stamps, seed);
            REQUIRE(again);
            REQUIRE(again->rooms.size() == L->rooms.size());
            std::string shape;
            for (size_t i = 0; i < L->rooms.size(); ++i)
            {
                CHECK(again->rooms[i].stamp == L->rooms[i].stamp);
                CHECK(again->rooms[i].min == L->rooms[i].min);
                shape += L->rooms[i].stamp->meta.id + std::to_string(L->rooms[i].placed.rotation) + ";";
            }
            shapes.insert(shape);

            const int n = static_cast<int>(L->rooms.size());
            CHECK(n >= def.roomsMin);
            CHECK(n <= def.roomsMax);
            CHECK(L->rooms[0].role == "entrance");
            REQUIRE(L->bossRoom > 0);
            CHECK(L->rooms[static_cast<size_t>(L->bossRoom)].role == "boss");
            int treasure = 0, maxDepth = 0;
            for (const auto& r : L->rooms)
            {
                treasure += r.role == "treasure";
                if (r.role != "treasure") maxDepth = std::max(maxDepth, r.depth);
            }
            CHECK(treasure == def.treasureRooms);
            CHECK(L->rooms[static_cast<size_t>(L->bossRoom)].depth == maxDepth); // the end of the chain
            for (int i = 0; i < n; ++i)
                for (int j = i + 1; j < n; ++j)
                {
                    const auto& a = L->rooms[static_cast<size_t>(i)];
                    const auto& b = L->rooms[static_cast<size_t>(j)];
                    const bool overlap = a.min.x < b.max.x && b.min.x < a.max.x && a.min.y < b.max.y && b.min.y < a.max.y && a.min.z < b.max.z && b.min.z < a.max.z;
                    CHECK_FALSE(overlap);
                }
            // Every used door faces a used door of another room, cell to cell.
            int used = 0;
            for (const auto& r : L->rooms)
                for (const auto& d : r.doors)
                {
                    if (!d.used) continue;
                    ++used;
                    bool matched = false;
                    for (const auto& o : L->rooms)
                        for (const auto& od : o.doors)
                            matched |= od.used && od.cell == d.cell + dirVec(d.dir) && od.dir == rotateCW(d.dir, 2);
                    CHECK(matched);
                }
            CHECK(used == 2 * (n - 1)); // a tree: n - 1 connections
        }
        CHECK(shapes.size() > (def.id == "crypt" ? 20u : 5u)); // seeds really do give different layouts
    }
}

TEST_CASE("dungeon: generated voxels are identical everywhere, unused doors are walled, every room is reachable")
{
    const auto& c = content();
    for (const DungeonDef& def : c.dungeons.dungeons()) // Stage 15: every dungeon, not just the crypt
    {
        CAPTURE(def.id);
        for (u64 seed : {3ull, 17ull, 99ull})
        {
            CAPTURE(seed);
            auto L = assembleDungeon(def, c.stamps, seed);
            REQUIRE(L);
            const DungeonGenerator a(def, *L, c.blockRegistry), b(def, *L, c.blockRegistry);
            const ColumnCoord spawnCol{floorDiv(floorToInt(L->spawn.x), kChunkSize), floorDiv(floorToInt(L->spawn.z), kChunkSize)};
            CHECK(sim::hashColumn(a.generateColumn(spawnCol)) == sim::hashColumn(b.generateColumn(spawnCol)));
            // Arriving players spawn outside the entrance room's exit waiting zone.
            for (const auto& dz : L->zones)
                if (dz.room == 0 && dz.zone.type == StampZoneType::DungeonExit) CHECK_FALSE(dz.zone.contains(L->spawn));

            GenSource src(a);
            const glm::ivec3 sp{floorToInt(L->spawn.x), floorToInt(L->spawn.y), floorToInt(L->spawn.z)};
            CHECK(src.voxelAt(sp.x, sp.y, sp.z).isEmpty());
            CHECK(src.voxelAt(sp.x, sp.y + 1, sp.z).isEmpty());
            CHECK_FALSE(src.voxelAt(sp.x, sp.y - 1, sp.z).isEmpty());
            CHECK(a.surfaceHeight(sp.x, sp.z) + 1.0f == doctest::Approx(L->spawn.y));

            for (const auto& r : L->rooms)
                for (const auto& d : r.doors)
                    if (!d.used)
                        for (const auto& cell : DungeonGenerator::doorCells(d)) CHECK(src.voxelAt(cell.x, cell.y, cell.z) == a.wall());

            nav::NavGrid navGrid(src, c.blockRegistry);
            nav::PathQuery q;
            q.maxNodes = 20000;
            q.maxRadius = 400.0f;
            for (size_t i = 1; i < L->rooms.size(); ++i)
            {
                const auto& r = L->rooms[i];
                CAPTURE(r.tag);
                // Somewhere standable inside the room, near its centre.
                std::optional<glm::vec3> goal;
                for (int ring = 0; ring < 6 && !goal; ++ring)
                    for (int dz = -ring; dz <= ring && !goal; ++dz)
                        for (int dx = -ring; dx <= ring && !goal; ++dx)
                        {
                            const i32 x = (r.min.x + r.max.x) / 2 + dx, z = (r.min.z + r.max.z) / 2 + dz;
                            for (float f : navGrid.floors(x, z))
                                if (f > static_cast<float>(r.min.y) && f < static_cast<float>(r.max.y) - 1.0f)
                                {
                                    goal = glm::vec3(static_cast<float>(x) + 0.5f, f, static_cast<float>(z) + 0.5f);
                                    break;
                                }
                        }
                REQUIRE(goal);
                CHECK(navGrid.findPath(L->spawn, *goal, q).found);
            }
        }
    }
}

TEST_CASE("dungeon: bad room stamps and dungeon definitions are rejected")
{
    // A door that isn't on its edge.
    auto bad = parseStampMeta(R"({"id":"r","type":"dungeon_room","size":[5,6,5],"anchor":[2,1,2],
        "room":{"role":"combat","doors":[{"pos":[2,1,2],"dir":"N"}]}})");
    CHECK_FALSE(bad.meta);
    CHECK(bad.error.find("N edge") != std::string::npos);
    // No doors at all.
    bad = parseStampMeta(R"({"id":"r","type":"dungeon_room","size":[5,6,5],"anchor":[2,1,2],"room":{"role":"combat","doors":[]}})");
    CHECK_FALSE(bad.meta);
    // A good one.
    auto good = parseStampMeta(R"({"id":"r","type":"dungeon_room","size":[5,6,5],"anchor":[2,1,2],
        "room":{"role":"combat","doors":[{"pos":[2,1,0],"dir":"N"},{"pos":[4,1,2],"dir":"E"}]}})");
    REQUIRE(good.meta);
    CHECK(good.meta->room->doors.size() == 2);

    const auto& c = content();
    DungeonDatabase db;
    std::vector<std::string> errors;
    db.parse(R"({"dungeons":[{"id":"x","pool":{"entrance":["crypt_hall"],"boss":["crypt_boss_arena"],"combat":["crypt_ossuary"]},
                 "treasure_rooms":0,"wall_block":"nope"}]})",
        "test", errors);
    REQUIRE(errors.empty());
    db.validate(c.stamps, c.blockRegistry, errors);
    bool roleError = false, blockError = false;
    for (const auto& e : errors)
    {
        roleError |= e.find("is a corridor, not a entrance") != std::string::npos;
        blockError |= e.find("unknown block 'nope'") != std::string::npos;
    }
    CHECK(roleError);
    CHECK(blockError);
}

TEST_CASE("dungeon: the Bandit Stronghold's data, rooms and overworld entrances (Stage 15 milestone 2)")
{
    const auto& c = content();
    const DungeonDef* d = c.dungeons.find("stronghold");
    REQUIRE(d);
    CHECK(d->name == "The Bandit Stronghold");
    CHECK(d->level == 12);
    CHECK(d->boss == "bandit_lord");
    CHECK(d->chestBlock == "stronghold_chest");
    size_t rooms = 0;
    for (const auto& [role, list] : d->pool) rooms += list.size();
    CHECK(rooms == 9);
    const CreatureDef* lord = c.combat.creature("bandit_lord");
    REQUIRE(lord);
    CHECK(lord->boss);
    CHECK_FALSE(lord->script.empty());
    // Its entrance stands in grassland and forest, and some world has one within 4 km of spawn.
    const CookedStamp* gate = c.stamps.find("stronghold_entrance");
    REQUIRE(gate);
    CHECK(gate->meta.placement.biomes == std::vector<std::string>{"plains", "forest", "hills"});
    size_t found = 0;
    for (u64 seed : {1234ull, 1337ull, 99ull})
    {
        const WorldGenerator gen(seed, c.worldgen, c.blockRegistry, c.stamps);
        for (const auto& p : gen.placer().placementsTouching(-4096, -4096, 4096, 4096)) found += p.stamp && p.stamp->meta.id == "stronghold_entrance";
    }
    CHECK(found > 0);
}

TEST_CASE("dungeon: the Frozen Barrow and the Dwarven Depths: data, rooms and overworld entrances (Stage 15 milestone 3)")
{
    const auto& c = content();
    struct Want
    {
        const char* id;
        const char* name;
        int level;
        const char* boss;
        std::vector<std::string> biomes;
    };
    for (const Want& w : {Want{"barrow", "The Frozen Barrow", 18, "frost_wight", {"snow", "mountains"}},
             Want{"depths", "The Dwarven Depths", 24, "forge_golem", {"mountains", "hills"}}})
    {
        CAPTURE(w.id);
        const DungeonDef* d = c.dungeons.find(w.id);
        REQUIRE(d);
        CHECK(d->name == w.name);
        CHECK(d->level == w.level);
        CHECK(d->boss == w.boss);
        CHECK(d->chestBlock == std::string(w.id) + "_chest");
        size_t rooms = 0;
        for (const auto& [role, list] : d->pool) rooms += list.size();
        CHECK(rooms == 9);
        const CreatureDef* boss = c.combat.creature(w.boss);
        REQUIRE(boss);
        CHECK(boss->boss);
        CHECK_FALSE(boss->script.empty());
        const CookedStamp* gate = c.stamps.find(std::string(w.id) + "_entrance");
        REQUIRE(gate);
        CHECK(gate->meta.placement.biomes == w.biomes);
        size_t found = 0;
        for (u64 seed : {1234ull, 1337ull, 99ull, 7ull})
        {
            const WorldGenerator gen(seed, c.worldgen, c.blockRegistry, c.stamps);
            for (const auto& p : gen.placer().placementsTouching(-4096, -4096, 4096, 4096)) found += p.stamp && p.stamp->meta.id == gate->meta.id;
        }
        CHECK(found > 0);
    }
}

TEST_CASE("dungeon: Heroic rewards, runes and the lockout save (Stage 15 milestone 4)")
{
    const auto& c = content();
    for (const auto& d : c.dungeons.dungeons())
    {
        CAPTURE(d.id);
        REQUIRE(d.heroicRewards.size() >= 2);
        // Stage 15 milestone 9: the Frozen Barrow's third table is its Frost Charger.
        CHECK(d.heroicRewards.size() == (d.id == "barrow" ? 3u : 2u));
        // The second table is the boss's Heroic rune, whose affix the gear roller never picks.
        const LootTable* rune = c.items.lootTable(d.heroicRewards[1]);
        REQUIRE(rune);
        REQUIRE(rune->entries.size() == 1);
        const StackItemDef* item = c.items.item(rune->entries[0].item);
        REQUIRE(item);
        const AffixDef* affix = c.items.affix(item->affix);
        REQUIRE(affix);
        CHECK(affix->heroic);
    }
    // A Heroic reward that names no table is refused.
    std::vector<std::string> errors;
    std::string text = R"({ "dungeons": [ { "id": "x", "name": "X", "level": 6, "rooms": { "min": 7, "max": 9 }, "boss": "bone_warden",
        "pool": {}, "heroic_rewards": ["no_such_table"] } ] })";
    DungeonDatabase bad;
    bad.parse(text, "x.json", errors);
    REQUIRE(bad.find("x"));
    CHECK(bad.find("x")->heroicRewards == std::vector<std::string>{"no_such_table"});

    // The save: heroic_lockouts (schema v18).
    persist::Database pdb;
    REQUIRE(pdb.open(":memory:"));
    REQUIRE(persist::store::migrate(pdb));
    CHECK(persist::kGameSchemaVersion >= 18);
    REQUIRE(persist::store::upsertAccount(pdb, {"hero", "Hero", "", "", 0, 0}));
    persist::CharacterRecord rec;
    rec.heroicLockouts = {{"barrow", 20807}, {"crypt", 20806}};
    const persist::store::SaveRow row{"hero", rec, false};
    REQUIRE(persist::store::saveCharacters(pdb, std::span(&row, 1)));
    auto back = persist::store::loadCharacter(pdb, "hero");
    REQUIRE(back);
    CHECK(back->heroicLockouts == rec.heroicLockouts);
    rec.heroicLockouts = {{"depths", 20808}}; // a later save replaces them
    const persist::store::SaveRow row2{"hero", rec, false};
    REQUIRE(persist::store::saveCharacters(pdb, std::span(&row2, 1)));
    back = persist::store::loadCharacter(pdb, "hero");
    REQUIRE(back);
    CHECK(back->heroicLockouts == rec.heroicLockouts);
}
