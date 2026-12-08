#include "bq/schema/Stamp.h"

#include "bq/core/BinaryIO.h"

#include <nlohmann/json.hpp>

namespace bq
{
namespace
{

bool readIVec3(const nlohmann::json& j, const char* key, glm::ivec3& out)
{
    if (!j.contains(key) || !j[key].is_array() || j[key].size() != 3) return false;
    for (int i = 0; i < 3; ++i)
    {
        if (!j[key][static_cast<size_t>(i)].is_number_integer()) return false;
        out[i] = j[key][static_cast<size_t>(i)].get<int>();
    }
    return true;
}

} // namespace

std::optional<StampMarkerType> stampMarkerTypeFromString(std::string_view s)
{
    if (s == "mob_spawn") return StampMarkerType::MobSpawn;
    if (s == "loot_chest") return StampMarkerType::LootChest;
    if (s == "npc_anchor") return StampMarkerType::NpcAnchor;
    if (s == "crafting_station") return StampMarkerType::CraftingStation;
    if (s == "dungeon_portal") return StampMarkerType::DungeonPortal;
    if (s == "custom") return StampMarkerType::Custom;
    if (s == "interactive") return StampMarkerType::Interactive;
    return std::nullopt;
}

StampParseResult parseStampMeta(std::string_view jsonText)
{
    StampParseResult res;
    auto j = nlohmann::json::parse(jsonText, nullptr, false);
    if (j.is_discarded() || !j.is_object())
    {
        res.error = "invalid JSON";
        return res;
    }

    StampMeta m;
    if (!j.contains("id") || !j["id"].is_string())
    {
        res.error = "missing string 'id'";
        return res;
    }
    m.id = j["id"].get<std::string>();
    m.type = j.value("type", std::string("custom"));
    if (!readIVec3(j, "size", m.size))
    {
        res.error = m.id + ": 'size' must be [x,y,z]";
        return res;
    }
    if (!readIVec3(j, "anchor", m.anchor))
    {
        res.error = m.id + ": 'anchor' must be [x,y,z]";
        return res;
    }
    if (m.size.x <= 0 || m.size.y <= 0 || m.size.z <= 0)
    {
        res.error = m.id + ": size must be positive";
        return res;
    }

    if (j.contains("blend") && j["blend"].is_object())
    {
        const auto& b = j["blend"];
        m.blend.foundationDepth = b.value("foundation_depth", m.blend.foundationDepth);
        m.blend.levelingRadius = b.value("leveling_radius", m.blend.levelingRadius);
        m.blend.useRamps = b.value("use_ramps", m.blend.useRamps);
        m.blend.foundationBlock = b.value("foundation_block", m.blend.foundationBlock);
        if (m.blend.foundationDepth < 0 || m.blend.levelingRadius < 0 || m.blend.levelingRadius > 16)
        {
            res.error = m.id + ": blend needs foundation_depth >= 0 and leveling_radius 0..16";
            return res;
        }
    }
    if (j.contains("placement") && j["placement"].is_object())
    {
        const auto& pj = j["placement"];
        if (pj.contains("biomes") && pj["biomes"].is_array())
            for (const auto& b : pj["biomes"])
                if (b.is_string()) m.placement.biomes.push_back(b.get<std::string>());
        m.placement.weight = pj.value("weight", m.placement.weight);
        m.placement.maxSlope = pj.value("max_slope", m.placement.maxSlope);
        if (m.placement.weight < 0.0f || m.placement.maxSlope < 0)
        {
            res.error = m.id + ": placement weight and max_slope must be >= 0";
            return res;
        }
    }
    for (int a = 0; a < 3; ++a)
        if (m.anchor[a] < 0 || m.anchor[a] >= m.size[a])
        {
            res.error = m.id + ": anchor must lie inside size";
            return res;
        }
    if (j.contains("markers"))
    {
        if (!j["markers"].is_array())
        {
            res.error = m.id + ": 'markers' must be an array";
            return res;
        }
        for (const auto& mj : j["markers"])
        {
            StampMarker mk;
            auto type = stampMarkerTypeFromString(mj.value("type", std::string()));
            if (!type)
            {
                res.error = m.id + ": unknown marker type";
                return res;
            }
            mk.type = *type;
            if (!readIVec3(mj, "pos", mk.pos))
            {
                res.error = m.id + ": marker 'pos' must be [x,y,z]";
                return res;
            }
            mk.tag = mj.value("tag", std::string());
            m.markers.push_back(std::move(mk));
        }
    }
    if (m.type == "dungeon_room")
    {
        if (!j.contains("room") || !j["room"].is_object())
        {
            res.error = m.id + ": a dungeon_room needs a 'room' object";
            return res;
        }
        const auto& rj = j["room"];
        RoomInfo room;
        room.role = rj.value("role", std::string());
        if (room.role != "entrance" && room.role != "corridor" && room.role != "combat" && room.role != "treasure" && room.role != "boss")
        {
            res.error = m.id + ": room role must be entrance, corridor, combat, treasure or boss";
            return res;
        }
        for (const auto& dj : rj.value("doors", nlohmann::json::array()))
        {
            RoomDoor d;
            if (!readIVec3(dj, "pos", d.pos))
            {
                res.error = m.id + ": door 'pos' must be [x,y,z]";
                return res;
            }
            const std::string dir = dj.value("dir", std::string());
            if (dir == "N") d.dir = Orientation::North;
            else if (dir == "E") d.dir = Orientation::East;
            else if (dir == "S") d.dir = Orientation::South;
            else if (dir == "W") d.dir = Orientation::West;
            else
            {
                res.error = m.id + ": door 'dir' must be N, E, S or W";
                return res;
            }
            // The opening must sit on the matching outer edge, with room for its 3 x 3 cells.
            const bool onEdge = (d.dir == Orientation::North && d.pos.z == 0) || (d.dir == Orientation::South && d.pos.z == m.size.z - 1) ||
                (d.dir == Orientation::West && d.pos.x == 0) || (d.dir == Orientation::East && d.pos.x == m.size.x - 1);
            const bool alongX = d.dir == Orientation::North || d.dir == Orientation::South;
            const i32 along = alongX ? d.pos.x : d.pos.z, extent = alongX ? m.size.x : m.size.z;
            if (!onEdge || along < 1 || along > extent - 2 || d.pos.y < 0 || d.pos.y + 3 > m.size.y)
            {
                res.error = m.id + ": door at [" + std::to_string(d.pos.x) + "," + std::to_string(d.pos.y) + "," + std::to_string(d.pos.z) +
                    "] must be on the " + dir + " edge with its 3 x 3 opening inside the room";
                return res;
            }
            room.doors.push_back(d);
        }
        if (room.doors.empty())
        {
            res.error = m.id + ": a dungeon room needs at least one door";
            return res;
        }
        m.room = std::move(room);
    }
    if (m.type == "town_part")
    {
        TownPartInfo t;
        if (j.contains("town") && !j["town"].is_object())
        {
            res.error = m.id + ": 'town' must be an object";
            return res;
        }
        const auto tj = j.value("town", nlohmann::json::object());
        t.district = tj.value("district", std::string());
        if (t.district.empty())
        {
            res.error = m.id + ": a town_part needs town.district (temple, market, crafting, farm, guild, guard, wall, house, ...)";
            return res;
        }
        for (const char* key : {"tags", "biomes"})
            if (tj.contains(key))
            {
                if (!tj[key].is_array())
                {
                    res.error = m.id + ": town." + key + " must be an array of strings";
                    return res;
                }
                for (const auto& s : tj[key])
                    if (s.is_string()) (std::string_view(key) == "tags" ? t.tags : t.biomes).push_back(s.get<std::string>());
            }
        t.underground = tj.value("underground", false);
        m.town = std::move(t);
    }
    res.meta = std::move(m);
    return res;
}

std::vector<u8> StampBody::serialize() const
{
    std::vector<u8> out;
    BinaryWriter w(out);
    w.magic("BQST");
    w.u16v(kStampFormatVersion);
    w.u16v(0);
    w.i32v(size.x);
    w.i32v(size.y);
    w.i32v(size.z);
    for (Voxel v : voxels) w.u32v(v.bits);
    return out;
}

std::optional<StampBody> StampBody::deserialize(std::span<const u8> data)
{
    BinaryReader r(data);
    if (!r.expectMagic("BQST")) return std::nullopt;
    if (r.u16v() != kStampFormatVersion) return std::nullopt;
    r.u16v();
    StampBody b;
    b.size = {r.i32v(), r.i32v(), r.i32v()};
    if (!r.ok() || b.size.x <= 0 || b.size.y <= 0 || b.size.z <= 0) return std::nullopt;
    const u64 count = static_cast<u64>(b.size.x) * static_cast<u64>(b.size.y) * static_cast<u64>(b.size.z);
    if (count * 4 != r.remaining()) return std::nullopt;
    b.voxels.resize(static_cast<size_t>(count));
    for (auto& v : b.voxels) v.bits = r.u32v();
    if (!r.ok()) return std::nullopt;
    return b;
}

} // namespace bq
