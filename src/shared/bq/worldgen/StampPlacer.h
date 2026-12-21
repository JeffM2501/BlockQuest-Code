#pragma once
// Deterministic POI placement. The world is split into square placement regions; each region
// holds at most one POI, chosen and positioned purely from hash(seed, region). Every POI's footprint
// plus its leveling band stays inside the region's inner area, so POIs never overlap and the
// result does not depend on which chunk asks first. See docs/STAMPS.md.
#include "bq/worldgen/StampLibrary.h"
#include "bq/worldgen/TerrainShaper.h"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

namespace bq
{

class TownPlanner;
struct TownMound;

struct WorldMarker
{
    StampMarkerType type;
    glm::ivec3 pos; // world voxel coordinates
    std::string tag;
};

struct WorldZone
{
    StampZoneType type = StampZoneType::Custom;
    glm::ivec3 min{0}; // inclusive world voxel coordinates
    glm::ivec3 max{0}; // inclusive world voxel coordinates
    std::string tag;
    // NoAggro zone options (ignored for other zone types).
    bool enabled = true;
    bool noAggro = true;
    bool nonAttackable = false;
    bool immobile = false;
    // DungeonEntry zone options (ignored for other zone types).
    std::vector<std::string> themeTags;
    bool singleUse = false;

    bool contains(const glm::vec3& pos, float margin = 0.0f) const
    {
        return pos.x >= static_cast<float>(min.x) - margin && pos.x < static_cast<float>(max.x + 1) + margin &&
            pos.y >= static_cast<float>(min.y) - 0.25f - margin && pos.y < static_cast<float>(max.y + 1) + margin &&
            pos.z >= static_cast<float>(min.z) - margin && pos.z < static_cast<float>(max.z + 1) + margin;
    }
    glm::vec3 centre() const { return (glm::vec3(min) + glm::vec3(max + 1)) * 0.5f; }
};

struct WorldDecoration
{
    std::string model;
    glm::mat4 worldMatrix{1.0f}; // full hierarchical world TRS matrix (including stamp rotation)
    glm::vec3 pos{0.0f};         // world metres (worldMatrix[3])
    float yaw = 0.0f;            // degrees clockwise from -Z
    float scale = 1.0f;
    u32 tint = 0xFFFFFFFFu;
    std::string vfx;
    std::string vfxSocket;
    glm::vec3 vfxOffset{0.0f};   // decoration-local metres
    std::optional<StampLight> light;
    std::vector<DecorationCollider> colliders;
};

struct WorldVfx
{
    std::string effect;
    glm::vec3 pos{0.0f};      // world metres
    float yaw = 0.0f;         // degrees clockwise from -Z
    u32 tint = 0xFFFFFFFFu;
    float radius = 1.0f;
};

struct PlacedStamp
{
    const CookedStamp* stamp = nullptr;
    i32 regionX = 0, regionZ = 0;
    int rotation = 0;           // clockwise quarter turns
    i32 minX = 0, minZ = 0;     // world x/z of the rotated footprint's min corner
    i32 sizeX = 0, sizeZ = 0;   // rotated footprint size
    i32 groundY = 0;            // terrain surface height under the stamp (top solid cell = groundY - 1)
    bool level = true;          // false: an underground town part (no leveling, no foundation skirt)
    u64 key = 0;                // unique POI id; 0 = derived from the region (ordinary POIs)

    u64 poiKey() const { return key != 0 ? key : (static_cast<u64>(static_cast<u32>(regionX)) << 32) | static_cast<u32>(regionZ); }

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
    std::vector<WorldZone> zones() const;
    std::vector<WorldDecoration> decorations() const;
    std::vector<WorldVfx> vfx() const;
    // A local stamp voxel position in world coordinates (rotated and translated).
    glm::ivec3 toWorld(const glm::ivec3& local) const;
    // A continuous stamp-local position (metres) in world coordinates (rotated and translated).
    glm::vec3 toWorldF(const glm::vec3& local) const;
    // Stamp-local space -> world space 4x4 transform (rotation + translation).
    glm::mat4 worldMatrix() const;
};

class StampPlacer
{
public:
    StampPlacer(u64 seed, const TerrainShaper& shaper, const StampLibrary& library);
    ~StampPlacer();

