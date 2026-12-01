#pragma once
// Where gatherable nodes are, for bots (load testing). Bots don't keep a voxel world, so this
// regenerates columns from the seed on demand (shared by every bot in the process, cached) and
// lists gather blocks that touch air. Generated data doesn't know about edits: a bot may walk to
// a node someone already depleted, and the server simply refuses the gather.
#include "bq/game/GameContent.h"
#include "bq/worldgen/WorldGenerator.h"

#include <glm/vec3.hpp>

#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

namespace bq::sim {

class NodeIndex {
public:
    explicit NodeIndex(const GameContent& content) : m_content(content) {}

    // Nearest node within `maxDistance` (horizontal) of `pos`; generates nearby columns lazily.
    std::optional<glm::ivec3> nearest(u64 worldSeed, const glm::vec3& pos, float maxDistance);
    size_t columnsIndexed() const;

private:
    const std::vector<glm::ivec3>& column(ColumnCoord c); // caller holds m_mutex

    const GameContent& m_content;
    mutable std::mutex m_mutex;
    u64 m_seed = 0;
    std::unique_ptr<WorldGenerator> m_generator;
    std::unordered_map<ColumnCoord, std::vector<glm::ivec3>, ColumnCoordHash> m_columns;
};

} // namespace bq::sim
