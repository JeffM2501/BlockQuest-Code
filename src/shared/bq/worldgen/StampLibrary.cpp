#include "bq/worldgen/StampLibrary.h"

#include "bq/core/BinaryIO.h"
#include "bq/core/Hash.h"
#include "bq/core/Log.h"
#include "bq/vfs/Vfs.h"
#include "bq/world/BlockRegistry.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <map>

namespace bq
{

namespace
{

std::optional<VoxelShape> shapeFromString(std::string_view s)
{
    if (s == "full") return VoxelShape::Full;
    if (s == "partial") return VoxelShape::Partial;
    if (s == "ramp") return VoxelShape::Ramp;
    if (s == "inner") return VoxelShape::InnerCorner;
    if (s == "outer") return VoxelShape::OuterCorner;
    return std::nullopt;
}

std::optional<Orientation> orientFromString(std::string_view s)
{
    if (s == "N") return Orientation::North;
    if (s == "E") return Orientation::East;
    if (s == "S") return Orientation::South;
    if (s == "W") return Orientation::West;
    return std::nullopt;
}

// Returns an error string, or empty on success.
std::string parsePaletteEntry(const nlohmann::json& e, const BlockRegistry& blocks, Voxel& out)
{
    if (e.is_string())
    {
        const auto name = e.get<std::string>();
        if (name == "air")
        {
            out = Voxel::air();
            return {};
        }
        if (name == "keep")
        {
            out = kStampKeepVoxel;
            return {};
        }
        auto id = blocks.find(name);
        if (!id) return "unknown block '" + name + "'";
        out = Voxel::make(*id);
        return {};
    }
    if (!e.is_object()) return "palette entry must be a block name or an object";
    const auto name = e.value("block", std::string());
    auto id = blocks.find(name);
    if (!id) return "unknown block '" + name + "'";
    auto shape = shapeFromString(e.value("shape", std::string("full")));
    if (!shape) return "shape must be full, partial, ramp, inner or outer";
    const int height = e.value("height", 4);
    if (height < 1 || height > 4) return "height must be 1..4 (quarters)";
    auto orient = orientFromString(e.value("orient", std::string("N")));
    if (!orient) return "orient must be N, E, S or W";
    const auto& def = blocks.def(*id);
    if (*shape == VoxelShape::Partial && !def.allowPartial) return name + " does not allow partial shapes";
    if ((*shape == VoxelShape::Ramp || *shape == VoxelShape::InnerCorner || *shape == VoxelShape::OuterCorner) &&
        !def.allowRamp)
        return name + " does not allow ramp shapes";
    out = Voxel::make(*id, *shape, static_cast<HeightLevel>(height - 1), *orient);
    return {};
}

} // namespace

StampCookResult cookStampLayers(std::string_view jsonText, const StampMeta& meta, const BlockRegistry& blocks)
{
    StampCookResult res;
    auto j = nlohmann::json::parse(jsonText, nullptr, false);
    if (j.is_discarded())
    {
        res.error = meta.id + ": invalid JSON";
        return res;
    }
    if (!j.contains("palette") || !j["palette"].is_object())
    {
        res.error = meta.id + ": missing 'palette' object";
        return res;
    }
    if (!j.contains("layers") || !j["layers"].is_array())
    {
        res.error = meta.id + ": missing 'layers' array";
        return res;
    }

    std::map<char, Voxel> palette;
    palette[' '] = kStampKeepVoxel;
    for (const auto& [key, value] : j["palette"].items())
    {
        if (key.size() != 1)
        {
            res.error = meta.id + ": palette keys must be single characters";
            return res;
        }
        Voxel v;
        if (auto err = parsePaletteEntry(value, blocks, v); !err.empty())
        {
            res.error = meta.id + ": palette '" + key + "': " + err;
            return res;
        }
        palette[key[0]] = v;
    }

    const auto& layers = j["layers"];
    if (static_cast<i32>(layers.size()) != meta.size.y)
    {
        res.error = meta.id + ": expected " + std::to_string(meta.size.y) + " layers (size.y), got " + std::to_string(layers.size());
        return res;
    }
    StampBody body;
    body.size = meta.size;
    body.voxels.assign(static_cast<size_t>(meta.size.x * meta.size.y * meta.size.z), kStampKeepVoxel);
    for (i32 y = 0; y < meta.size.y; ++y)
    {
        const auto& rows = layers[static_cast<size_t>(y)];
        if (!rows.is_array() || static_cast<i32>(rows.size()) != meta.size.z)
        {
            res.error = meta.id + ": layer " + std::to_string(y) + " needs " + std::to_string(meta.size.z) + " rows (size.z)";
            return res;
        }
        for (i32 z = 0; z < meta.size.z; ++z)
        {
            const auto& rowJ = rows[static_cast<size_t>(z)];
            if (!rowJ.is_string())
            {
                res.error = meta.id + ": rows must be strings";
                return res;
            }
            const auto row = rowJ.get<std::string>();
            if (static_cast<i32>(row.size()) != meta.size.x)
            {
                res.error = meta.id + ": layer " + std::to_string(y) + " row " + std::to_string(z) + " has " +
                    std::to_string(row.size()) + " chars, expected " + std::to_string(meta.size.x) + " (size.x)";
                return res;
            }
            for (i32 x = 0; x < meta.size.x; ++x)
            {
                auto it = palette.find(row[static_cast<size_t>(x)]);
                if (it == palette.end())
                {
                    res.error = meta.id + ": layer " + std::to_string(y) + " row " + std::to_string(z) + ": character '" +
                        row[static_cast<size_t>(x)] + "' is not in the palette";
                    return res;
                }
                body.voxels[static_cast<size_t>(x + z * meta.size.x + y * meta.size.x * meta.size.z)] = it->second;
            }
        }
    }
    res.body = std::move(body);
    return res;
}

std::string cookedStampPath(std::string_view id) { return "assets:/cooked/stamps/" + std::string(id) + ".bqstamp"; }

// Cooked cache: "BQCS" u64 fnv1a64(stamp JSON) followed by a .bqstamp body.
std::vector<u8> encodeCookedStamp(std::string_view jsonText, const StampBody& body)
{
    std::vector<u8> out;
    BinaryWriter w(out);
    w.magic("BQCS");
    w.u64v(fnv1a64(jsonText));
    w.bytes(body.serialize());
    return out;
}

bool stampFromCookedCache(std::span<const u8> data, std::string_view jsonText, glm::ivec3 size, StampBody& out)
{
    BinaryReader r(data);
    if (!r.expectMagic("BQCS") || r.u64v() != fnv1a64(jsonText) || !r.ok()) return false; // stale: cook from JSON
    auto body = StampBody::deserialize(data.subspan(r.position()));
    if (!body || body->size != size) return false;
    out = std::move(*body);
    return true;
}

StampLoadResult loadStamp(std::string_view jsonText, const BlockRegistry& blocks, const vfs::Vfs* vfs,
    std::string_view jsonVirtualPath)
{
    StampLoadResult res;
    auto meta = parseStampMeta(jsonText);
    if (!meta.meta)
    {
        res.error = meta.error;
        return res;
    }

    CookedStamp stamp;
    stamp.meta = std::move(*meta.meta);
    auto j = nlohmann::json::parse(jsonText, nullptr, false);
    const std::string bodyFile = j.value("body_file", std::string());
    if (!bodyFile.empty())
    {
        if (!vfs)
        {
            res.error = stamp.meta.id + ": body_file needs a VFS";
            return res;
        }
        const std::string_view dir = jsonVirtualPath.substr(0, jsonVirtualPath.rfind('/') + 1);
        auto bytes = vfs->read(std::string(dir) + bodyFile);
        if (!bytes)
        {
            res.error = stamp.meta.id + ": missing body_file " + bodyFile;
            return res;
        }
        auto body = StampBody::deserialize(*bytes);
        if (!body || body->size != stamp.meta.size)
        {
            res.error = stamp.meta.id + ": bad or mismatched body_file";
            return res;
        }
        stamp.body = std::move(*body);
    }
    else
    {
        // Release packs carry the body already cooked from this exact JSON (the asset cooker).
        bool fromCache = false;
        if (vfs)
            if (auto pre = vfs->read(cookedStampPath(stamp.meta.id))) fromCache = stampFromCookedCache(*pre, jsonText, stamp.meta.size, stamp.body);
        if (!fromCache)
        {
            auto cooked = cookStampLayers(jsonText, stamp.meta, blocks);
            if (!cooked.body)
            {
                res.error = cooked.error;
                return res;
            }
            stamp.body = std::move(*cooked.body);
        }
    }

    if (!stamp.meta.blend.foundationBlock.empty())
    {
        auto id = blocks.find(stamp.meta.blend.foundationBlock);
        if (!id)
        {
            res.error = stamp.meta.id + ": unknown foundation_block";
            return res;
        }
        stamp.foundationId = *id;
    }
    for (const auto& m : stamp.meta.markers)
        for (int a = 0; a < 3; ++a)
            if (m.pos[a] < 0 || m.pos[a] >= stamp.meta.size[a])
            {
                res.error = stamp.meta.id + ": marker outside the stamp bounds";
                return res;
            }
    for (const auto& z : stamp.meta.zones)
        for (int a = 0; a < 3; ++a)
            if (z.min[a] < 0 || z.max[a] >= stamp.meta.size[a] || z.min[a] > z.max[a])
            {
                res.error = stamp.meta.id + ": zone outside the stamp bounds";
                return res;
            }
    res.stamp = std::move(stamp);
    return res;
}

bool StampLibrary::load(const vfs::Vfs& vfs, const BlockRegistry& blocks, std::string* error)
{
    m_stamps.clear();
    for (const auto& path : vfs.list("assets:/stamps"))
    {
        if (!path.ends_with(".stamp.json")) continue;
        auto text = vfs.readText(path);
        auto res = loadStamp(text.value_or(""), blocks, &vfs, path);
        if (!res.stamp)
        {
            if (error) *error = path + ": " + res.error;
            return false;
        }
        m_stamps.push_back(std::move(*res.stamp));
    }
    BQ_LOG_INFO("stamps", "loaded {} stamps", m_stamps.size());
    return true;
}

const CookedStamp* StampLibrary::find(std::string_view id) const
{
    for (const auto& s : m_stamps)
        if (s.meta.id == id) return &s;
    return nullptr;
}

i32 StampLibrary::maxReach() const
{
    i32 reach = 0;
    for (const auto& s : m_stamps)
    {
        if (!s.meta.isStandalonePoi()) continue; // dungeon rooms and town parts: never placed alone
        // Rotations swap x/z, so use the larger of the two; half-diagonal is conservative.
        const i32 half = (std::max(s.meta.size.x, s.meta.size.z) + 1) / 2 + 1;
        reach = std::max(reach, half + s.meta.blend.levelingRadius);
    }
    return reach;
}

} // namespace bq
