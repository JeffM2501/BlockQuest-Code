#pragma once
// Roads between towns and out to points of interest (docs/WORLDGEN.md#roads). Pure and deterministic
// like the rest of generation: which places a road links, and where it runs, follow from the seed,
// the content and the terrain alone, so any column can ask which roads cross it, in any order.
//
// - Each town is linked to its `town_links` nearest towns within `town_reach`. The road runs between
//   the two towns' "gates": the ends of their own roads that point most towards each other.
// - Each POI whose stamp type is in `poi_types` gets a spur from its side to the nearest point of a
//   town-to-town road, or to a town's gate, within `poi_reach`.
// - A route is an A* search over a coarse grid of the natural terrain, inside a window around its
//   two ends: slopes cost more, POIs, town parts and lakes are blocked, a stream costs a crossing,
//   and town roads are cheap (so a road through another town follows its streets). The cell path
//   is smoothed and given a height profile: the POI-levelled land, averaged and held to `max_grade`.
// - Where it crosses a stream at least `bridge_min_width` wide, the road gets a bridge: a straight
//   deck along x or z over the water and its banks, `clearance` blocks above the water, with rails
//   and piers. Narrower streams are forded.
// Roads are cached once computed (shared, thread-safe: columns are generated on worker threads).
#include "bq/worldgen/StampPlacer.h"
#include "bq/worldgen/TerrainShaper.h"
#include "bq/worldgen/WaterPlanner.h"
#include "bq/worldgen/WorldGenData.h"