    i32 regionSize() const { return m_regionSize; }
    i32 regionOf(i32 w) const { return floorDiv(w, m_regionSize); }
    const StampLibrary& library() const { return m_library; }
    const std::vector<PlacedStamp>& uniquePlacements() const { return m_uniquePlacements; }

    // The POI in a region, if any (ordinary POIs only; towns cover whole regions). Cached and
    // thread-safe.
    std::optional<PlacedStamp> placementInRegion(i32 rx, i32 rz) const;
    // All POIs whose footprint + leveling band may touch the given world rectangle (inclusive):
    // ordinary POIs by region (z, then x), then the parts of every town touching it.
    std::vector<PlacedStamp> placementsTouching(i32 minX, i32 minZ, i32 maxX, i32 maxZ) const;
    // Town roads and plazas touching the rectangle (docs/TOWNS.md).
    std::vector<struct TownRoad> roadsTouching(i32 minX, i32 minZ, i32 maxX, i32 maxZ) const;
    // Town hills (ctx.mound) whose reach touches the rectangle.
    std::vector<TownMound> moundsTouching(i32 minX, i32 minZ, i32 maxX, i32 maxZ) const;
    const TownPlanner& towns() const { return *m_towns; }

private:
    std::optional<PlacedStamp> compute(i32 rx, i32 rz) const;
    std::optional<PlacedStamp> rawPlacement(i32 rx, i32 rz) const;
    std::optional<PlacedStamp> resolve(i32 rx, i32 rz) const;
    void initConstraints();
    void placeUniqueStamps();
    std::optional<PlacedStamp> tryPlaceStampInRegion(const CookedStamp& chosen, i32 rx, i32 rz, u64 h) const;
    float relevantCheckDistance(const CookedStamp& s) const;
    bool hasHigherPriority(const PlacedStamp& a, const PlacedStamp& b) const;

    u64 m_seed;
    const TerrainShaper& m_shaper;
    const StampLibrary& m_library;
    i32 m_regionSize;
    i32 m_margin;
    bool m_hasDistanceConstraints = false;
    float m_maxAnyMinDistance = 0.0f;
    std::unordered_map<std::string, float> m_maxIncomingTagDistance;
    std::vector<PlacedStamp> m_uniquePlacements;
    std::unordered_map<u64, PlacedStamp> m_uniqueByRegion;
    mutable std::mutex m_mutex;
    mutable std::unordered_map<u64, std::optional<PlacedStamp>> m_rawCache;
    mutable std::unordered_map<u64, std::optional<PlacedStamp>> m_cache;
    std::unique_ptr<TownPlanner> m_towns;
};

// Terrain height at a column after POI leveling: each placement whose band reaches it pulls the
// natural height `h` toward its ground. Inside a footprint the ground is exact; where several bands
// overlap (town parts) they blend by weight. Sets *noRamps when a stamp without ramps reaches it.
float levelHeight(float h, const std::vector<PlacedStamp>& placements, i32 x, i32 z, bool* noRamps = nullptr);

// A hill a town script asks for (ctx.mound, docs/TOWNS.md): the ground over the rectangle rises to
// at least `top`, and falls away beyond it at about `slope` metres per metre (steepening, with a
// little noise). It only ever adds ground. With an open side, the hill is cut away in front of that
// side (flaring out), so a gate built into it keeps its face clear; with a `floor`, the cut holds an
// approach: 2 m level with the floor, then a ramp down to the land (1 in 3, narrowing).
struct TownMound
{
    i32 x1 = 0, z1 = 0, x2 = 0, z2 = 0; // inclusive
    float top = 0.0f;
    float slope = 0.8f;
    int open = -1;                      // 0 N (-z), 1 E (+x), 2 S (+z), 3 W (-x); -1 none
    std::optional<float> floor;         // the approach's height in front of the open side
    u64 seed = 0;
    // How far beyond the rectangle the hill can reach (its slope has fallen 48 m by then).
    i32 reach() const;
    // The hill's height at a column centre (no noise inside the rectangle).
    float heightAt(float x, float z) const;
    // Is the column in front of the open side (inside the cut)? Sets *approach to the approach's
    // height there (-inf without a floor).
    bool cuts(float x, float z, float* approach = nullptr) const;
};

// The land with the hills over it: the natural height `h` (after levelling) raised to the highest
// mound, blended softly, except inside any mound's cut.
float applyMounds(float h, const std::vector<TownMound>& mounds, i32 x, i32 z);

} // namespace bq
