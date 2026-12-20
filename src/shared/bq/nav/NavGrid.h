#pragma once
// Voxel-aware navigation for creatures (Stage 5; docs/AI_AND_NAVIGATION.md, ADR-0020).
//
// The world is a grid of 1 m cells. Every (x, z) column of cells has up to kMaxFloors "floors":
// places a creature can stand, at the top surface of a solid block (partial-height blocks and
// ramps included: a ramp's floor is its height at the cell centre) with at least `clearance`
// metres of free space above. Moving to one of the 8 neighbouring cells is allowed when
//   - the surfaces meet within `stepHeight` at the shared edge (the character controller steps up
//     0.25 / 0.5 m partials and walks ramps along their slope without jumping), or
//   - it rises at most `jumpHeight` (a jump: costs extra and needs head room before the jump), or
//   - it drops at most `maxDrop`;
// A floor under more than `maxWade` metres of water isn't a floor at all (creatures don't swim);
// shallower water makes stepping onto it cost `wadeCost` more.
// diagonal moves also need both side cells passable, so paths never cut corners.
//
// Floors are computed per 32 x 32 column the first time a search touches it and cached until the
// column's version changes (an edit) or it is invalidated. A* (octile heuristic) is capped by
// the number of nodes it may expand; when the goal can't be reached it returns the path to the
// closest node it found (partial). Results are smoothed with straight-line walkability checks.
#include "bq/world/BlockRegistry.h"
#include "bq/world/WorldCoords.h"

#include <glm/vec3.hpp>

#include <array>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace bq
{
class Chunk;
}

namespace bq::nav
{

inline constexpr int kMaxFloors = 4;

struct NavConfig
{
    float clearance = 1.8f;  // free height needed above a floor
    float stepHeight = 0.51f; // matches CharacterParams::stepHeight
    float jumpHeight = 1.01f; // a single full block
    float maxDrop = 3.01f;
    float jumpCost = 2.0f;    // extra cost of a jump edge
    float dropCost = 0.5f;    // extra cost per metre dropped
    float maxWade = 0.5f;     // water deeper than this over a floor isn't walkable (WATER.md)
    float wadeCost = 2.0f;    // extra cost of stepping into shallower water
    float hazardCost = 12.0f; // extra cost of stepping onto a damaging floor or shallow lava
};

// Where the voxels come from. ServerWorld adapts to this (fast path through its chunks); tests
// use a sparse sampler.
class NavSource
{
public:
    virtual ~NavSource() = default;
    virtual bool columnReady(ColumnCoord c) const = 0;
    virtual u32 columnVersion(ColumnCoord c) const = 0;
    // The column's chunks (bottom first), if the source has them in memory; else voxelAt is used.
    virtual const std::vector<Chunk>* columnChunks(ColumnCoord) const { return nullptr; }
    virtual Voxel voxelAt(i32 x, i32 y, i32 z) const = 0;
};

struct PathQuery
{
    u32 maxNodes = 2048;     // A* expansion cap
    float maxRadius = 64.0f; // nodes further than this (x/z) from the start are ignored
    bool allowPartial = true;
    // A cell beside the goal (sharing a side) counts as reaching it. When the goal's own cell is
    // taken (a lamp post or a stall on a road node), an exact search can't end until it has spent
    // maxNodes; this one stops beside it.
    bool arriveBeside = false;
};

struct NavPath
{
    bool found = false;   // reached the goal cell
    bool partial = false; // ends at the closest reachable cell instead
    std::vector<glm::vec3> points; // waypoints (cell centres at floor height), start excluded
    u32 expanded = 0;
};

struct NavStats
{
    u64 columnsBuilt = 0, searches = 0, expanded = 0;
};

class NavGrid
{
public:
    NavGrid(const NavSource& source, const BlockRegistry& blocks, NavConfig cfg = {});
    ~NavGrid();
    NavGrid(const NavGrid&) = delete;
    NavGrid& operator=(const NavGrid&) = delete;

    // Floors of a cell, lowest first, in metres (empty if the column isn't ready).
    std::vector<float> floors(i32 x, i32 z);
    // The floor in the cell under `feet` closest to feet.y, within `maxDelta` metres.
    std::optional<float> floorNear(const glm::vec3& feet, float maxDelta = 1.5f);
    // A path from `from` to `to` (feet positions).
    NavPath findPath(const glm::vec3& from, const glm::vec3& to, const PathQuery& q = {});
    // True if a creature can walk straight from a to b without jumping or dropping more than a step.
    bool walkableLine(const glm::vec3& a, const glm::vec3& b);
    // True if a creature standing at `feet` can jump up onto the cell under `to`: the same rule as a
    // jump edge in findPath (a cardinal neighbour, more than a step but at most jumpHeight up, with
    // head room above the take-off cell). False for walls, counters, fences: anything it can't clear.
    bool canJumpTo(const glm::vec3& feet, const glm::vec3& to);
    // True if the floor in the cell under `feet` (closest to feet.y) is under water.
    bool wetAt(const glm::vec3& feet);

    void invalidate(ColumnCoord c);
    void clear();
    const NavStats& stats() const { return m_stats; }
    const NavConfig& config() const { return m_cfg; }

private:
    struct Cell
    {
        std::array<i16, kMaxFloors> floor{};   // quarters of a metre
        std::array<i16, kMaxFloors> ceiling{}; // quarters: bottom of the first solid above the floor
        // Highest point of the surface along each side (+x, -x, +z, -z), quarters. Equal to the
        // floor for flat tops; a ramp is low on one side and high on the other, so two ramps in a
        // row (centres 1 m apart in height) still meet edge to edge.
        std::array<std::array<i16, 4>, kMaxFloors> edge{};
        u8 count = 0;
        u8 wet = 0;    // bit i: floor i is under (shallow) liquid
        u8 hazard = 0; // bit i: floor i (or the shallow liquid over it) deals contact damage
    };
    struct Column
    {
        u32 version = 0;
        std::array<Cell, kChunkSize * kChunkSize> cells;
    };
    const Cell* cell(i32 x, i32 z);
    const Column* column(ColumnCoord c);
    const Column* lookUpColumn(ColumnCoord c); // without the search's last-column cache
    void build(ColumnCoord c, Column& out) const;

    const NavSource& m_source;
    const BlockRegistry& m_blocks;
    NavConfig m_cfg;
    std::unordered_map<ColumnCoord, std::unique_ptr<Column>, ColumnCoordHash> m_columns;
    NavStats m_stats;
    // During one findPath the world can't change, so the column last looked up is kept: nearly
    // every neighbour is in the same 16x16 column, and each lookup otherwise asks the world twice
    // and the cache once (the 128-player load test spent most of its creature time here).
    bool m_searching = false;
    ColumnCoord m_lastCoord{};
    const Column* m_lastColumn = nullptr;
};

} // namespace bq::nav