#include <array>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace bq
{

struct TownPlan;

struct RoadPoint
{
    float x = 0.0f, z = 0.0f;
    float y = 0.0f; // the road's surface height there (metres, like terrain heights)
};

// A bridge deck runs straight along x (az == bz) or z (ax == bx), a road wide.
struct Bridge
{
    float ax = 0.0f, az = 0.0f, bx = 0.0f, bz = 0.0f; // centre line, end to end (over the banks too)
    float halfWidth = 1.5f;                           // of the deck; the rails stand one block outside it
    i32 deckY = 0;                                    // world y of the deck's cells
    i32 waterLevel = 0;                               // the highest water cell under it
    bool alongX() const { return az == bz; }
    // The deck's cells (inclusive): `along` runs end to end, `across` spans its width. The rails
    // stand on the cells either side (across0 - 1 and across1 + 1). x is along for alongX().
    struct Cells
    {
        i32 along0 = 0, along1 = 0, across0 = 0, across1 = 0;
    };
    Cells cells() const;
};

struct Road
{
    bool spur = false;               // a POI's road to the network (else town to town)
    std::vector<RoadPoint> points;   // centre line, a point every couple of metres; empty = no route
    std::vector<Bridge> bridges;
    i32 fords = 0;                   // streams it wades (too narrow to bridge)
    float halfWidth = 1.5f;
    float length = 0.0f;             // metres along the centre line
    std::string from, to;            // town names, or a POI's stamp id and position (logs, tests)
    // Bounding boxes of runs of points (centre line only), for quick rejection.
    struct Span
    {
        u32 first = 0, last = 0; // point indices, inclusive; consecutive spans share an end point
        float minX = 0.0f, minZ = 0.0f, maxX = 0.0f, maxZ = 0.0f;
    };
    std::vector<Span> spans;
};

// One piece of a road's centre line near a column, with the surface height at both ends.
struct RoadSegment
{
    float ax = 0.0f, az = 0.0f, ay = 0.0f, bx = 0.0f, bz = 0.0f, by = 0.0f;
    float halfWidth = 1.5f;
};

class RoadPlanner
{
public:
    RoadPlanner(const WorldGenData& data, const TerrainShaper& shaper, const StampPlacer& placer, const WaterPlanner& water);

    bool enabled() const { return m_params.enabled && m_params.blockId != 0; }
    const RoadParams& params() const { return m_params; }

    // Every road (with a route) whose centre line, width and band may touch the world rectangle
    // (inclusive). Computes the roads it needs; later calls are cheap.
    std::vector<std::shared_ptr<const Road>> roadsTouching(i32 minX, i32 minZ, i32 maxX, i32 maxZ) const;

    // The road pieces and bridges that may touch a rectangle, gathered once per column.
    struct Area
    {
        std::vector<RoadSegment> segments;
        std::vector<Bridge> bridges;
        bool empty() const { return segments.empty() && bridges.empty(); }
    };
    Area gather(i32 minX, i32 minZ, i32 maxX, i32 maxZ) const;

    // Grade a (POI-levelled) height at the column (x, z): pulled to the nearest road's surface on
    // the road, blending back to the land across `band`, scaled by 1 - poiWeight so POI and town
    // ground keep their level. Returns metres from the nearest road's edge (negative on the road;
    // 1e9 with no road near).
    float apply(const Area& area, i32 x, i32 z, float& height, float poiWeight) const;
    // The bridge whose deck or rails cover the column, if any.
    static const Bridge* bridgeAt(const Area& area, i32 x, i32 z);

    // The road block for a biome (roads.biome_blocks, else roads.block).
    MaterialId blockFor(int biome) const;
    // The town regions a town region's town is linked to (nearest first; links go both ways).
    std::vector<std::pair<i32, i32>> townLinks(i32 trx, i32 trz) const;

private:
    using Key = std::array<i32, 5>; // {0, town A rx, rz, town B rx, rz} or {1, POI region rx, rz, 0, 0}
    struct Window
    {
        float minX = 0.0f, minZ = 0.0f, maxX = 0.0f, maxZ = 0.0f;
        bool touches(float x0, float z0, float x1, float z1) const { return minX <= x1 && maxX >= x0 && minZ <= z1 && maxZ >= z0; }
    };
    struct Grid;

    std::vector<Key> tile(i32 tx, i32 tz) const; // the roads whose search window touches a tile
    // The same roads, computed (those with a route). Never called while computing a road: a spur
    // looks its network up by key, so it never waits for itself.
    std::shared_ptr<const std::vector<std::shared_ptr<const Road>>> tileRoads(i32 tx, i32 tz) const;
    std::shared_ptr<const Road> road(const Key& key) const;
    // Plans these roads at once on helper threads, so a caller that needs them all waits for the
    // slowest rather than the sum. The roads themselves are the same either way.
    void warm(const std::vector<Key>& keys) const;
    std::shared_ptr<const Road> computeTownRoad(const Key& key) const;
    std::shared_ptr<const Road> computeSpur(const Key& key) const;
    Window townWindow(float ax, float az, float bx, float bz, float radius) const;
    Window spurExtent(float cx, float cz) const; // what a spur from a POI centred there may cover
    // A town's gate towards a point: the end of its own roads pointing most that way.
    static std::pair<float, float> gate(const TownPlan& plan, float towardX, float towardZ);
    // Route, smooth, bridge and grade a road between two points inside a window. `endY` pins the
    // end's height (a junction with another road); NaN = the land there. `existingRoads` are already
    // planned roads in the window that this road may merge onto and share.
    std::shared_ptr<Road> build(float sx, float sz, float ex, float ez, float endY, const Window& window, float cell,
        const std::vector<std::shared_ptr<const Road>>& existingRoads) const;
    float landAt(float x, float z) const; // POI-levelled terrain height at a point

    const RoadParams& m_params;
    const WorldGenData& m_data;
    const TerrainShaper& m_shaper;
    const StampPlacer& m_placer;
    const WaterPlanner& m_water;

    mutable std::mutex m_mutex;
    mutable std::map<std::pair<i32, i32>, std::vector<std::pair<i32, i32>>> m_links;
    mutable std::map<std::pair<i32, i32>, std::vector<Key>> m_tiles;
    mutable std::map<std::pair<i32, i32>, std::shared_ptr<const std::vector<std::shared_ptr<const Road>>>> m_tileRoads;
    mutable std::map<Key, std::shared_future<std::shared_ptr<const Road>>> m_roads;
};

} // namespace bq
