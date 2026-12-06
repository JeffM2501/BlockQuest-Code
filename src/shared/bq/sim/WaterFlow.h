#pragma once
// Simple water flow on the server (docs/WATER.md, ADR-0028).
//
// Water is ordinary voxels: a source (shape Full) never moves or drains; flowing water (levels
// 1..3 in the shape bits, see bq/world/Water.h) is worked out again from its neighbours whenever
// something near it changes:
//   - an open cell (air or a replaceable plant) under water becomes falling water (level 1, drawn
//     full height because water is above it);
//   - otherwise it takes 1 + the lowest level of its four side neighbours that rest on
//     solid ground or a source; a neighbour with water above it counts as level 0;
//   - nothing feeding it any more (or only level 3): flowing water drains back to air.
// No rule ever makes a source, so digging next to a lake spills at most three cells sideways
// (plus whatever falls), and filling the hole drains the spill again.
//
// Work is driven by a queue of cells: GameServer::editVoxel queues an edited cell and its six
// neighbours, and each tick() looks at up to `budget` queued cells once. A change queues the
// cell's neighbours for the next tick, so water spreads one cell per tick (4 Hz on the server).
// Cells whose column isn't loaded are dropped from the queue.
#include "bq/world/BlockRegistry.h"

#include <glm/vec3.hpp>

#include <deque>
#include <functional>
#include <optional>
#include <unordered_set>

namespace bq::sim
{

class WaterFlow
{
public:
    // The voxel at a cell, or nullopt if its column isn't loaded.
    using Get = std::function<std::optional<Voxel>(const glm::ivec3&)>;
    // Changes a cell; false if it couldn't (unloaded).
    using Set = std::function<bool(const glm::ivec3&, Voxel)>;

    explicit WaterFlow(const BlockRegistry& blocks) : m_blocks(blocks) {}

    // Queue a cell and its six neighbours to be looked at on the next tick.
    void touch(const glm::ivec3& cell);
    // Look at up to `budget` queued cells; returns how many changed.
    size_t tick(const Get& get, const Set& set, size_t budget);
    size_t pending() const { return m_queue.size(); }
    void clear();

    // What `cell` should hold given its neighbours (nullopt: leave it as it is).
    std::optional<Voxel> desired(const glm::ivec3& cell, Voxel current, const Get& get) const;

private:
    void push(const glm::ivec3& cell);
    bool open(Voxel v) const; // water may flow into it

    const BlockRegistry& m_blocks;
    std::deque<glm::ivec3> m_queue;
    std::unordered_set<u64> m_queued;
};

} // namespace bq::sim
