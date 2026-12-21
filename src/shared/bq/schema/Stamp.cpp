#include "bq/schema/Stamp.h"

#include "bq/core/BinaryIO.h"
#include "bq/schema/Definitions.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/trigonometric.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>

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

bool readVec3(const nlohmann::json& j, const char* key, glm::vec3& out)
{
    if (!j.contains(key) || !j[key].is_array() || j[key].size() != 3) return false;
    for (int i = 0; i < 3; ++i)
    {
        if (!j[key][static_cast<size_t>(i)].is_number()) return false;
        out[i] = j[key][static_cast<size_t>(i)].get<float>();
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
    if (s == "custom") return StampMarkerType::Custom;
    if (s == "interactive") return StampMarkerType::Interactive;
    return std::nullopt;
}

std::string_view stampZoneTypeName(StampZoneType t)
{
    switch (t)
    {
        case StampZoneType::DungeonEntry: return "dungeon_entry";
        case StampZoneType::DungeonExit: return "dungeon_exit";
        case StampZoneType::Trigger: return "trigger";
        case StampZoneType::NoAggro: return "no_aggro";
        case StampZoneType::Custom: return "custom";
    }
    return "custom";
}

std::optional<StampZoneType> stampZoneTypeFromString(std::string_view s)
{
    if (s == "dungeon_entry") return StampZoneType::DungeonEntry;
    if (s == "dungeon_exit") return StampZoneType::DungeonExit;
    if (s == "trigger") return StampZoneType::Trigger;
    if (s == "no_aggro") return StampZoneType::NoAggro;
    if (s == "custom") return StampZoneType::Custom;
    return std::nullopt;
}

std::string_view collisionShapeTypeName(CollisionShapeType t)
{
    switch (t)
    {
        case CollisionShapeType::Box: return "box";
        case CollisionShapeType::Sphere: return "sphere";
        case CollisionShapeType::Cylinder: return "cylinder";
        case CollisionShapeType::Capsule: return "capsule";
    }
    return "box";
}

std::optional<CollisionShapeType> collisionShapeTypeFromString(std::string_view s)
{
    if (s == "box") return CollisionShapeType::Box;
    if (s == "sphere") return CollisionShapeType::Sphere;
    if (s == "cylinder") return CollisionShapeType::Cylinder;
    if (s == "capsule") return CollisionShapeType::Capsule;
    return std::nullopt;
}

glm::mat4 colliderLocalMatrix(const DecorationCollider& c)
{
    glm::mat4 m = glm::translate(glm::mat4(1.0f), c.offset);
    if (std::abs(c.yaw) > 1e-5f) m = glm::rotate(m, -glm::radians(c.yaw), glm::vec3(0.0f, 1.0f, 0.0f));
    if (std::abs(c.pitch) > 1e-5f) m = glm::rotate(m, glm::radians(c.pitch), glm::vec3(1.0f, 0.0f, 0.0f));
    if (std::abs(c.roll) > 1e-5f) m = glm::rotate(m, glm::radians(c.roll), glm::vec3(0.0f, 0.0f, 1.0f));
    return m;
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
    if (j.contains("tags"))
    {
        if (!j["tags"].is_array())
        {
            res.error = m.id + ": 'tags' must be an array of strings";
            return res;
        }
        for (const auto& t : j["tags"])
        {
            if (!t.is_string())
            {
                res.error = m.id + ": 'tags' entries must be strings";
                return res;
            }
            m.tags.push_back(t.get<std::string>());
        }
    }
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
        if (pj.contains("unique"))
        {
            if (!pj["unique"].is_boolean())
            {
                res.error = m.id + ": placement 'unique' must be a boolean";
                return res;
            }
            m.placement.unique = pj["unique"].get<bool>();
        }
        if (pj.contains("min_distance"))
        {
            if (!pj["min_distance"].is_number())
            {
                res.error = m.id + ": placement 'min_distance' must be a number";
                return res;
            }
            m.placement.minDistance = pj["min_distance"].get<float>();
            if (m.placement.minDistance < 0.0f)
            {
                res.error = m.id + ": placement 'min_distance' must be >= 0";
                return res;
            }
        }
        if (pj.contains("min_distance_from_tags"))
        {
            if (!pj["min_distance_from_tags"].is_object())
            {
                res.error = m.id + ": placement 'min_distance_from_tags' must be an object mapping tag -> distance";
                return res;
            }
            for (const auto& [tag, val] : pj["min_distance_from_tags"].items())
            {
                if (!val.is_number())
                {
                    res.error = m.id + ": placement min_distance_from_tags['" + tag + "'] must be a number";
                    return res;
                }
                const float d = val.get<float>();
                if (d < 0.0f)
                {
                    res.error = m.id + ": placement min_distance_from_tags['" + tag + "'] must be >= 0";
                    return res;
                }
                m.placement.minDistanceFromTags[tag] = d;
            }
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
    if (j.contains("zones"))
    {
        if (!j["zones"].is_array())
        {
            res.error = m.id + ": 'zones' must be an array";
            return res;
        }
        for (const auto& zj : j["zones"])
        {
            if (!zj.is_object())
            {
                res.error = m.id + ": each zone must be an object";
                return res;
            }
            StampZone zn;
            auto type = stampZoneTypeFromString(zj.value("type", std::string()));
            if (!type)
            {
                res.error = m.id + ": unknown zone type";
                return res;
            }
            zn.type = *type;
            if (!readIVec3(zj, "min", zn.min) || !readIVec3(zj, "max", zn.max))
            {
                res.error = m.id + ": zone 'min' and 'max' must be [x,y,z]";
                return res;
            }
            if (zn.min.x > zn.max.x || zn.min.y > zn.max.y || zn.min.z > zn.max.z)
            {
                res.error = m.id + ": zone 'min' must be <= 'max'";
                return res;
            }
            zn.tag = zj.value("tag", std::string());
            if (zn.type == StampZoneType::DungeonEntry && zn.tag.empty())
            {
                res.error = m.id + ": dungeon_entry zone needs a dungeon id 'tag'";
                return res;
            }
            if (zn.type == StampZoneType::DungeonEntry && zj.contains("theme_tags"))
            {
                if (!zj["theme_tags"].is_array())
                {
                    res.error = m.id + ": dungeon_entry zone 'theme_tags' must be an array of strings";
                    return res;
                }
                for (const auto& t : zj["theme_tags"])
                {
                    if (!t.is_string())
                    {
                        res.error = m.id + ": dungeon_entry zone 'theme_tags' entries must be strings";
                        return res;
                    }
                    zn.themeTags.push_back(t.get<std::string>());
                }
            }
            if (zn.type == StampZoneType::DungeonEntry && zj.contains("single_use"))
            {
                if (!zj["single_use"].is_boolean())
                {
                    res.error = m.id + ": dungeon_entry zone 'single_use' must be a boolean";
                    return res;
                }
                zn.singleUse = zj["single_use"].get<bool>();
            }
            if (zn.type == StampZoneType::Trigger && zn.tag.empty())
            {
                res.error = m.id + ": trigger zone needs a non-empty 'tag'";
                return res;
            }
            if (zn.type == StampZoneType::NoAggro && zn.tag.empty())
            {
                res.error = m.id + ": no_aggro zone needs a non-empty 'tag'";
                return res;
            }
            if (zn.type == StampZoneType::NoAggro)
            {
                if (zj.contains("enabled"))
                {
                    if (!zj["enabled"].is_boolean())
                    {
                        res.error = m.id + ": no_aggro zone 'enabled' must be a boolean";
                        return res;
                    }
                    zn.enabled = zj["enabled"].get<bool>();
                }
                if (zj.contains("no_aggro"))
                {
                    if (!zj["no_aggro"].is_boolean())
                    {
                        res.error = m.id + ": no_aggro zone 'no_aggro' must be a boolean";
                        return res;
                    }
                    zn.noAggro = zj["no_aggro"].get<bool>();
                }
                if (zj.contains("non_attackable"))
                {
                    if (!zj["non_attackable"].is_boolean())
                    {
                        res.error = m.id + ": no_aggro zone 'non_attackable' must be a boolean";
                        return res;
                    }
                    zn.nonAttackable = zj["non_attackable"].get<bool>();
                }
                if (zj.contains("immobile"))
                {
                    if (!zj["immobile"].is_boolean())
                    {
                        res.error = m.id + ": no_aggro zone 'immobile' must be a boolean";
                        return res;
                    }
                    zn.immobile = zj["immobile"].get<bool>();
                }
            }
            m.zones.push_back(std::move(zn));
        }
    }
    if (j.contains("decorations"))
    {
        if (!j["decorations"].is_array())
        {
            res.error = m.id + ": 'decorations' must be an array";
            return res;
        }
        for (const auto& dj : j["decorations"])
        {
            if (!dj.is_object())
            {
                res.error = m.id + ": each decoration must be an object";
                return res;
            }
            StampDecoration d;
            d.name = dj.value("name", std::string());
            d.parent = dj.value("parent", -1);
            d.model = dj.value("model", std::string());
            if (d.model.empty())
            {
                res.error = m.id + ": decoration needs a non-empty 'model'";
                return res;
            }
            if (!readVec3(dj, "pos", d.pos))
            {
                res.error = m.id + ": decoration 'pos' must be [x,y,z]";
                return res;
            }
            d.yaw = dj.value("yaw", 0.0f);
            d.pitch = dj.value("pitch", 0.0f);
            d.roll = dj.value("roll", 0.0f);
            d.scale = dj.value("scale", 1.0f);
            if (d.scale <= 0.0f)
            {
                res.error = m.id + ": decoration 'scale' must be > 0";
                return res;
            }
            if (dj.contains("tint") && dj["tint"].is_string())
            {
                if (auto c = parseColor(dj["tint"].get<std::string>())) d.tint = *c;
                else
                {
                    res.error = m.id + ": decoration 'tint' must be #RRGGBB or #RRGGBBAA";
                    return res;
                }
            }
            d.vfx = dj.value("vfx", std::string());
            d.vfxSocket = dj.value("vfx_socket", std::string());
            if (dj.contains("vfx_offset") && !readVec3(dj, "vfx_offset", d.vfxOffset))
            {
                res.error = m.id + ": decoration 'vfx_offset' must be [x,y,z]";
                return res;
            }
            if (dj.contains("light") && dj["light"].is_object())
            {
                const auto& lj = dj["light"];
                StampLight l;
                if (lj.contains("color") && lj["color"].is_string())
                {
                    if (auto c = parseColor(lj["color"].get<std::string>())) l.color = *c;
                    else
                    {
                        res.error = m.id + ": decoration light 'color' must be #RRGGBB or #RRGGBBAA";
                        return res;
                    }
                }
                l.radius = lj.value("radius", l.radius);
                l.intensity = lj.value("intensity", l.intensity);
                if (lj.contains("offset") && !readVec3(lj, "offset", l.offset))
                {
                    res.error = m.id + ": decoration light 'offset' must be [x,y,z]";
                    return res;
                }
                if (l.radius <= 0.0f || l.intensity < 0.0f)
                {
                    res.error = m.id + ": decoration light needs radius > 0 and intensity >= 0";
                    return res;
                }
                d.light = l;
            }
            if (dj.contains("colliders"))
            {
                if (!dj["colliders"].is_array())
                {
                    res.error = m.id + ": decoration 'colliders' must be an array";
                    return res;
                }
                for (const auto& cj : dj["colliders"])
                {
                    if (!cj.is_object())
                    {
                        res.error = m.id + ": each decoration collider must be an object";
                        return res;
                    }
                    DecorationCollider col;
                    const auto shape = collisionShapeTypeFromString(cj.value("shape", std::string("box")));
                    if (!shape)
                    {
                        res.error = m.id + ": decoration collider 'shape' must be box, sphere, cylinder or capsule";
                        return res;
                    }
                    col.type = *shape;
                    if (cj.contains("offset") && !readVec3(cj, "offset", col.offset))
                    {
                        res.error = m.id + ": decoration collider 'offset' must be [x,y,z]";
                        return res;
                    }
                    if (col.type == CollisionShapeType::Box)
                    {
                        if (cj.contains("size") && !readVec3(cj, "size", col.size))
                        {
                            res.error = m.id + ": box collider 'size' must be [x,y,z]";
                            return res;
                        }
                        if (col.size.x <= 0.0f || col.size.y <= 0.0f || col.size.z <= 0.0f)
                        {
                            res.error = m.id + ": box collider 'size' must be > 0";
                            return res;
                        }
                    }
                    else if (col.type == CollisionShapeType::Sphere)
                    {
                        col.radius = cj.value("radius", col.radius);
                        if (col.radius <= 0.0f)
                        {
                            res.error = m.id + ": sphere collider 'radius' must be > 0";
                            return res;
                        }
                    }
                    else
                    {
                        col.radius = cj.value("radius", col.radius);
                        col.height = cj.value("height", col.height);
                        if (col.radius <= 0.0f || col.height <= 0.0f)
                        {
                            res.error = m.id + ": cylinder/capsule collider needs 'radius' > 0 and 'height' > 0";
                            return res;
                        }
                    }
                    col.yaw = cj.value("yaw", 0.0f);
                    col.pitch = cj.value("pitch", 0.0f);
                    col.roll = cj.value("roll", 0.0f);
                    d.colliders.push_back(col);
                }
            }
            m.decorations.push_back(std::move(d));
        }
    }
    if (j.contains("vfx"))
    {
        if (!j["vfx"].is_array())
        {
            res.error = m.id + ": 'vfx' must be an array";
            return res;
        }
        for (const auto& vj : j["vfx"])
        {
            if (!vj.is_object())
            {
                res.error = m.id + ": each vfx entry must be an object";
                return res;
            }
            StampVfx v;
            v.effect = vj.value("effect", std::string());
            v.parent = vj.value("parent", -1);
            if (v.effect.empty())
            {
                res.error = m.id + ": vfx entry needs a non-empty 'effect'";
                return res;
            }
            if (!readVec3(vj, "pos", v.pos))
            {
                res.error = m.id + ": vfx 'pos' must be [x,y,z]";
                return res;
            }
            v.yaw = vj.value("yaw", 0.0f);
            v.radius = vj.value("radius", 1.0f);
            if (v.radius <= 0.0f)
            {
                res.error = m.id + ": vfx 'radius' must be > 0";
                return res;
            }
            if (vj.contains("tint") && vj["tint"].is_string())
            {
                if (auto c = parseColor(vj["tint"].get<std::string>())) v.tint = *c;
                else
                {
                    res.error = m.id + ": vfx 'tint' must be #RRGGBB or #RRGGBBAA";
                    return res;
                }
            }
            m.vfx.push_back(std::move(v));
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
            if (dj.contains("theme_tags"))
            {
                if (!dj["theme_tags"].is_array())
                {
                    res.error = m.id + ": door 'theme_tags' must be an array of strings";
                    return res;
                }
                for (const auto& t : dj["theme_tags"])
                {
                    if (!t.is_string())
                    {
                        res.error = m.id + ": door 'theme_tags' entries must be strings";
                        return res;
                    }
                    d.themeTags.push_back(t.get<std::string>());
                }
            }
            room.doors.push_back(std::move(d));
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

bool StampMeta::hasTag(std::string_view tag) const
{
    return std::find(tags.begin(), tags.end(), tag) != tags.end();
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

glm::mat4 decorationLocalMatrix(const StampDecoration& d)
{
    glm::mat4 m = glm::translate(glm::mat4(1.0f), d.pos);
    if (std::abs(d.yaw) > 1e-5f) m = glm::rotate(m, -glm::radians(d.yaw), glm::vec3(0.0f, 1.0f, 0.0f));
    if (std::abs(d.pitch) > 1e-5f) m = glm::rotate(m, glm::radians(d.pitch), glm::vec3(1.0f, 0.0f, 0.0f));
    if (std::abs(d.roll) > 1e-5f) m = glm::rotate(m, glm::radians(d.roll), glm::vec3(0.0f, 0.0f, 1.0f));
    if (std::abs(d.scale - 1.0f) > 1e-5f) m = glm::scale(m, glm::vec3(d.scale));
    return m;
}

void decomposeDecorationMatrix(const glm::mat4& m, glm::vec3& pos, float& yaw, float& pitch, float& roll, float& scale)
{
    pos = glm::vec3(m[3]);
    const float sx = glm::length(glm::vec3(m[0]));
    const float sy = glm::length(glm::vec3(m[1]));
    const float sz = glm::length(glm::vec3(m[2]));
    scale = std::max(0.01f, (sx + sy + sz) / 3.0f);

    const glm::vec3 c0 = sx > 1e-6f ? glm::vec3(m[0]) / sx : glm::vec3(1.0f, 0.0f, 0.0f);
    const glm::vec3 c1 = sy > 1e-6f ? glm::vec3(m[1]) / sy : glm::vec3(0.0f, 1.0f, 0.0f);
    const glm::vec3 c2 = sz > 1e-6f ? glm::vec3(m[2]) / sz : glm::vec3(0.0f, 0.0f, 1.0f);

    const float sinX = std::clamp(-c2.y, -1.0f, 1.0f);
    const float ax = std::asin(sinX);
    float ay = 0.0f, az = 0.0f;
    if (std::abs(std::cos(ax)) > 1e-4f)
    {
        ay = std::atan2(c2.x, c2.z);
        az = std::atan2(c0.y, c1.y);
    }
    else
    {
        ay = std::atan2(-c0.z, c0.x);
        az = 0.0f;
    }
    auto wrap = [](float deg)
    {
        float r = std::fmod(deg, 360.0f);
        if (r < 0.0f) r += 360.0f;
        if (std::abs(r) < 1e-3f || std::abs(r - 360.0f) < 1e-3f) r = 0.0f;
        return r;
    };
    auto tidy = [](float deg)
    { return std::abs(deg) < 1e-3f ? 0.0f : deg; };
    yaw = wrap(-glm::degrees(ay));
    pitch = tidy(glm::degrees(ax));
    roll = tidy(glm::degrees(az));
}

std::vector<glm::mat4> evaluateDecorations(std::span<const StampDecoration> decs)
{
    const size_t n = decs.size();
    std::vector<glm::mat4> out(n, glm::mat4(1.0f));
    std::vector<u8> state(n, 0); // 0 = unvisited, 1 = visiting (cycle guard), 2 = done
    auto eval = [&](auto& self, size_t i) -> const glm::mat4&
    {
        if (state[i] == 2) return out[i];
        state[i] = 1;
        const glm::mat4 local = decorationLocalMatrix(decs[i]);
        const i32 p = decs[i].parent;
        if (p >= 0 && static_cast<size_t>(p) < n && state[static_cast<size_t>(p)] != 1)
            out[i] = self(self, static_cast<size_t>(p)) * local;
        else out[i] = local;
        state[i] = 2;
        return out[i];
    };
    for (size_t i = 0; i < n; ++i) eval(eval, i);
    return out;
}

glm::mat4 evaluateStampVfx(const StampVfx& v, std::span<const glm::mat4> decMats)
{
    glm::mat4 local = glm::translate(glm::mat4(1.0f), v.pos);
    if (std::abs(v.yaw) > 1e-5f) local = glm::rotate(local, -glm::radians(v.yaw), glm::vec3(0.0f, 1.0f, 0.0f));
    if (v.parent >= 0 && static_cast<size_t>(v.parent) < decMats.size()) return decMats[static_cast<size_t>(v.parent)] * local;
    return local;
}

} // namespace bq
