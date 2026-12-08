#pragma once
// Caves that always connect to the surface (docs/WORLDGEN.md "Caves"). Players can't dig, so a cave
// nobody can walk into is wasted: every cave system the generator keeps has an entrance.
//
// The world is split into cave regions (caves.region metres square). Tunnels pinch shut before a
// region's edge, so each region's caves are self-contained and can be planned on their own, purely
// from (seed, region) and the terrain, whatever order columns are generated in. For each region:
//   1. carve test: the same two-field "spaghetti" noise as before, between floor_y and min_depth
//      under the surface, never under POIs or within 2 m of water, tapering to nothing at the edge;
//   2. flood fill (6-connected, at full voxel resolution) splits the open cells into cave systems;
//   3. each system big enough (min_volume) whose highest cell is within entrance_max_depth of the
//      surface gets an entrance: a 3-wide tunnel climbing one block per block on ramps from that
//      cell to the surface, in the first of the four directions (hash order) that stays clear of
//      POIs, water and the region edge;
//   4. walk back: every spot a player can stand in must have a walking route (level, a one-block
//      jump up, or a drop) to the entrance's start; pits are filled a layer at a time until they
//      can be climbed out of, and parts cut off by that are filled too;
//   5. systems that are too small, too deep, can't be fixed or can't fit an entrance are not
//      carved at all.
// The result per column is a list of air runs and ramp cells; generateColumn applies them.
#include "bq/core/Types.h"
#include "bq/worldgen/WorldGenData.h"

#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace bq
{

struct CaveColumn
{
    std::vector<std::pair<i16, i16>> air; // inclusive world-y runs to carve
    std::vector<std::pair<i16, u8>> ramps; // world y and Orientation (the high side) of entrance ramps
    bool entrance = false;                 // an entrance tunnel cuts this column's surface
};

// Where an entrance tunnel leaves its cave: a floor cell (open, rock under it), and the direction
// (Orientation) it climbs toward the surface, one block up per block.
struct CaveEntrance
{
    i32 x = 0, y = 0, z = 0; // world cell the walker stands in
    u8 dir = 0;
    i32 steps = 0;           // ramps along the centre line
};

struct CaveRegion
{
    i32 x0 = 0, z0 = 0, size = 0;
    std::vector<CaveColumn> columns; // size * size, x fastest
    u32 caves = 0;                   // systems kept (each with one entrance)
    std::vector<CaveEntrance> entrances;
    u32 dropped = 0;                 // systems not carved (too small, too deep or no room for an entrance)
    // Statistics (cells): carved, and not carved because the system was too small / too deep / had
    // no room for an entrance.
    u64 keptCells = 0, smallCells = 0, deepCells = 0, blockedCells = 0;
    u64 filledCells = 0;  // filled in kept systems to build stairs out of pits
    u64 raisedCells = 0;  // opened to make spaces min_height tall (ceilings raised, also over stairs)
    u64 lowCells = 0;     // carved cells in runs that couldn't reach min_height (filled)
    u64 cutOffCells = 0;  // filled in kept systems because the stairs cut them off from the entrance
    u64 trappedCells = 0; // systems given up on: still traps after the floor-raising passes
    const CaveColumn* column(i32 x, i32 z) const; // world x/z; null outside the region
};

class CavePlanner
{
public:
    // The terrain a region's caves are planned against: per column (x fastest) the y of the top
    // solid cell, and whether caves must stay out (near a POI or water).
    struct Surface
    {
        std::vector<i32> top;
        std::vector<u8> blocked;
    };
    using SurfaceFn = std::function<void(i32 x0, i32 z0, i32 size, Surface& out)>;

    CavePlanner(u64 seed, const CaveParams& params, SurfaceFn surface);

    bool enabled() const { return m_params.enabled; }
    i32 regionSize() const { return m_params.region; }
    // The planned caves of the region holding world x/z (cached, thread-safe; computed once).
    std::shared_ptr<const CaveRegion> regionAt(i32 x, i32 z) const;

private:
    std::shared_ptr<const CaveRegion> compute(i32 rx, i32 rz) const;

    u64 m_seedA, m_seedB, m_seedEntrance;
    const CaveParams& m_params;
    SurfaceFn m_surface;
    mutable std::mutex m_mutex;
    mutable std::unordered_map<u64, std::shared_future<std::shared_ptr<const CaveRegion>>> m_cache;
};

} // namespace bq
