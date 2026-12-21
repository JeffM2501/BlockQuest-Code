#include "bq/edit/StampDocument.h"

#include "bq/world/BlockRegistry.h"
#include "bq/worldgen/StampLibrary.h"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/vector_relational.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <format>
#include <map>
#include <set>
#include <unordered_map>

namespace bq::edit
{

namespace
{

using ojson = nlohmann::ordered_json;

constexpr std::array kKnownKeys = {"id", "type", "tags", "size", "anchor", "blend", "placement", "markers", "zones", "decorations", "vfx", "room", "town", "palette", "layers", "body_file"};

// Palette characters after a block's own initial. Space (keep) and '.' (air) are reserved.
constexpr std::string_view kPaletteChars =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789#$%&*+-=?@^~<>/|:;,_!()[]{}";

bool isRampShape(VoxelShape s) { return s == VoxelShape::Ramp || s == VoxelShape::InnerCorner || s == VoxelShape::OuterCorner; }

Voxel withOrient(Voxel v, Orientation o) { return Voxel::make(v.material(), v.shape(), v.height(), o); }

const char* orientName(Orientation o)
{
    switch (o)
    {
        case Orientation::North: return "N";
        case Orientation::East: return "E";
        case Orientation::South: return "S";
        case Orientation::West: return "W";
    }
    return "N";
}

const char* shapeName(VoxelShape s)
{
    switch (s)
    {
        case VoxelShape::Partial: return "partial";
        case VoxelShape::Ramp: return "ramp";
        case VoxelShape::InnerCorner: return "inner";
        case VoxelShape::OuterCorner: return "outer";
        default: return "full";
    }
}

ojson ivec(glm::ivec3 v) { return ojson::array({v.x, v.y, v.z}); }

float round4(float v) { return std::round(v * 10000.0f) / 10000.0f; }
ojson fvec(glm::vec3 v) { return ojson::array({round4(v.x), round4(v.y), round4(v.z)}); }

std::string hexColor(u32 rgba)
{
    if ((rgba & 0xFFu) == 0xFFu) return std::format("#{:06X}", rgba >> 8);
    return std::format("#{:08X}", rgba);
}

float wrapYaw(float deg)
{
    float r = std::fmod(deg, 360.0f);
    if (r < 0.0f) r += 360.0f;
    return r;
}

bool insideF(glm::vec3 p, glm::ivec3 s)
{
    return p.x >= 0.0f && p.y >= 0.0f && p.z >= 0.0f && p.x <= static_cast<float>(s.x) && p.y <= static_cast<float>(s.y) && p.z <= static_cast<float>(s.z);
}

bool inBoxF(glm::vec3 p, glm::ivec3 lo, glm::ivec3 hi)
{
    return p.x >= static_cast<float>(lo.x) && p.y >= static_cast<float>(lo.y) && p.z >= static_cast<float>(lo.z) &&
        p.x <= static_cast<float>(hi.x + 1) && p.y <= static_cast<float>(hi.y + 1) && p.z <= static_cast<float>(hi.z + 1);
}

std::pair<glm::ivec3, glm::ivec3> ordered(glm::ivec3 a, glm::ivec3 b) { return {glm::min(a, b), glm::max(a, b)}; }

} // namespace

std::string_view markerTypeName(StampMarkerType t)
{
    switch (t)
    {
        case StampMarkerType::MobSpawn: return "mob_spawn";
        case StampMarkerType::LootChest: return "loot_chest";
        case StampMarkerType::NpcAnchor: return "npc_anchor";
        case StampMarkerType::CraftingStation: return "crafting_station";
        case StampMarkerType::Custom: return "custom";
        case StampMarkerType::Interactive: return "interactive";
    }
    return "custom";
}

Voxel rotateVoxel(Voxel v, int turns)
{
    if (!isRampShape(v.shape()) || v == kStampKeepVoxel) return v;
    const int t = ((turns % 4) + 4) % 4;
    return withOrient(v, static_cast<Orientation>((static_cast<int>(v.orientation()) + t) % 4));
}

Voxel mirrorVoxel(Voxel v, bool acrossX)
{
    if (!isRampShape(v.shape()) || v == kStampKeepVoxel) return v;
    const Orientation o = v.orientation();
    using enum Orientation;
    if (v.shape() == VoxelShape::Ramp)
    {
        if (acrossX) return withOrient(v, o == East ? West : o == West ? East :
                                                                         o);
        return withOrient(v, o == North ? South : o == South ? North :
                                                               o);
    }
    // Corners name the high corner / sides clockwise from `o` (N = north-east).
    if (acrossX) return withOrient(v, o == North ? West : o == West ? North :
            o == East                                               ? South :
                                                                      East);
    return withOrient(v, o == North ? East : o == East ? North :
            o == South                                 ? West :
                                                         South);
}

StampClipboard rotateClipboard(const StampClipboard& c, int turns)
{
    StampClipboard cur = c;
    for (int t = 0; t < ((turns % 4) + 4) % 4; ++t)
    {
        StampClipboard r;
        const glm::ivec3 s = cur.size;
        r.size = {s.z, s.y, s.x};
        r.voxels.resize(cur.voxels.size());
        // Clockwise from above: (x, z) -> (sz - 1 - z, x).
        for (i32 y = 0; y < s.y; ++y)
            for (i32 z = 0; z < s.z; ++z)
                for (i32 x = 0; x < s.x; ++x)
                {
                    const i32 nx = s.z - 1 - z, nz = x;
                    r.voxels[static_cast<size_t>(nx + nz * r.size.x + y * r.size.x * r.size.z)] =
                        rotateVoxel(cur.voxels[static_cast<size_t>(x + z * s.x + y * s.x * s.z)], 1);
                }
        for (auto m : cur.markers)
        {
            m.pos = {s.z - 1 - m.pos.z, m.pos.y, m.pos.x};
            r.markers.push_back(m);
        }
        for (auto z : cur.zones)
        {
            const glm::ivec3 a{s.z - 1 - z.min.z, z.min.y, z.min.x};
            const glm::ivec3 b{s.z - 1 - z.max.z, z.max.y, z.max.x};
            z.min = glm::min(a, b);
            z.max = glm::max(a, b);
            r.zones.push_back(std::move(z));
        }
        for (auto d : cur.decorations)
        {
            if (d.parent < 0)
            {
                d.pos = {static_cast<float>(s.z) - d.pos.z, d.pos.y, d.pos.x};
                d.yaw = wrapYaw(d.yaw + 90.0f);
            }
            r.decorations.push_back(std::move(d));
        }
        for (auto v : cur.vfx)
        {
            if (v.parent < 0)
            {
                v.pos = {static_cast<float>(s.z) - v.pos.z, v.pos.y, v.pos.x};
                v.yaw = wrapYaw(v.yaw + 90.0f);
            }
            r.vfx.push_back(std::move(v));
        }
        cur = std::move(r);
    }
    return cur;
}

StampClipboard mirrorClipboard(const StampClipboard& c, bool acrossX)
{
    StampClipboard r = c;
    const glm::ivec3 s = c.size;
    for (i32 y = 0; y < s.y; ++y)
        for (i32 z = 0; z < s.z; ++z)
            for (i32 x = 0; x < s.x; ++x)
            {
                const i32 nx = acrossX ? s.x - 1 - x : x, nz = acrossX ? z : s.z - 1 - z;
                r.voxels[static_cast<size_t>(nx + nz * s.x + y * s.x * s.z)] = mirrorVoxel(c.voxels[static_cast<size_t>(x + z * s.x + y * s.x * s.z)], acrossX);
            }
    for (auto& m : r.markers)
        if (acrossX) m.pos.x = s.x - 1 - m.pos.x;
        else m.pos.z = s.z - 1 - m.pos.z;
    for (auto& z : r.zones)
    {
        if (acrossX)
        {
            const i32 a = s.x - 1 - z.min.x, b = s.x - 1 - z.max.x;
            z.min.x = std::min(a, b);
            z.max.x = std::max(a, b);
        }
        else
        {
            const i32 a = s.z - 1 - z.min.z, b = s.z - 1 - z.max.z;
            z.min.z = std::min(a, b);
            z.max.z = std::max(a, b);
        }
    }
    for (auto& d : r.decorations)
    {
        if (d.parent >= 0) continue;
        if (acrossX)
        {
            d.pos.x = static_cast<float>(s.x) - d.pos.x;
            d.yaw = wrapYaw(-d.yaw);
        }
        else
        {
            d.pos.z = static_cast<float>(s.z) - d.pos.z;
            d.yaw = wrapYaw(180.0f - d.yaw);
        }
    }
    for (auto& v : r.vfx)
    {
        if (v.parent >= 0) continue;
        if (acrossX)
        {
            v.pos.x = static_cast<float>(s.x) - v.pos.x;
            v.yaw = wrapYaw(-v.yaw);
        }
        else
        {
            v.pos.z = static_cast<float>(s.z) - v.pos.z;
            v.yaw = wrapYaw(180.0f - v.yaw);
        }
    }
    return r;
}

StampSaveResult encodeStamp(const StampState& st, const BlockRegistry& blocks, bool forceBinary)
{
    StampSaveResult res;
    const StampMeta& m = st.meta;
    const StampBody& b = st.body;
    if (m.id.empty())
    {
        res.error = "the stamp needs an id";
        return res;
    }
    if (b.size.x <= 0 || b.size.y <= 0 || b.size.z <= 0 || b.voxels.size() != static_cast<size_t>(b.size.x * b.size.y * b.size.z))
    {
        res.error = "the stamp body doesn't match its size";
        return res;
    }

    // Palette: one character per distinct voxel. More than the characters available (or a big
    // stamp) saves a binary body instead.
    std::map<u32, char> charOf;
    std::set<char> used{' ', '.'};
    bool binary = forceBinary || b.voxels.size() > kStampTextLayerLimit;
    ojson palette = ojson::object();
    if (!binary)
    {
        for (Voxel v : b.voxels)
        {
            if (v == kStampKeepVoxel || charOf.contains(v.bits)) continue;
            if (v.isEmpty())
            {
                charOf[v.bits] = '.';
                palette["."] = "air";
                continue;
            }
            const MaterialId id = v.material();
            if (id == 0 || id >= blocks.size())
            {
                res.error = std::format("unknown material id {} in the body", id);
                return res;
            }
            const std::string& name = blocks.def(id).name;
            char pick = 0;
            const char initial = name.empty() ? 'X' : name[0];
            for (char cand : {static_cast<char>(std::toupper(static_cast<unsigned char>(initial))), static_cast<char>(std::tolower(static_cast<unsigned char>(initial)))})
                if (!pick && std::isalpha(static_cast<unsigned char>(cand)) && !used.contains(cand)) pick = cand;
            for (char cand : kPaletteChars)
                if (!pick && !used.contains(cand)) pick = cand;
            if (!pick)
            {
                binary = true;
                break;
            }
            used.insert(pick);
            charOf[v.bits] = pick;
            if (v == Voxel::make(id)) palette[std::string(1, pick)] = name;
            else
            {
                ojson e = ojson::object();
                e["block"] = name;
                if (v.shape() != VoxelShape::Full) e["shape"] = shapeName(v.shape());
                if (v.height() != HeightLevel::Full) e["height"] = static_cast<int>(v.height()) + 1;
                if (v.orientation() != Orientation::North) e["orient"] = orientName(v.orientation());
                palette[std::string(1, pick)] = e;
            }
        }
        // Sorted palette keys read better: air first, then the rest by character.
        if (!binary)
        {
            ojson sorted = ojson::object();
            if (palette.contains(".")) sorted["."] = palette["."];
            std::vector<std::string> keys;
            for (const auto& [k, v] : palette.items())
                if (k != ".") keys.push_back(k);
            std::sort(keys.begin(), keys.end());
            for (const auto& k : keys) sorted[k] = palette[k];
            palette = std::move(sorted);
        }
    }

    ojson j = ojson::object();
    j["id"] = m.id;
    j["type"] = m.type;
    if (!m.tags.empty()) j["tags"] = m.tags;
    j["size"] = ivec(b.size);
    j["anchor"] = ivec(m.anchor);
    ojson blend = {{"foundation_depth", m.blend.foundationDepth}, {"leveling_radius", m.blend.levelingRadius}, {"use_ramps", m.blend.useRamps}};
    if (!m.blend.foundationBlock.empty()) blend["foundation_block"] = m.blend.foundationBlock;
    j["blend"] = blend;
    ojson placement = {{"biomes", m.placement.biomes}, {"weight", m.placement.weight}, {"max_slope", m.placement.maxSlope}};
    if (m.placement.unique) placement["unique"] = true;
    if (m.placement.minDistance > 0.0f) placement["min_distance"] = m.placement.minDistance;
    if (!m.placement.minDistanceFromTags.empty())
    {
        ojson dists = ojson::object();
        for (const auto& [tag, dist] : m.placement.minDistanceFromTags) dists[tag] = dist;
        placement["min_distance_from_tags"] = dists;
    }
    j["placement"] = placement;
    ojson markers = ojson::array();
    for (const auto& mk : m.markers)
    {
        ojson mj = {{"type", markerTypeName(mk.type)}, {"pos", ivec(mk.pos)}};
        if (!mk.tag.empty()) mj["tag"] = mk.tag;
        markers.push_back(mj);
    }
    j["markers"] = markers;
    if (!m.zones.empty())
    {
        ojson zones = ojson::array();
        for (const auto& zn : m.zones)
        {
            ojson zj = {{"type", stampZoneTypeName(zn.type)}, {"min", ivec(zn.min)}, {"max", ivec(zn.max)}};
            if (!zn.tag.empty()) zj["tag"] = zn.tag;
            if (zn.type == StampZoneType::DungeonEntry && !zn.themeTags.empty()) zj["theme_tags"] = zn.themeTags;
            if (zn.type == StampZoneType::DungeonEntry && zn.singleUse) zj["single_use"] = true;
            if (zn.type == StampZoneType::NoAggro)
            {
                if (!zn.enabled) zj["enabled"] = false;
                if (!zn.noAggro) zj["no_aggro"] = false;
                if (zn.nonAttackable) zj["non_attackable"] = true;
                if (zn.immobile) zj["immobile"] = true;
            }
            zones.push_back(zj);
        }
        j["zones"] = zones;
    }
    if (!m.decorations.empty())
    {
        ojson decs = ojson::array();
        for (const auto& d : m.decorations)
        {
            ojson dj = ojson::object();
            if (!d.name.empty()) dj["name"] = d.name;
            if (d.parent >= 0) dj["parent"] = d.parent;
            dj["model"] = d.model;
            dj["pos"] = fvec(d.pos);
            if (std::abs(d.yaw) > 1e-4f) dj["yaw"] = round4(d.yaw);
            if (std::abs(d.pitch) > 1e-4f) dj["pitch"] = round4(d.pitch);
            if (std::abs(d.roll) > 1e-4f) dj["roll"] = round4(d.roll);
            if (std::abs(d.scale - 1.0f) > 1e-4f) dj["scale"] = round4(d.scale);
            if (d.tint != 0xFFFFFFFFu) dj["tint"] = hexColor(d.tint);
            if (!d.vfx.empty()) dj["vfx"] = d.vfx;
            if (!d.vfxSocket.empty()) dj["vfx_socket"] = d.vfxSocket;
            if (glm::dot(d.vfxOffset, d.vfxOffset) > 1e-8f) dj["vfx_offset"] = fvec(d.vfxOffset);
            if (d.light)
            {
                ojson lj = {{"color", hexColor(d.light->color)}, {"radius", round4(d.light->radius)}, {"intensity", round4(d.light->intensity)}};
                if (glm::dot(d.light->offset, d.light->offset) > 1e-8f) lj["offset"] = fvec(d.light->offset);
                dj["light"] = lj;
            }
            if (!d.colliders.empty())
            {
                ojson cols = ojson::array();
                for (const auto& c : d.colliders)
                {
                    ojson cj = ojson::object();
                    cj["shape"] = collisionShapeTypeName(c.type);
                    if (glm::dot(c.offset, c.offset) > 1e-8f) cj["offset"] = fvec(c.offset);
                    if (c.type == CollisionShapeType::Box)
                    {
                        cj["size"] = fvec(c.size);
                    }
                    else if (c.type == CollisionShapeType::Sphere)
                    {
                        cj["radius"] = round4(c.radius);
                    }
                    else
                    {
                        cj["radius"] = round4(c.radius);
                        cj["height"] = round4(c.height);
                    }
                    if (c.type != CollisionShapeType::Sphere)
                    {
                        if (std::abs(c.yaw) > 1e-4f) cj["yaw"] = round4(c.yaw);
                        if (std::abs(c.pitch) > 1e-4f) cj["pitch"] = round4(c.pitch);
                        if (std::abs(c.roll) > 1e-4f) cj["roll"] = round4(c.roll);
                    }
                    cols.push_back(cj);
                }
                dj["colliders"] = cols;
            }
            decs.push_back(dj);
        }
        j["decorations"] = decs;
    }
    if (!m.vfx.empty())
    {
        ojson vfxs = ojson::array();
        for (const auto& v : m.vfx)
        {
            ojson vj = ojson::object();
            if (v.parent >= 0) vj["parent"] = v.parent;
            vj["effect"] = v.effect;
            vj["pos"] = fvec(v.pos);
            if (std::abs(v.yaw) > 1e-4f) vj["yaw"] = round4(v.yaw);
            if (v.tint != 0xFFFFFFFFu) vj["tint"] = hexColor(v.tint);
            if (std::abs(v.radius - 1.0f) > 1e-4f) vj["radius"] = round4(v.radius);
            vfxs.push_back(vj);
        }
        j["vfx"] = vfxs;
    }
    if (m.room)
    {
        ojson doors = ojson::array();
        for (const auto& d : m.room->doors)
        {
            ojson dj = {{"pos", ivec(d.pos)}, {"dir", orientName(d.dir)}};
            if (!d.themeTags.empty()) dj["theme_tags"] = d.themeTags;
            doors.push_back(dj);
        }
        j["room"] = {{"role", m.room->role}, {"doors", doors}};
    }
    if (m.town)
    {
        ojson t = {{"district", m.town->district}};
        if (!m.town->tags.empty()) t["tags"] = m.town->tags;
        if (!m.town->biomes.empty()) t["biomes"] = m.town->biomes;
        if (m.town->underground) t["underground"] = true;
        j["town"] = t;
    }
    auto extra = ojson::parse(st.extraJson, nullptr, false);
    if (extra.is_object())
        for (const auto& [k, v] : extra.items())
            if (std::find(kKnownKeys.begin(), kKnownKeys.end(), k) == kKnownKeys.end()) j[k] = v;

    // Hand-formatted so diffs stay readable: one line per palette entry, marker and layer row.
    std::string out = "{\n";
    bool first = true;
    auto field = [&](const std::string& key, const std::string& value)
    {
        out += (first ? "" : ",\n") + std::string("  ") + ojson(key).dump() + ": " + value;
        first = false;
    };
    for (const auto& [k, v] : j.items())
    {
        if ((k == "markers" || k == "zones" || k == "decorations" || k == "vfx") && !v.empty())
        {
            std::string s = "[\n";
            for (size_t i = 0; i < v.size(); ++i) s += "    " + v[i].dump(-1, ' ', false) + (i + 1 < v.size() ? ",\n" : "\n");
            field(k, s + "  ]");
        }
        else field(k, v.dump());
    }
    if (binary)
    {
        res.bodyFile = m.id + ".bqstamp";
        res.body = b.serialize();
        field("body_file", ojson(res.bodyFile).dump());
    }
    else
    {
        std::string p = "{\n";
        size_t i = 0;
        for (const auto& [k, v] : palette.items()) p += "    " + ojson(k).dump() + ": " + v.dump() + (++i < palette.size() ? ",\n" : "\n");
        field("palette", p + "  }");
        std::string layers = "[\n";
        for (i32 y = 0; y < b.size.y; ++y)
        {
            layers += "    [\n";
            for (i32 z = 0; z < b.size.z; ++z)
            {
                std::string row;
                for (i32 x = 0; x < b.size.x; ++x)
                {
                    const Voxel v = b.voxels[static_cast<size_t>(x + z * b.size.x + y * b.size.x * b.size.z)];
                    row += v == kStampKeepVoxel ? ' ' : charOf.at(v.bits);
                }
                layers += "      " + ojson(row).dump() + (z + 1 < b.size.z ? ",\n" : "\n");
            }
            layers += std::string("    ]") + (y + 1 < b.size.y ? ",\n" : "\n");
        }
        field("layers", layers + "  ]");
    }
    out += "\n}\n";
    res.json = std::move(out);
    return res;
}

// ---- StampDocument -----------------------------------------------------------------------------

void StampDocument::newStamp(std::string id, glm::ivec3 size)
{
    StampState s;
    size = glm::clamp(size, glm::ivec3(1), glm::ivec3(kMaxStampEdge));
    s.meta.id = std::move(id);
    s.meta.type = "ruin";
    s.meta.size = size;
    s.meta.anchor = {size.x / 2, 0, size.z / 2};
    s.body.size = size;
    s.body.voxels.assign(static_cast<size_t>(size.x * size.y * size.z), kStampKeepVoxel);
    reset(std::move(s));
}

std::string StampDocument::open(std::string_view jsonText, const vfs::Vfs* vfs, std::string_view virtualPath)
{
    auto res = loadStamp(jsonText, *m_blocks, vfs, virtualPath);
    if (!res.stamp) return res.error;
    StampState s;
    s.meta = std::move(res.stamp->meta);
    s.body = std::move(res.stamp->body);
    auto j = ojson::parse(jsonText, nullptr, false);
    ojson extra = ojson::object();
    if (j.is_object())
        for (const auto& [k, v] : j.items())
            if (std::find(kKnownKeys.begin(), kKnownKeys.end(), k) == kKnownKeys.end()) extra[k] = v;
    s.extraJson = extra.dump();
    reset(std::move(s));
    return {};
}

bool StampDocument::inside(glm::ivec3 p) const
{
    const glm::ivec3 s = size();
    return p.x >= 0 && p.y >= 0 && p.z >= 0 && p.x < s.x && p.y < s.y && p.z < s.z;
}

size_t StampDocument::index(glm::ivec3 p) const
{
    const glm::ivec3 s = size();
    return static_cast<size_t>(p.x + p.z * s.x + p.y * s.x * s.z);
}

Voxel StampDocument::at(glm::ivec3 p) const { return inside(p) ? state().body.voxels[index(p)] : kStampKeepVoxel; }

Voxel StampDocument::normalized(Voxel v)
{
    if (v == kStampKeepVoxel) return v;
    return v.isEmpty() ? Voxel::air() : v;
}

bool StampDocument::setVoxel(glm::ivec3 p, Voxel v, u64 mergeKey)
{
    v = normalized(v);
    if (!inside(p) || at(p) == v) return false;
    edit("Place block", mergeKey).body.voxels[index(p)] = v;
    return true;
}

bool StampDocument::paint(glm::ivec3 a, glm::ivec3 b, MaterialId material, u64 mergeKey)
{
    auto [lo, hi] = ordered(a, b);
    lo = glm::max(lo, glm::ivec3(0));
    hi = glm::min(hi, size() - 1);
    const auto& def = m_blocks->def(material);
    std::vector<std::pair<size_t, Voxel>> cells;
    for (i32 y = lo.y; y <= hi.y; ++y)
        for (i32 z = lo.z; z <= hi.z; ++z)
            for (i32 x = lo.x; x <= hi.x; ++x)
            {
                const Voxel v = at({x, y, z});
                if (v == kStampKeepVoxel || v.isEmpty() || v.material() == material) continue;
                if (v.shape() == VoxelShape::Partial && !def.allowPartial) continue;
                if (isRampShape(v.shape()) && !def.allowRamp) continue;
                cells.emplace_back(index({x, y, z}), Voxel::make(material, v.shape(), v.height(), v.orientation()));
            }
    if (cells.empty()) return false;
    auto& s = edit("Paint", mergeKey);
    for (const auto& [i, v] : cells) s.body.voxels[i] = v;
    return true;
}

std::optional<Voxel> changeBlock(Voxel v, const BlockChange& c, const BlockRegistry& blocks)
{
    if (v == kStampKeepVoxel || v.isEmpty()) return v;
    const MaterialId material = c.material.value_or(v.material());
    VoxelShape shape = c.shape.value_or(v.shape());
    HeightLevel height = shape == VoxelShape::Partial ? v.height() : HeightLevel::Full;
    if (c.shape == VoxelShape::Partial && v.shape() != VoxelShape::Partial) height = HeightLevel::Half;
    if (c.height && (shape == VoxelShape::Partial || shape == VoxelShape::Full))
    {
        height = *c.height;
        shape = height == HeightLevel::Full ? VoxelShape::Full : VoxelShape::Partial;
    }
    if (shape == VoxelShape::Empty) return std::nullopt;
    const auto& def = blocks.def(material);
    const bool cube = def.render == BlockRender::Cube;
    if (shape == VoxelShape::Partial && !(cube && def.allowPartial)) return std::nullopt;
    if (isRampShape(shape) && !(cube && def.allowRamp)) return std::nullopt;
    return Voxel::make(material, shape, shape == VoxelShape::Partial ? height : HeightLevel::Full, c.orient.value_or(v.orientation()));
}

bool StampDocument::changeBlocks(glm::ivec3 a, glm::ivec3 b, const BlockChange& c, size_t* skipped)
{
    auto [lo, hi] = ordered(a, b);
    lo = glm::max(lo, glm::ivec3(0));
    hi = glm::min(hi, size() - 1);
    size_t refused = 0;
    std::vector<std::pair<size_t, Voxel>> cells;
    for (i32 y = lo.y; y <= hi.y; ++y)
        for (i32 z = lo.z; z <= hi.z; ++z)
            for (i32 x = lo.x; x <= hi.x; ++x)
            {
                const Voxel v = at({x, y, z});
                const auto n = changeBlock(v, c, *m_blocks);
                if (!n) ++refused;
                else if (*n != v) cells.emplace_back(index({x, y, z}), *n);
            }
    if (skipped) *skipped = refused;
    if (cells.empty()) return false;
    auto& s = edit("Change blocks");
    for (const auto& [i, v] : cells) s.body.voxels[i] = v;
    return true;
}

bool StampDocument::replaceMaterial(MaterialId from, MaterialId to, size_t* replaced, size_t* skipped)
{
    if (replaced) *replaced = 0;
    if (skipped) *skipped = 0;
    if (from == 0 || to == 0 || from == to) return false;

    size_t refused = 0;
    std::vector<std::pair<size_t, Voxel>> cells;
    const auto& voxels = state().body.voxels;
    const BlockChange change{.material = to};
    for (size_t i = 0; i < voxels.size(); ++i)
    {
        const Voxel v = voxels[i];
        if (v == kStampKeepVoxel || v.isEmpty() || v.material() != from) continue;
        const auto n = changeBlock(v, change, *m_blocks);
        if (!n) ++refused;
        else if (*n != v) cells.emplace_back(i, *n);
    }
    if (replaced) *replaced = cells.size();
    if (skipped) *skipped = refused;
    if (cells.empty()) return false;

    auto& s = edit("Replace material");
    for (const auto& [i, v] : cells) s.body.voxels[i] = v;
    return true;
}

BlockSummary StampDocument::summarize(glm::ivec3 a, glm::ivec3 b) const
{
    auto [lo, hi] = ordered(a, b);
    lo = glm::max(lo, glm::ivec3(0));
    hi = glm::min(hi, size() - 1);
    BlockSummary out;
    bool sameMaterial = true, sameShape = true, sameHeight = true, sameOrient = true;
    for (i32 y = lo.y; y <= hi.y; ++y)
        for (i32 z = lo.z; z <= hi.z; ++z)
            for (i32 x = lo.x; x <= hi.x; ++x)
            {
                const Voxel v = at({x, y, z});
                if (v == kStampKeepVoxel || v.isEmpty()) continue;
                const HeightLevel h = v.shape() == VoxelShape::Partial ? v.height() : HeightLevel::Full;
                if (out.blocks++ == 0)
                {
                    out.material = v.material();
                    out.shape = v.shape();
                    out.height = h;
                    out.orient = v.orientation();
                    continue;
                }
                sameMaterial = sameMaterial && out.material == v.material();
                sameShape = sameShape && out.shape == v.shape();
                sameHeight = sameHeight && out.height == h;
                sameOrient = sameOrient && out.orient == v.orientation();
            }
    if (!sameMaterial) out.material.reset();
    if (!sameShape) out.shape.reset();
    if (!sameHeight) out.height.reset();
    if (!sameOrient) out.orient.reset();
    return out;
}

bool StampDocument::fillBox(glm::ivec3 a, glm::ivec3 b, Voxel v, bool hollow)
{
    v = normalized(v);
    auto [lo, hi] = ordered(a, b);
    lo = glm::max(lo, glm::ivec3(0));
    hi = glm::min(hi, size() - 1);
    std::vector<size_t> cells;
    for (i32 y = lo.y; y <= hi.y; ++y)
        for (i32 z = lo.z; z <= hi.z; ++z)
            for (i32 x = lo.x; x <= hi.x; ++x)
            {
                const bool edge = x == lo.x || x == hi.x || y == lo.y || y == hi.y || z == lo.z || z == hi.z;
                if (hollow && !edge) continue;
                if (at({x, y, z}) != v) cells.push_back(index({x, y, z}));
            }
    if (cells.empty()) return false;
    auto& s = edit(hollow ? "Hollow box" : "Fill box");
    for (size_t c : cells) s.body.voxels[c] = v;
    return true;
}

bool StampDocument::line(glm::ivec3 a, glm::ivec3 b, Voxel v)
{
    v = normalized(v);
    const glm::ivec3 d = b - a;
    const i32 steps = std::max({std::abs(d.x), std::abs(d.y), std::abs(d.z)});
    std::vector<size_t> cells;
    for (i32 i = 0; i <= steps; ++i)
    {
        const float t = steps == 0 ? 0.0f : static_cast<float>(i) / static_cast<float>(steps);
        const glm::ivec3 p{static_cast<i32>(std::lround(static_cast<float>(a.x) + static_cast<float>(d.x) * t)),
            static_cast<i32>(std::lround(static_cast<float>(a.y) + static_cast<float>(d.y) * t)),
            static_cast<i32>(std::lround(static_cast<float>(a.z) + static_cast<float>(d.z) * t))};
        if (inside(p) && at(p) != v) cells.push_back(index(p));
    }
    if (cells.empty()) return false;
    auto& s = edit("Line");
    for (size_t c : cells) s.body.voxels[c] = v;
    return true;
}

bool StampDocument::floodFillLayer(glm::ivec3 start, Voxel v)
{
    v = normalized(v);
    if (!inside(start)) return false;
    const Voxel from = at(start);
    if (from == v) return false;
    std::vector<u8> seen(state().body.voxels.size(), 0);
    std::vector<glm::ivec3> stack{start}, cells;
    seen[index(start)] = 1;
    while (!stack.empty())
    {
        const glm::ivec3 p = stack.back();
        stack.pop_back();
        cells.push_back(p);
        for (const glm::ivec3 o : {glm::ivec3(1, 0, 0), glm::ivec3(-1, 0, 0), glm::ivec3(0, 0, 1), glm::ivec3(0, 0, -1)})
        {
            const glm::ivec3 n = p + o;
            if (!inside(n) || seen[index(n)] || at(n) != from) continue;
            seen[index(n)] = 1;
            stack.push_back(n);
        }
    }
    auto& s = edit("Flood fill");
    for (const auto& p : cells) s.body.voxels[index(p)] = v;
    return true;
}

StampClipboard StampDocument::copy(glm::ivec3 a, glm::ivec3 b) const
{
    StampClipboard c;
    auto [lo, hi] = ordered(a, b);
    lo = glm::max(lo, glm::ivec3(0));
    hi = glm::min(hi, size() - 1);
    if (glm::any(glm::greaterThan(lo, hi))) return c;
    c.size = hi - lo + 1;
    c.voxels.reserve(static_cast<size_t>(c.size.x * c.size.y * c.size.z));
    for (i32 y = lo.y; y <= hi.y; ++y)
        for (i32 z = lo.z; z <= hi.z; ++z)
            for (i32 x = lo.x; x <= hi.x; ++x) c.voxels.push_back(at({x, y, z}));
    for (const auto& m : state().meta.markers)
        if (glm::all(glm::greaterThanEqual(m.pos, lo)) && glm::all(glm::lessThanEqual(m.pos, hi)))
        {
            StampMarker mk = m;
            mk.pos -= lo;
            c.markers.push_back(mk);
        }
    for (const auto& z : state().meta.zones)
        if (glm::all(glm::greaterThanEqual(z.min, lo)) && glm::all(glm::lessThanEqual(z.max, hi)))
        {
            StampZone zn = z;
            zn.min -= lo;
            zn.max -= lo;
            c.zones.push_back(std::move(zn));
        }
    const auto decMats = evaluateDecorations(state().meta.decorations);
    std::vector<i32> decRemap(state().meta.decorations.size(), -1);
    for (size_t i = 0; i < state().meta.decorations.size(); ++i)
    {
        const auto& d = state().meta.decorations[i];
        const glm::vec3 wp = glm::vec3(decMats[i][3]);
        if (inBoxF(wp, lo, hi))
        {
            decRemap[i] = static_cast<i32>(c.decorations.size());
            StampDecoration dc = d;
            if (dc.parent < 0) dc.pos -= glm::vec3(lo);
            c.decorations.push_back(std::move(dc));
        }
    }
    for (auto& dc : c.decorations)
        if (dc.parent >= 0)
            dc.parent = static_cast<size_t>(dc.parent) < decRemap.size() ? decRemap[static_cast<size_t>(dc.parent)] : -1;
    for (const auto& v : state().meta.vfx)
    {
        const glm::vec3 wp = glm::vec3(evaluateStampVfx(v, decMats)[3]);
        if (inBoxF(wp, lo, hi))
        {
            StampVfx vc = v;
            if (vc.parent >= 0 && static_cast<size_t>(vc.parent) < decRemap.size() && decRemap[static_cast<size_t>(vc.parent)] >= 0)
                vc.parent = decRemap[static_cast<size_t>(vc.parent)];
            else
            {
                vc.parent = -1;
                vc.pos = wp - glm::vec3(lo);
            }
            c.vfx.push_back(std::move(vc));
        }
    }
    return c;
}

bool StampDocument::cut(glm::ivec3 a, glm::ivec3 b, StampClipboard& out)
{
    out = copy(a, b);
    if (out.empty()) return false;
    auto [lo, hi] = ordered(a, b);
    lo = glm::max(lo, glm::ivec3(0));
    hi = glm::min(hi, size() - 1);
    auto& s = edit("Cut");
    for (i32 y = lo.y; y <= hi.y; ++y)
        for (i32 z = lo.z; z <= hi.z; ++z)
            for (i32 x = lo.x; x <= hi.x; ++x) s.body.voxels[index({x, y, z})] = kStampKeepVoxel;
    std::erase_if(s.meta.markers, [&](const StampMarker& m)
    { return glm::all(glm::greaterThanEqual(m.pos, lo)) && glm::all(glm::lessThanEqual(m.pos, hi)); });
    std::erase_if(s.meta.zones, [&](const StampZone& z)
    { return glm::all(glm::greaterThanEqual(z.min, lo)) && glm::all(glm::lessThanEqual(z.max, hi)); });
    std::erase_if(s.meta.decorations, [&](const StampDecoration& d)
    { return inBoxF(d.pos, lo, hi); });
    std::erase_if(s.meta.vfx, [&](const StampVfx& v)
    { return inBoxF(v.pos, lo, hi); });
    return true;
}

bool StampDocument::paste(const StampClipboard& c, glm::ivec3 at, bool skipKeep)
{
    if (c.empty()) return false;
    std::vector<std::pair<size_t, Voxel>> cells;
    for (i32 y = 0; y < c.size.y; ++y)
        for (i32 z = 0; z < c.size.z; ++z)
            for (i32 x = 0; x < c.size.x; ++x)
            {
                const Voxel v = c.voxels[static_cast<size_t>(x + z * c.size.x + y * c.size.x * c.size.z)];
                const glm::ivec3 p = at + glm::ivec3(x, y, z);
                if ((skipKeep && v == kStampKeepVoxel) || !inside(p) || this->at(p) == v) continue;
                cells.emplace_back(index(p), v);
            }
    std::vector<StampMarker> markers;
    for (auto m : c.markers)
    {
        m.pos += at;
        if (inside(m.pos)) markers.push_back(m);
    }
    std::vector<StampZone> zones;
    for (auto z : c.zones)
    {
        z.min += at;
        z.max += at;
        if (inside(z.min) && inside(z.max)) zones.push_back(std::move(z));
    }
    std::vector<StampDecoration> decs;
    const i32 baseDec = static_cast<i32>(state().meta.decorations.size());
    std::vector<i32> pasteRemap(c.decorations.size(), -1);
    for (size_t i = 0; i < c.decorations.size(); ++i)
    {
        auto d = c.decorations[i];
        if (d.parent < 0)
        {
            d.pos += glm::vec3(at);
            if (!insideF(d.pos, size())) continue;
        }
        pasteRemap[i] = baseDec + static_cast<i32>(decs.size());
        decs.push_back(std::move(d));
    }
    for (auto& d : decs)
        if (d.parent >= 0)
            d.parent = static_cast<size_t>(d.parent) < pasteRemap.size() ? pasteRemap[static_cast<size_t>(d.parent)] : -1;
    std::vector<StampVfx> vfxs;
    for (auto v : c.vfx)
    {
        if (v.parent >= 0)
        {
            const i32 mapped = static_cast<size_t>(v.parent) < pasteRemap.size() ? pasteRemap[static_cast<size_t>(v.parent)] : -1;
            if (mapped < 0) continue;
            v.parent = mapped;
            vfxs.push_back(std::move(v));
        }
        else
        {
            v.pos += glm::vec3(at);
            if (insideF(v.pos, size())) vfxs.push_back(std::move(v));
        }
    }
    if (cells.empty() && markers.empty() && zones.empty() && decs.empty() && vfxs.empty()) return false;
    auto& s = edit("Paste");
    for (const auto& [i, v] : cells) s.body.voxels[i] = v;
    s.meta.markers.insert(s.meta.markers.end(), markers.begin(), markers.end());
    s.meta.zones.insert(s.meta.zones.end(), std::make_move_iterator(zones.begin()), std::make_move_iterator(zones.end()));
    s.meta.decorations.insert(s.meta.decorations.end(), std::make_move_iterator(decs.begin()), std::make_move_iterator(decs.end()));
    s.meta.vfx.insert(s.meta.vfx.end(), std::make_move_iterator(vfxs.begin()), std::make_move_iterator(vfxs.end()));
    return true;
}

bool StampDocument::transformRegion(glm::ivec3 a, glm::ivec3 b, int turns, int mirror)
{
    StampClipboard c = copy(a, b);
    if (c.empty()) return false;
    turns = ((turns % 4) + 4) % 4;
    if (turns == 0 && mirror == 0) return false;
    auto [lo, hi] = ordered(a, b);
    lo = glm::max(lo, glm::ivec3(0));
    hi = glm::min(hi, size() - 1);
    if (turns) c = rotateClipboard(c, turns);
    if (mirror) c = mirrorClipboard(c, mirror == 1);

    StampState next = state();
    auto idx = [&](glm::ivec3 p)
    { return index(p); };
    for (i32 y = lo.y; y <= hi.y; ++y)
        for (i32 z = lo.z; z <= hi.z; ++z)
            for (i32 x = lo.x; x <= hi.x; ++x) next.body.voxels[idx({x, y, z})] = kStampKeepVoxel;
    std::erase_if(next.meta.markers, [&](const StampMarker& m)
    { return glm::all(glm::greaterThanEqual(m.pos, lo)) && glm::all(glm::lessThanEqual(m.pos, hi)); });
    std::erase_if(next.meta.zones, [&](const StampZone& z)
    { return glm::all(glm::greaterThanEqual(z.min, lo)) && glm::all(glm::lessThanEqual(z.max, hi)); });
    std::erase_if(next.meta.decorations, [&](const StampDecoration& d)
    { return inBoxF(d.pos, lo, hi); });
    std::erase_if(next.meta.vfx, [&](const StampVfx& v)
    { return inBoxF(v.pos, lo, hi); });
    for (i32 y = 0; y < c.size.y; ++y)
        for (i32 z = 0; z < c.size.z; ++z)
            for (i32 x = 0; x < c.size.x; ++x)
            {
                const glm::ivec3 p = lo + glm::ivec3(x, y, z);
                if (inside(p)) next.body.voxels[idx(p)] = c.voxels[static_cast<size_t>(x + z * c.size.x + y * c.size.x * c.size.z)];
            }
    for (auto m : c.markers)
    {
        m.pos += lo;
        if (inside(m.pos)) next.meta.markers.push_back(m);
    }
    for (auto z : c.zones)
    {
        z.min += lo;
        z.max += lo;
        if (inside(z.min) && inside(z.max)) next.meta.zones.push_back(std::move(z));
    }
    for (auto d : c.decorations)
    {
        d.pos += glm::vec3(lo);
        if (insideF(d.pos, size())) next.meta.decorations.push_back(std::move(d));
    }
    for (auto v : c.vfx)
    {
        v.pos += glm::vec3(lo);
        if (insideF(v.pos, size())) next.meta.vfx.push_back(std::move(v));
    }
    if (next.body.voxels == state().body.voxels && next.meta.markers.size() == state().meta.markers.size() &&
        next.meta.zones == state().meta.zones &&
        next.meta.decorations.size() == state().meta.decorations.size() && next.meta.vfx.size() == state().meta.vfx.size())
    {
        bool same = true;
        for (size_t i = 0; i < next.meta.markers.size() && same; ++i)
            same = next.meta.markers[i].pos == state().meta.markers[i].pos && next.meta.markers[i].type == state().meta.markers[i].type;
        for (size_t i = 0; i < next.meta.decorations.size() && same; ++i)
            same = next.meta.decorations[i].pos == state().meta.decorations[i].pos && next.meta.decorations[i].yaw == state().meta.decorations[i].yaw;
        for (size_t i = 0; i < next.meta.vfx.size() && same; ++i)
            same = next.meta.vfx[i].pos == state().meta.vfx[i].pos && next.meta.vfx[i].yaw == state().meta.vfx[i].yaw;
        if (same) return false;
    }
    edit(mirror && !turns ? "Mirror region" : "Turn region") = std::move(next);
    return true;
}

StampPick pickStamp(const StampState& s, glm::vec3 o, glm::vec3 d, i32 minLayer, i32 maxLayer)
{
    StampPick out;
    const glm::ivec3 size = s.body.size;
    if (size.x <= 0 || size.y <= 0 || size.z <= 0 || glm::dot(d, d) < 1e-12f) return out;
    d = glm::normalize(d);
    minLayer = std::clamp(minLayer, 0, size.y - 1);
    maxLayer = std::clamp(maxLayer, minLayer, size.y - 1);
    auto solid = [&](glm::ivec3 c)
    {
        if (c.y < minLayer || c.y > maxLayer) return false;
        const Voxel v = s.body.voxels[static_cast<size_t>(c.x + c.z * size.x + c.y * size.x * size.z)];
        return v != kStampKeepVoxel && !v.isEmpty();
    };

    // Clip the ray to the stamp's box.
    float t0 = 0.0f, t1 = 1e30f;
    int enterAxis = -1;
    for (int i = 0; i < 3; ++i)
    {
        const float hiB = static_cast<float>(size[i]);
        if (std::abs(d[i]) < 1e-9f)
        {
            if (o[i] < 0.0f || o[i] > hiB)
            {
                t1 = -1.0f;
                break;
            }
            continue;
        }
        float ta = (0.0f - o[i]) / d[i], tb = (hiB - o[i]) / d[i];
        if (ta > tb) std::swap(ta, tb);
        if (ta > t0)
        {
            t0 = ta;
            enterAxis = i;
        }
        t1 = std::min(t1, tb);
    }
    if (t0 <= t1)
    {
        const glm::vec3 p = o + d * (t0 + 1e-4f);
        glm::ivec3 c = glm::clamp(glm::ivec3(glm::floor(p)), glm::ivec3(0), size - 1);
        glm::ivec3 step(0);
        glm::vec3 tMax(1e30f), tDelta(1e30f);
        for (int i = 0; i < 3; ++i)
        {
            if (d[i] > 0.0f)
            {
                step[i] = 1;
                tMax[i] = t0 + (static_cast<float>(c[i] + 1) - p[i]) / d[i];
                tDelta[i] = 1.0f / d[i];
            }
            else if (d[i] < 0.0f)
            {
                step[i] = -1;
                tMax[i] = t0 + (static_cast<float>(c[i]) - p[i]) / d[i];
                tDelta[i] = -1.0f / d[i];
            }
        }
        glm::ivec3 normal(0, 1, 0);
        if (enterAxis >= 0)
        {
            normal = glm::ivec3(0);
            normal[enterAxis] = d[enterAxis] > 0.0f ? -1 : 1;
        }
        for (int guard = 0; guard < size.x + size.y + size.z + 3; ++guard)
        {
            if (solid(c))
            {
                out.hit = out.voxel = true;
                out.cell = c;
                out.normal = normal;
                return out;
            }
            int axis = 0;
            if (tMax[1] < tMax[axis]) axis = 1;
            if (tMax[2] < tMax[axis]) axis = 2;
            if (tMax[axis] > t1) break;
            c[axis] += step[axis];
            if (c[axis] < 0 || c[axis] >= size[axis]) break;
            tMax[axis] += tDelta[axis];
            normal = glm::ivec3(0);
            normal[axis] = -step[axis];
        }
    }

    // The floor plane of the lowest visible layer.
    if (std::abs(d.y) > 1e-6f)
    {
        const float t = (static_cast<float>(minLayer) - o.y) / d.y;
        if (t > 0.0f)
        {
            const glm::vec3 p = o + d * t;
            const glm::ivec3 c(static_cast<i32>(std::floor(p.x)), minLayer, static_cast<i32>(std::floor(p.z)));
            if (c.x >= 0 && c.z >= 0 && c.x < size.x && c.z < size.z)
            {
                out.hit = true;
                out.cell = c;
                out.normal = {0, d.y < 0.0f ? 1 : -1, 0};
            }
        }
    }
    return out;
}

bool StampDocument::resize(glm::ivec3 newSize, glm::ivec3 shift)
{
    if (glm::any(glm::lessThan(newSize, glm::ivec3(1))) || glm::any(glm::greaterThan(newSize, glm::ivec3(kMaxStampEdge)))) return false;
    if (newSize == size() && shift == glm::ivec3(0)) return false;
    const StampState old = state();
    auto& s = edit("Resize");
    s.body.size = newSize;
    s.meta.size = newSize;
    s.body.voxels.assign(static_cast<size_t>(newSize.x * newSize.y * newSize.z), kStampKeepVoxel);
    auto in = [&](glm::ivec3 p)
    { return glm::all(glm::greaterThanEqual(p, glm::ivec3(0))) && glm::all(glm::lessThan(p, newSize)); };
    for (i32 y = 0; y < old.body.size.y; ++y)
        for (i32 z = 0; z < old.body.size.z; ++z)
            for (i32 x = 0; x < old.body.size.x; ++x)
            {
                const glm::ivec3 p = glm::ivec3(x, y, z) + shift;
                if (in(p))
                    s.body.voxels[static_cast<size_t>(p.x + p.z * newSize.x + p.y * newSize.x * newSize.z)] =
                        old.body.voxels[static_cast<size_t>(x + z * old.body.size.x + y * old.body.size.x * old.body.size.z)];
            }
    s.meta.markers.clear();
    for (auto m : old.meta.markers)
    {
        m.pos += shift;
        if (in(m.pos)) s.meta.markers.push_back(m);
    }
    s.meta.zones.clear();
    for (auto z : old.meta.zones)
    {
        z.min = glm::max(z.min + shift, glm::ivec3(0));
        z.max = glm::min(z.max + shift, newSize - 1);
        if (glm::all(glm::lessThanEqual(z.min, z.max))) s.meta.zones.push_back(std::move(z));
    }
    s.meta.decorations.clear();
    std::vector<i32> decRemap(old.meta.decorations.size(), -1);
    for (size_t i = 0; i < old.meta.decorations.size(); ++i)
    {
        auto d = old.meta.decorations[i];
        if (d.parent < 0)
        {
            d.pos += glm::vec3(shift);
            if (!insideF(d.pos, newSize)) continue;
        }
        decRemap[i] = static_cast<i32>(s.meta.decorations.size());
        s.meta.decorations.push_back(std::move(d));
    }
    for (auto& d : s.meta.decorations)
        if (d.parent >= 0)
            d.parent = static_cast<size_t>(d.parent) < decRemap.size() ? decRemap[static_cast<size_t>(d.parent)] : -1;
    s.meta.vfx.clear();
    for (auto v : old.meta.vfx)
    {
        if (v.parent >= 0)
        {
            const i32 mapped = static_cast<size_t>(v.parent) < decRemap.size() ? decRemap[static_cast<size_t>(v.parent)] : -1;
            if (mapped < 0) continue;
            v.parent = mapped;
            s.meta.vfx.push_back(std::move(v));
        }
        else
        {
            v.pos += glm::vec3(shift);
            if (insideF(v.pos, newSize)) s.meta.vfx.push_back(std::move(v));
        }
    }
    s.meta.anchor = glm::clamp(old.meta.anchor + shift, glm::ivec3(0), newSize - 1);
    if (s.meta.room)
    {
        s.meta.room->doors.clear();
        for (auto d : old.meta.room->doors)
        {
            d.pos += shift;
            if (in(d.pos)) s.meta.room->doors.push_back(d);
        }
    }
    return true;
}

bool StampDocument::setMeta(const StampMeta& meta, u64 mergeKey)
{
    StampMeta m = meta;
    m.size = size();
    auto& s = edit("Edit stamp settings", mergeKey);
    s.meta = std::move(m);
    return true;
}

bool StampDocument::addMarker(const StampMarker& m)
{
    if (!inside(m.pos)) return false;
    edit("Add marker").meta.markers.push_back(m);
    return true;
}

bool StampDocument::removeMarker(size_t i)
{
    if (i >= state().meta.markers.size()) return false;
    auto& s = edit("Remove marker");
    s.meta.markers.erase(s.meta.markers.begin() + static_cast<std::ptrdiff_t>(i));
    return true;
}

bool StampDocument::setMarker(size_t i, const StampMarker& m, u64 mergeKey)
{
    if (i >= state().meta.markers.size() || !inside(m.pos)) return false;
    const auto& cur = state().meta.markers[i];
    if (cur.type == m.type && cur.pos == m.pos && cur.tag == m.tag) return false;
    edit("Edit marker", mergeKey).meta.markers[i] = m;
    return true;
}

bool StampDocument::addZone(const StampZone& z)
{
    StampZone zn = z;
    std::tie(zn.min, zn.max) = ordered(z.min, z.max);
    if (!inside(zn.min) || !inside(zn.max)) return false;
    edit("Add zone").meta.zones.push_back(std::move(zn));
    return true;
}

bool StampDocument::removeZone(size_t i)
{
    if (i >= state().meta.zones.size()) return false;
    auto& s = edit("Remove zone");
    s.meta.zones.erase(s.meta.zones.begin() + static_cast<std::ptrdiff_t>(i));
    return true;
}

bool StampDocument::setZone(size_t i, const StampZone& z, u64 mergeKey)
{
    if (i >= state().meta.zones.size()) return false;
    StampZone zn = z;
    std::tie(zn.min, zn.max) = ordered(z.min, z.max);
    if (!inside(zn.min) || !inside(zn.max)) return false;
    if (state().meta.zones[i] == zn) return false;
    edit("Edit zone", mergeKey).meta.zones[i] = std::move(zn);
    return true;
}

bool StampDocument::addDecoration(const StampDecoration& d)
{
    if (d.model.empty() || d.scale <= 0.0f) return false;
    if (d.parent >= static_cast<i32>(state().meta.decorations.size())) return false;
    if (d.parent < 0 && !insideF(d.pos, size())) return false;
    edit("Add decoration").meta.decorations.push_back(d);
    return true;
}

bool StampDocument::removeDecoration(size_t i)
{
    const auto& cur = state().meta.decorations;
    if (i >= cur.size()) return false;
    // Collect `i` and all of its descendants so deleting a parent removes its whole subtree cleanly.
    std::vector<bool> drop(cur.size(), false);
    drop[i] = true;
    bool progress = true;
    while (progress)
    {
        progress = false;
        for (size_t k = 0; k < cur.size(); ++k)
            if (!drop[k] && cur[k].parent >= 0 && static_cast<size_t>(cur[k].parent) < cur.size() && drop[static_cast<size_t>(cur[k].parent)])
            {
                drop[k] = true;
                progress = true;
            }
    }
    std::vector<i32> remap(cur.size(), -1);
    i32 nextIdx = 0;
    for (size_t k = 0; k < cur.size(); ++k)
        if (!drop[k]) remap[k] = nextIdx++;

    auto& s = edit("Remove decoration");
    std::vector<StampDecoration> kept;
    kept.reserve(static_cast<size_t>(nextIdx));
    for (size_t k = 0; k < cur.size(); ++k)
    {
        if (drop[k]) continue;
        StampDecoration d = cur[k];
        if (d.parent >= 0) d.parent = remap[static_cast<size_t>(d.parent)];
        kept.push_back(std::move(d));
    }
    s.meta.decorations = std::move(kept);
    std::erase_if(s.meta.vfx, [&](StampVfx& v)
    {
        if (v.parent < 0) return false;
        if (static_cast<size_t>(v.parent) >= remap.size() || remap[static_cast<size_t>(v.parent)] < 0) return true;
        v.parent = remap[static_cast<size_t>(v.parent)];
        return false;
    });
    return true;
}

bool StampDocument::setDecoration(size_t i, const StampDecoration& d, u64 mergeKey)
{
    if (i >= state().meta.decorations.size() || d.model.empty() || d.scale <= 0.0f) return false;
    if (d.parent < 0 && !insideF(d.pos, size())) return false;
    edit("Edit decoration", mergeKey).meta.decorations[i] = d;
    return true;
}

bool StampDocument::reparentDecoration(size_t i, i32 newParent)
{
    const auto& cur = state().meta.decorations;
    if (i >= cur.size()) return false;
    if (newParent >= static_cast<i32>(cur.size())) return false;
    if (newParent < 0) newParent = -1;
    if (cur[i].parent == newParent) return false;
    // Refuse cycles: walk up from newParent and reject if we hit `i`.
    for (i32 p = newParent, guard = 0; p >= 0 && guard < static_cast<i32>(cur.size()) + 1; ++guard)
    {
        if (p == static_cast<i32>(i)) return false;
        p = static_cast<size_t>(p) < cur.size() ? cur[static_cast<size_t>(p)].parent : -1;
    }
    const auto mats = evaluateDecorations(cur);
    const glm::mat4 parentMat = newParent >= 0 ? mats[static_cast<size_t>(newParent)] : glm::mat4(1.0f);
    const glm::mat4 newLocal = glm::inverse(parentMat) * mats[i];
    StampDecoration updated = cur[i];
    updated.parent = newParent;
    decomposeDecorationMatrix(newLocal, updated.pos, updated.yaw, updated.pitch, updated.roll, updated.scale);
    edit("Reparent decoration").meta.decorations[i] = std::move(updated);
    return true;
}

int StampDocument::duplicateDecoration(size_t i)
{
    const auto& cur = state().meta.decorations;
    if (i >= cur.size()) return -1;
    std::vector<size_t> subtree = {i};
    for (size_t head = 0; head < subtree.size(); ++head)
    {
        const i32 p = static_cast<i32>(subtree[head]);
        for (size_t k = 0; k < cur.size(); ++k)
            if (cur[k].parent == p) subtree.push_back(k);
    }
    auto& s = edit("Duplicate decoration");
    const i32 base = static_cast<i32>(s.meta.decorations.size());
    std::unordered_map<size_t, i32> remap;
    for (size_t n = 0; n < subtree.size(); ++n) remap[subtree[n]] = base + static_cast<i32>(n);
    for (size_t n = 0; n < subtree.size(); ++n)
    {
        StampDecoration copy = cur[subtree[n]];
        if (n == 0)
        {
            copy.pos.x += 0.5f;
            if (copy.parent < 0) copy.pos.x = std::min(static_cast<float>(size().x), copy.pos.x);
        }
        else copy.parent = remap[static_cast<size_t>(copy.parent)];
        s.meta.decorations.push_back(std::move(copy));
    }
    const auto oldVfx = s.meta.vfx;
    for (const auto& v : oldVfx)
        if (v.parent >= 0 && remap.contains(static_cast<size_t>(v.parent)))
        {
            StampVfx vc = v;
            vc.parent = remap[static_cast<size_t>(v.parent)];
            s.meta.vfx.push_back(std::move(vc));
        }
    return base;
}

bool StampDocument::addVfx(const StampVfx& v)
{
    if (v.effect.empty() || v.radius <= 0.0f) return false;
    if (v.parent >= static_cast<i32>(state().meta.decorations.size())) return false;
    if (v.parent < 0 && !insideF(v.pos, size())) return false;
    edit("Add VFX").meta.vfx.push_back(v);
    return true;
}

bool StampDocument::removeVfx(size_t i)
{
    if (i >= state().meta.vfx.size()) return false;
    auto& s = edit("Remove VFX");
    s.meta.vfx.erase(s.meta.vfx.begin() + static_cast<std::ptrdiff_t>(i));
    return true;
}

bool StampDocument::setVfx(size_t i, const StampVfx& v, u64 mergeKey)
{
    if (i >= state().meta.vfx.size() || v.effect.empty() || v.radius <= 0.0f) return false;
    if (v.parent < 0 && !insideF(v.pos, size())) return false;
    edit("Edit VFX", mergeKey).meta.vfx[i] = v;
    return true;
}

bool StampDocument::reparentVfx(size_t i, i32 newParent)
{
    const auto& vfxs = state().meta.vfx;
    const auto& decs = state().meta.decorations;
    if (i >= vfxs.size() || newParent >= static_cast<i32>(decs.size())) return false;
    if (newParent < 0) newParent = -1;
    if (vfxs[i].parent == newParent) return false;
    const auto mats = evaluateDecorations(decs);
    const glm::mat4 oldWorld = evaluateStampVfx(vfxs[i], mats);
    const glm::mat4 parentMat = newParent >= 0 ? mats[static_cast<size_t>(newParent)] : glm::mat4(1.0f);
    const glm::mat4 newLocal = glm::inverse(parentMat) * oldWorld;
    StampVfx updated = vfxs[i];
    updated.parent = newParent;
    float dummyPitch = 0.0f, dummyRoll = 0.0f, dummyScale = 1.0f;
    decomposeDecorationMatrix(newLocal, updated.pos, updated.yaw, dummyPitch, dummyRoll, dummyScale);
    edit("Reparent VFX").meta.vfx[i] = std::move(updated);
    return true;
}

std::vector<StampIssue> StampDocument::validate() const
{
    std::vector<StampIssue> issues;
    const auto& s = state();
    const glm::ivec3 sz = size();
    size_t voxelIssues = 0;
    for (i32 y = 0; y < sz.y; ++y)
        for (i32 z = 0; z < sz.z; ++z)
            for (i32 x = 0; x < sz.x; ++x)
            {
                const Voxel v = at({x, y, z});
                if (v == kStampKeepVoxel || v.isEmpty()) continue;
                std::string problem;
                const MaterialId id = v.material();
                if (id == 0 || id >= m_blocks->size()) problem = std::format("unknown material {}", id);
                else if (static_cast<u8>(v.shape()) > static_cast<u8>(VoxelShape::OuterCorner)) problem = "unknown shape";
                else
                {
                    const auto& def = m_blocks->def(id);
                    if (v.shape() == VoxelShape::Partial && !def.allowPartial) problem = def.name + " does not allow partial shapes";
                    if (isRampShape(v.shape()) && !def.allowRamp) problem = def.name + " does not allow ramp shapes";
                }
                if (!problem.empty() && ++voxelIssues <= 50) issues.push_back({problem, glm::ivec3(x, y, z)});
            }
    if (voxelIssues > 50) issues.push_back({std::format("... and {} more voxel problems", voxelIssues - 50), std::nullopt});
    // Water must be held in: a side or the cell below that is open (air, keep, or past the
    // stamp's edge) lets it spill once anything near it changes in game (docs/WATER.md).
    size_t waterIssues = 0;
    for (i32 y = 0; y < sz.y; ++y)
        for (i32 z = 0; z < sz.z; ++z)
            for (i32 x = 0; x < sz.x; ++x)
            {
                const Voxel v = at({x, y, z});
                if (v == kStampKeepVoxel || v.isEmpty() || v.material() >= m_blocks->size() || !m_blocks->liquid(v)) continue;
                static constexpr glm::ivec3 kAround[5] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}};
                for (const auto& d : kAround)
                {
                    const glm::ivec3 n{x + d.x, y + d.y, z + d.z};
                    const Voxel nv = inside(n) ? at(n) : kStampKeepVoxel;
                    const bool open = nv == kStampKeepVoxel || nv.isEmpty() || (nv.material() < m_blocks->size() && m_blocks->def(nv.material()).replaceable && !m_blocks->solid(nv.material()) && !m_blocks->liquid(nv));
                    if (!open) continue;
                    if (++waterIssues <= 20)
                    {
                        const std::string& name = m_blocks->def(v.material()).name;
                        issues.push_back({inside(n) ? name + " is open to the side or below: it will spill in game" : name + " touches the stamp's edge: it will spill into the terrain", glm::ivec3(x, y, z)});
                    }
                    break;
                }
            }
    if (waterIssues > 20) issues.push_back({std::format("... and {} more cells of water that can spill", waterIssues - 20), std::nullopt});
    if (!inside(s.meta.anchor)) issues.push_back({"the anchor is outside the stamp", s.meta.anchor});
    for (const auto& m : s.meta.markers)
        if (!inside(m.pos)) issues.push_back({std::format("{} marker is outside the stamp", markerTypeName(m.type)), m.pos});
    for (const auto& z : s.meta.zones)
    {
        if (!inside(z.min) || !inside(z.max) || glm::any(glm::greaterThan(z.min, z.max)))
            issues.push_back({std::format("{} zone is outside the stamp", stampZoneTypeName(z.type)), z.min});
        if (z.type == StampZoneType::DungeonEntry && z.tag.empty())
            issues.push_back({"dungeon_entry zone needs a dungeon id tag", z.min});
        if (z.type == StampZoneType::Trigger && z.tag.empty())
            issues.push_back({"trigger zone needs a non-empty tag", z.min});
        if (z.type == StampZoneType::NoAggro && z.tag.empty())
            issues.push_back({"no_aggro zone needs a non-empty tag", z.min});
    }
    if (s.meta.isDungeonRoom() && s.meta.room && s.meta.room->role == "entrance" &&
        std::none_of(s.meta.zones.begin(), s.meta.zones.end(), [](const StampZone& z)
    { return z.type == StampZoneType::DungeonExit; }))
        issues.push_back({"entrance dungeon room needs a dungeon_exit zone", std::nullopt});
    const auto decMats = evaluateDecorations(s.meta.decorations);
    for (size_t i = 0; i < s.meta.decorations.size(); ++i)
    {
        const auto& d = s.meta.decorations[i];
        const glm::vec3 wp = glm::vec3(decMats[i][3]);
        if (d.model.empty()) issues.push_back({"decoration has no model", glm::ivec3(glm::floor(wp))});
        if (!insideF(wp, sz)) issues.push_back({std::format("decoration '{}' is outside the stamp", d.model), glm::ivec3(glm::floor(wp))});
        for (size_t ci = 0; ci < d.colliders.size(); ++ci)
        {
            const auto& c = d.colliders[ci];
            const bool bad = (c.type == CollisionShapeType::Box && (c.size.x <= 0.0f || c.size.y <= 0.0f || c.size.z <= 0.0f)) ||
                (c.type == CollisionShapeType::Sphere && c.radius <= 0.0f) ||
                ((c.type == CollisionShapeType::Cylinder || c.type == CollisionShapeType::Capsule) && (c.radius <= 0.0f || c.height <= 0.0f));
            if (bad)
                issues.push_back({std::format("decoration '{}' collider #{} has non-positive dimensions", d.model, ci), glm::ivec3(glm::floor(wp))});
        }
    }
    for (const auto& v : s.meta.vfx)
    {
        const glm::vec3 wp = glm::vec3(evaluateStampVfx(v, decMats)[3]);
        if (v.effect.empty()) issues.push_back({"VFX emitter has no effect", glm::ivec3(glm::floor(wp))});
        if (!insideF(wp, sz)) issues.push_back({std::format("VFX '{}' is outside the stamp", v.effect), glm::ivec3(glm::floor(wp))});
    }
    if (issues.empty())
    {
        // Whatever else the game checks (blocks, rooms and doors, JSON) by loading the saved form.
        const auto saved = save();
        if (!saved.error.empty()) issues.push_back({saved.error, std::nullopt});
        else if (!saved.binary())
        {
            auto loaded = loadStamp(saved.json, *m_blocks);
            if (!loaded.stamp) issues.push_back({loaded.error, std::nullopt});
        }
        else if (auto meta = parseStampMeta(saved.json); !meta.meta) issues.push_back({meta.error, std::nullopt});
    }
    return issues;
}

} // namespace bq::edit
