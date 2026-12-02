#pragma once
// Deterministic POI placement. The world is split into square placement regions; each region
// holds at most one POI, chosen and positioned purely from hash(seed, region). Every POI's footprint
// plus its leveling band stays inside the region's inner area, so POIs never overlap and the
// result does not depend on which chunk asks first. See docs/STAMPS.md.
#include "bq/worldgen/StampLibrary.h"
#include "bq/worldgen/TerrainShaper.h"

#include <glm/vec3.hpp>

#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

namespace bq
{

struct WorldMarker
{
    StampMarkerType type;
    glm::ivec3 pos; // world voxel coordinates
    std::string tag;
};

struct PlacedStamp
{
    const CookedStamp* stamp = nullptr;
    i32 regionX = 0, regionZ = 0;
    int rotation = 0;           // clockwise quarter turns
    i32 minX = 0, minZ = 0;     // world x/z of the rotated footprint's min corner
    i32 sizeX = 0, sizeZ = 0;   // rotated footprint size
    i32 groundY = 0;            // terrain surface height under the stamp (top solid cell = groundY - 1)

    i32 baseY() const { return groundY - stamp->meta.anchor.y; } // world y of stamp layer 0
    i32 levelingRadius() const { return stamp->meta.blend.levelingRadius; }

    // Stamp voxel at a world position (rotated); kStampKeepVoxel outside the stamp.
    Voxel voxelAt(i32 wx, i32 wy, i32 wz) const;
    // Distance (metres) from a world x/z point to the footprint rectangle; 0 inside.
    float distanceToFootprint(float x, float z) const;
    // Terrain blend weight at a column centre: 1 inside the footprint, smoothstep to 0 across the
    // leveling band.
    float blendWeight(i32 x, i32 z) const;
    std::vector<WorldMarker> markers() const;
    // A local stamp voxel position in world coordinates (rotated and translated).
    glm::ivec3 toWorld(const glm::ivec3& local) const;
};

class StampPlacer
{
public:
    StampPlacer(u64 seed, const TerrainShaper& shaper, const StampLibrary& library);

    i32 regionSize() const { return m_regionSize; }
    i32 regionOf(i32 w) const { return floorDiv(w, m_regionSize); }

    // The POI in a region, if any. Cached and thread-safe.
    std::optional<PlacedStamp> placementInRegion(i32 rx, i32 rz) const;
    // All POIs whose footprint + leveling band may touch the given world rectangle (inclusive).
    std::vector<PlacedStamp> placementsTouching(i32 minX, i32 minZ, i32 maxX, i32 maxZ) const;

private:
    std::optional<PlacedStamp> compute(i32 rx, i32 rz) const;

    u64 m_seed;
    const TerrainShaper& m_shaper;
    const StampLibrary& m_library;
    i32 m_regionSize;
    i32 m_margin;
    mutable std::mutex m_mutex;
    mutable std::unordered_map<u64, std::optional<PlacedStamp>> m_cache;
};

} // namespace bq
