#include "bq/worldgen/Dungeon.h"

#include "bq/core/Hash.h"
#include "bq/vfs/Vfs.h"
#include "bq/world/VoxelShapes.h"
#include "bq/world/WorldCoords.h"

#include <glm/common.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>

namespace bq
{

using nlohmann::json;

// ---- definitions ----------------------------------------------------------------------------

void DungeonDatabase::parse(std::string_view text, const std::string& sourceName, std::vector<std::string>& errors)
{
    auto err = [&](const std::string& e)
    { errors.push_back(sourceName + ": " + e); };
    try
    {
        const json j = json::parse(text);
        for (const auto& d : j.value("dungeons", json::array()))
        {
            DungeonDef def;
            def.id = d.at("id").get<std::string>();
            def.name = d.value("name", def.id);
            def.level = d.value("level", 1);
            def.maxPlayers = d.value("max_players", 5);
            if (d.contains("rooms"))
            {
                def.roomsMin = d["rooms"].value("min", def.roomsMin);
                def.roomsMax = d["rooms"].value("max", def.roomsMax);
            }
            def.treasureRooms = d.value("treasure_rooms", 1);
            const json pool = d.value("pool", json::object());
            for (const auto& [role, list] : pool.items())
                for (const auto& id : list) def.pool[role].push_back(id.get<std::string>());
            def.wallBlock = d.value("wall_block", def.wallBlock);
            def.chestBlock = d.value("chest_block", def.chestBlock);
            def.barrierBlock = d.value("barrier_block", def.barrierBlock);
            for (const auto& r : d.value("rewards", json::array())) def.rewards.push_back(r.get<std::string>());
            for (const auto& r : d.value("heroic_rewards", json::array())) def.heroicRewards.push_back(r.get<std::string>());
            def.boss = d.value("boss", std::string());
            def.script = d.value("script", std::string());
            def.onGenerateScript = d.value("on_generate_script", std::string());
            if (def.roomsMin < 3 || def.roomsMax < def.roomsMin || def.roomsMax > 24 || def.treasureRooms < 0 || def.treasureRooms > def.roomsMin - 3 ||
                def.maxPlayers < 1 || def.maxPlayers > 16)
            {
                err("dungeon " + def.id + ": rooms 3..24 (min <= max), treasure_rooms <= rooms.min - 3, max_players 1..16");
                continue;
            }
            m_dungeons.push_back(std::move(def));
        }
    }
    catch (const json::exception& e)
    {
        err(e.what());
    }
}

void DungeonDatabase::validate(const StampLibrary& stamps, const BlockRegistry& blocks, std::vector<std::string>& errors) const
{
    for (const auto& d : m_dungeons)
    {
        for (const char* role : {"entrance", "boss"})
            if (!d.pool.contains(role) || d.pool.at(role).empty()) errors.push_back("dungeon " + d.id + ": needs at least one " + role + " room");
        if (!d.pool.contains("corridor") && !d.pool.contains("combat")) errors.push_back("dungeon " + d.id + ": needs corridor or combat rooms");
        if (d.treasureRooms > 0 && (!d.pool.contains("treasure") || d.pool.at("treasure").empty()))
            errors.push_back("dungeon " + d.id + ": treasure_rooms > 0 needs treasure rooms");
        for (const auto& [role, list] : d.pool)
            for (const auto& id : list)
            {
                const CookedStamp* s = stamps.find(id);
                if (!s) errors.push_back("dungeon " + d.id + ": unknown room stamp '" + id + "'");
                else if (!s->meta.room) errors.push_back("dungeon " + d.id + ": stamp '" + id + "' isn't a dungeon_room");
                else if (s->meta.room->role != role) errors.push_back("dungeon " + d.id + ": room '" + id + "' is a " + s->meta.room->role + ", not a " + role);
                else if (role == "entrance" && std::none_of(s->meta.zones.begin(), s->meta.zones.end(), [](const StampZone& z)
                { return z.type == StampZoneType::DungeonExit; }))
                    errors.push_back("dungeon " + d.id + ": entrance room '" + id + "' needs a dungeon_exit zone");
            }
        for (const auto* b : {&d.wallBlock, &d.chestBlock, &d.barrierBlock})
            if (!blocks.find(*b)) errors.push_back("dungeon " + d.id + ": unknown block '" + *b + "'");
    }
}

bool DungeonDatabase::load(const vfs::Vfs& vfs, const StampLibrary& stamps, const BlockRegistry& blocks, std::string* error)
{
    std::vector<std::string> errors;
    auto files = vfs.list("assets:/data/dungeons");
    std::sort(files.begin(), files.end());
    for (const auto& path : files)
        if (path.ends_with(".json")) parse(vfs.readText(path).value_or(""), path, errors);
    if (errors.empty()) validate(stamps, blocks, errors);
    if (!errors.empty())
    {
        if (error) *error = errors.front();
        return false;
    }
    return true;
}

const DungeonDef* DungeonDatabase::find(std::string_view id) const
{
    for (const auto& d : m_dungeons)
        if (d.id == id) return &d;
    return nullptr;
}

// ---- layout ---------------------------------------------------------------------------------

namespace
{

glm::ivec3 dirVec(Orientation o)
{
    switch (o)
    {
        case Orientation::North: return {0, 0, -1};
        case Orientation::East: return {1, 0, 0};
        case Orientation::South: return {0, 0, 1};
        case Orientation::West: return {-1, 0, 0};
    }
    return {0, 0, 0};
}

struct Rng
{
    u64 s;
    u64 next()
    {
        u64 z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    int range(int lo, int hi) { return hi <= lo ? lo : lo + static_cast<int>(next() % static_cast<u64>(hi - lo + 1)); }
    template <class T>
    void shuffle(std::vector<T>& v)
    {
        for (size_t i = v.size(); i > 1; --i) std::swap(v[i - 1], v[static_cast<size_t>(next() % i)]);
    }
};

bool overlaps(const DungeonRoom& a, const glm::ivec3& mn, const glm::ivec3& mx)
{
    return a.min.x < mx.x && mn.x < a.max.x && a.min.y < mx.y && mn.y < a.max.y && a.min.z < mx.z && mn.z < a.max.z;
}

bool matchesAnyTag(const std::vector<std::string>& tags, const std::vector<std::string>& required)
{
    if (required.empty()) return true;
    for (const auto& req : required)
        if (std::find(tags.begin(), tags.end(), req) != tags.end()) return true;
    return false;
}

// Place `stamp` so that its door `doorIndex` sits on world cell `target` facing `facing`.
std::optional<DungeonRoom> placeRoom(const CookedStamp& stamp, size_t doorIndex, const glm::ivec3& target, Orientation facing)
{
    const RoomDoor& d = stamp.meta.room->doors[doorIndex];
    const int rotation = (static_cast<int>(facing) - static_cast<int>(d.dir) + 4) % 4;
    DungeonRoom r;
    r.stamp = &stamp;
    r.role = stamp.meta.room->role;
    PlacedStamp& p = r.placed;
    p.stamp = &stamp;
    p.rotation = rotation;
    p.sizeX = rotation % 2 ? stamp.meta.size.z : stamp.meta.size.x;
    p.sizeZ = rotation % 2 ? stamp.meta.size.x : stamp.meta.size.z;
    p.minX = 0;
    p.minZ = 0;
    p.groundY = stamp.meta.anchor.y; // baseY 0 for now
    const glm::ivec3 at = p.toWorld(d.pos);
    p.minX = target.x - at.x;
    p.minZ = target.z - at.z;
    p.groundY = target.y - d.pos.y + stamp.meta.anchor.y;
    r.min = {p.minX, p.baseY(), p.minZ};
    r.max = {p.minX + p.sizeX, p.baseY() + stamp.meta.size.y, p.minZ + p.sizeZ};
    for (const auto& rd : stamp.meta.room->doors) r.doors.push_back({p.toWorld(rd.pos), rotateCW(rd.dir, rotation), false, rd.themeTags});
    r.entryDoor = static_cast<int>(doorIndex);
    if (r.min.y < kDungeonRockMin + 2 || r.max.y > kDungeonRockMax - 2) return std::nullopt;
    return r;
}

std::optional<DungeonLayout> tryAssemble(const DungeonDef& def, const StampLibrary& stamps, u64 seed, int attempt,
    const std::vector<std::string>& themeTags)
{
    Rng rng{fnv1a64(def.id) ^ (seed * 0x9E3779B97F4A7C15ull) ^ (static_cast<u64>(attempt) << 48)};
    auto poolOf = [&](const std::string& role)
    {
        std::vector<const CookedStamp*> out;
        if (auto it = def.pool.find(role); it != def.pool.end())
            for (const auto& id : it->second)
                if (const CookedStamp* s = stamps.find(id); s && s->meta.room) out.push_back(s);
        return out;
    };
    DungeonLayout L;
    L.seed = seed;
    L.themeTags = themeTags;

    // Entrance at the origin, unrotated.
    {
        std::vector<const CookedStamp*> entrances;
        for (const CookedStamp* s : poolOf("entrance"))
            if (matchesAnyTag(s->meta.tags, themeTags)) entrances.push_back(s);
        if (entrances.empty()) return std::nullopt;
        const CookedStamp& s = *entrances[static_cast<size_t>(rng.next() % entrances.size())];
        DungeonRoom r;
        r.stamp = &s;
        r.role = "entrance";
        r.placed.stamp = &s;
        r.placed.sizeX = s.meta.size.x;
        r.placed.sizeZ = s.meta.size.z;
        r.placed.minX = -s.meta.size.x / 2;
        r.placed.minZ = -s.meta.size.z / 2;
        r.placed.groundY = s.meta.anchor.y;
        r.min = {r.placed.minX, r.placed.baseY(), r.placed.minZ};
        r.max = {r.placed.minX + r.placed.sizeX, r.placed.baseY() + s.meta.size.y, r.placed.minZ + r.placed.sizeZ};
        r.activeThemes = themeTags;
        for (const auto& rd : s.meta.room->doors) r.doors.push_back({r.placed.toWorld(rd.pos), rd.dir, false, rd.themeTags});
        L.rooms.push_back(std::move(r));
    }

    // Attach a room of `role` to one of `from`'s free doors. Returns its index or -1.
    auto attach = [&](int from, const std::string& role) -> int
    {
        auto candidates = poolOf(role);
        if (candidates.empty() && role == "corridor") candidates = poolOf("combat");
        if (candidates.empty() && role == "combat") candidates = poolOf("corridor");
        if (candidates.empty()) return -1;
        std::vector<int> freeDoors;
        for (size_t i = 0; i < L.rooms[static_cast<size_t>(from)].doors.size(); ++i)
            if (!L.rooms[static_cast<size_t>(from)].doors[i].used) freeDoors.push_back(static_cast<int>(i));
        rng.shuffle(freeDoors);
        rng.shuffle(candidates);
        for (int di : freeDoors)
        {
            const DungeonRoom::Door door = L.rooms[static_cast<size_t>(from)].doors[static_cast<size_t>(di)];
            const std::vector<std::string> required = !door.themeTags.empty() ? door.themeTags : L.rooms[static_cast<size_t>(from)].activeThemes;
            const std::vector<std::string>& fromTags = L.rooms[static_cast<size_t>(from)].stamp->meta.tags;
            const glm::ivec3 target = door.cell + dirVec(door.dir);
            const Orientation facing = rotateCW(door.dir, 2);
            for (const CookedStamp* s : candidates)
            {
                if (!matchesAnyTag(s->meta.tags, required)) continue;
                std::vector<size_t> doorOrder(s->meta.room->doors.size());
                for (size_t i = 0; i < doorOrder.size(); ++i) doorOrder[i] = i;
                rng.shuffle(doorOrder);
                for (size_t sd : doorOrder)
                {
                    const RoomDoor& targetDoor = s->meta.room->doors[sd];
                    if (!matchesAnyTag(fromTags, targetDoor.themeTags)) continue;
                    auto r = placeRoom(*s, sd, target, facing);
                    if (!r) continue;
                    bool clear = true;
                    for (const auto& other : L.rooms) clear = clear && !overlaps(other, r->min, r->max);
                    if (!clear) continue;
                    r->doors[sd].used = true;
                    r->parent = from;
                    r->depth = L.rooms[static_cast<size_t>(from)].depth + 1;
                    r->activeThemes = required;
                    L.rooms[static_cast<size_t>(from)].doors[static_cast<size_t>(di)].used = true;
                    L.rooms.push_back(std::move(*r));
                    return static_cast<int>(L.rooms.size()) - 1;
                }
            }
        }
        return -1;
    };

    // Main chain: corridor / combat alternating, ending in the boss room.
    const int total = rng.range(def.roomsMin, def.roomsMax);
    const int chain = total - def.treasureRooms; // entrance .. boss
    int last = 0;
    for (int i = 1; i < chain; ++i)
    {
        const std::string role = i == chain - 1 ? "boss" : (i % 2 == 1 ? "corridor" : "combat");
        const int next = attach(last, role);
        if (next < 0) return std::nullopt;
        last = next;
    }
    L.bossRoom = last;
    // Treasure rooms branch off the chain (not the boss room; the entrance only as a last resort).
    for (int t = 0; t < def.treasureRooms; ++t)
    {
        std::vector<int> hosts;
        for (int i = 1; i < static_cast<int>(L.rooms.size()); ++i)
            if (i != L.bossRoom && L.rooms[static_cast<size_t>(i)].role != "treasure") hosts.push_back(i);
        rng.shuffle(hosts);
        hosts.push_back(0);
        bool placed = false;
        for (int h : hosts)
            if (attach(h, "treasure") >= 0)
            {
                placed = true;
                break;
            }
        if (!placed) return std::nullopt;
    }

    // Tags, markers, bounds, spawn.
    std::map<std::string, int> counts;
    L.min = L.rooms[0].min;
    L.max = L.rooms[0].max;
    for (size_t i = 0; i < L.rooms.size(); ++i)
    {
        DungeonRoom& r = L.rooms[i];
        r.tag = r.role + "_" + std::to_string(++counts[r.role]);
        L.min = glm::min(L.min, r.min);
        L.max = glm::max(L.max, r.max);
        for (const auto& m : r.placed.markers()) L.markers.push_back({m, static_cast<int>(i)});
        for (const auto& z : r.placed.zones()) L.zones.push_back({z, static_cast<int>(i)});
    }
    const DungeonRoom& e = L.rooms[0];
    L.spawn = {static_cast<float>(e.min.x + e.max.x) * 0.5f, static_cast<float>(e.placed.groundY), static_cast<float>(e.min.z + e.max.z) * 0.5f};
    for (const auto& m : L.markers)
        if (m.room == 0 && m.marker.type == StampMarkerType::Custom && m.marker.tag == "spawn")
            L.spawn = glm::vec3(m.marker.pos) + glm::vec3(0.5f, 0.0f, 0.5f);
    return L;
}

} // namespace

int DungeonLayout::roomAt(const glm::vec3& feet) const
{
    for (size_t i = 0; i < rooms.size(); ++i)
        if (rooms[i].contains(feet.x, feet.y, feet.z)) return static_cast<int>(i);
    return -1;
}

std::optional<DungeonLayout> assembleDungeon(const DungeonDef& def, const StampLibrary& stamps, u64 seed, std::string* error,
    const std::vector<std::string>& themeTags)
{
    for (int attempt = 0; attempt < 16; ++attempt)
        if (auto L = tryAssemble(def, stamps, seed, attempt, themeTags))
        {
            L->attempts = attempt + 1;
            return L;
        }
    if (error) *error = "dungeon " + def.id + ": couldn't assemble a layout from its rooms (seed " + std::to_string(seed) + ")";
    return std::nullopt;
}

// ---- voxels ---------------------------------------------------------------------------------

DungeonGenerator::DungeonGenerator(const DungeonDef& def, DungeonLayout layout, const BlockRegistry& blocks)
    : m_def(def), m_layout(std::move(layout)), m_blocks(blocks)
{
    auto block = [&](const std::string& name, MaterialId fallback)
    { return Voxel::make(blocks.find(name).value_or(fallback)); };
    m_wall = block(def.wallBlock, 1);
    m_chest = block(def.chestBlock, 1);
    m_barrier = block(def.barrierBlock, 1);
    m_lever = block("lever", 0);
}

std::vector<glm::ivec3> DungeonGenerator::doorCells(const DungeonRoom::Door& d)
{
    std::vector<glm::ivec3> out;
    const bool alongX = d.dir == Orientation::North || d.dir == Orientation::South;
    for (int y = 0; y < 3; ++y)
        for (int s = -1; s <= 1; ++s) out.push_back(d.cell + (alongX ? glm::ivec3(s, y, 0) : glm::ivec3(0, y, s)));
    return out;
}

std::vector<Chunk> DungeonGenerator::generateColumn(ColumnCoord col) const
{
    std::vector<Chunk> chunks;
    chunks.reserve(kChunkRows);
    const i32 x0 = col.x * kChunkSize, z0 = col.z * kChunkSize;
    for (i32 cy = kMinChunkY; cy <= kMaxChunkY; ++cy)
    {
        const i32 y0 = cy * kChunkSize;
        const bool allRock = y0 >= kDungeonRockMin && y0 + kChunkSize <= kDungeonRockMax;
        const bool noRock = y0 >= kDungeonRockMax || y0 + kChunkSize <= kDungeonRockMin;
        Chunk c({col.x, cy, col.z}, allRock ? m_wall : Voxel::air());
        if (!allRock && !noRock)
            for (i32 ly = 0; ly < kChunkSize; ++ly)
            {
                const i32 y = y0 + ly;
                if (y < kDungeonRockMin || y >= kDungeonRockMax) continue;
                for (i32 lz = 0; lz < kChunkSize; ++lz)
                    for (i32 lx = 0; lx < kChunkSize; ++lx) c.set(lx, ly, lz, m_wall);
            }
        chunks.push_back(std::move(c));
    }
    auto set = [&](const glm::ivec3& w, Voxel v)
    {
        if (w.x < x0 || w.x >= x0 + kChunkSize || w.z < z0 || w.z >= z0 + kChunkSize || w.y < kWorldMinY || w.y >= kWorldMaxY) return;
        const i32 ry = w.y - kWorldMinY;
        chunks[static_cast<size_t>(ry / kChunkSize)].set(w.x - x0, ry % kChunkSize, w.z - z0, v);
    };
    for (const auto& r : m_layout.rooms)
    {
        if (r.max.x <= x0 || r.min.x >= x0 + kChunkSize || r.max.z <= z0 || r.min.z >= z0 + kChunkSize) continue;
        const i32 ax = std::max(r.min.x, x0), bx = std::min(r.max.x, x0 + kChunkSize);
        const i32 az = std::max(r.min.z, z0), bz = std::min(r.max.z, z0 + kChunkSize);
        for (i32 y = r.min.y; y < r.max.y; ++y)
            for (i32 z = az; z < bz; ++z)
                for (i32 x = ax; x < bx; ++x)
                {
                    const Voxel v = r.placed.voxelAt(x, y, z);
                    if (v != kStampKeepVoxel) set({x, y, z}, v);
                }
        // Doorways nothing was attached to are walled up.
        for (const auto& d : r.doors)
            if (!d.used)
                for (const auto& cell : doorCells(d)) set(cell, m_wall);
    }
    for (const auto& m : m_layout.markers)
    {
        const auto& w = m.marker;
        if (w.type == StampMarkerType::LootChest) set(w.pos, m_chest);
        else if (w.type == StampMarkerType::Interactive && w.tag.rfind("lever", 0) == 0) set(w.pos, m_lever);
    }
    return chunks;
}

float DungeonGenerator::surfaceHeight(i32 x, i32 z) const
{
    const float fx = static_cast<float>(x) + 0.5f, fz = static_cast<float>(z) + 0.5f;
    for (const auto& r : m_layout.rooms)
        if (fx >= static_cast<float>(r.min.x) && fx < static_cast<float>(r.max.x) && fz >= static_cast<float>(r.min.z) && fz < static_cast<float>(r.max.z))
            return static_cast<float>(r.placed.groundY - 1); // top of the floor layer (callers add 1)
    return static_cast<float>(m_layout.rooms.empty() ? 0 : m_layout.rooms[0].placed.groundY - 1);
}

std::vector<WorldCollider> DungeonGenerator::columnColliders(ColumnCoord col) const
{
    constexpr i32 kPad = 8;
    const i32 x0 = col.x * kChunkSize - kPad, z0 = col.z * kChunkSize - kPad;
    const i32 x1 = col.x * kChunkSize + kChunkSize + kPad, z1 = col.z * kChunkSize + kChunkSize + kPad;
    std::vector<PlacedStamp> touching;
    for (const auto& r : m_layout.rooms)
    {
        if (r.max.x <= x0 || r.min.x >= x1 || r.max.z <= z0 || r.min.z >= z1) continue;
        touching.push_back(r.placed);
    }
    return buildColumnColliders(col, touching);
}

} // namespace bq
