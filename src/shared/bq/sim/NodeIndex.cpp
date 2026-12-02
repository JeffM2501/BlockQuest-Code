#include "bq/sim/NodeIndex.h"

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>

#include <cmath>

namespace bq::sim
{

const std::vector<glm::ivec3>& NodeIndex::column(ColumnCoord c)
{
    auto it = m_columns.find(c);
    if (it != m_columns.end()) return it->second;
    std::vector<glm::ivec3> nodes;
    const auto& reg = m_content.blockRegistry;
    const auto chunks = m_generator->generateColumn(c);
    auto at = [&](i32 lx, i32 wy, i32 lz) -> Voxel
    {
        const i32 ry = wy - kWorldMinY;
        if (ry < 0 || ry >= kChunkRows * kChunkSize) return Voxel::air();
        return chunks[static_cast<size_t>(ry / kChunkSize)].get(lx, ry % kChunkSize, lz);
    };
    for (i32 row = 0; row < static_cast<i32>(chunks.size()); ++row)
        for (i32 y = 0; y < kChunkSize; ++y)
            for (i32 z = 0; z < kChunkSize; ++z)
                for (i32 x = 0; x < kChunkSize; ++x)
                {
                    const Voxel v = chunks[static_cast<size_t>(row)].get(x, y, z);
                    if (v.isEmpty() || !reg.def(v.material()).gather) continue;
                    const i32 wy = kWorldMinY + row * kChunkSize + y;
                    // Reachable from above: air (or a plant) on top.
                    const Voxel above = at(x, wy + 1, z);
                    if (above.isEmpty() || reg.render(above.material()) == BlockRender::Cross || reg.render(v.material()) == BlockRender::Cross)
                        nodes.push_back({c.x * kChunkSize + x, wy, c.z * kChunkSize + z});
                }
    return m_columns.emplace(c, std::move(nodes)).first->second;
}

std::optional<glm::ivec3> NodeIndex::nearest(u64 worldSeed, const glm::vec3& pos, float maxDistance)
{
    std::lock_guard lock(m_mutex);
    if (!m_generator || m_seed != worldSeed)
    {
        m_seed = worldSeed;
        m_generator = std::make_unique<WorldGenerator>(worldSeed, m_content.worldgen, m_content.blockRegistry, m_content.stamps);
        m_columns.clear();
    }
    const i32 cx = floorDiv(static_cast<i32>(std::floor(pos.x)), kChunkSize), cz = floorDiv(static_cast<i32>(std::floor(pos.z)), kChunkSize);
    const i32 r = static_cast<i32>(std::ceil(maxDistance / static_cast<float>(kChunkSize)));
    std::optional<glm::ivec3> best;
    float bestD = maxDistance;
    for (i32 dz = -r; dz <= r; ++dz)
        for (i32 dx = -r; dx <= r; ++dx)
            for (const auto& n : column({cx + dx, cz + dz}))
            {
                const float d = glm::length(glm::vec2(static_cast<float>(n.x) + 0.5f - pos.x, static_cast<float>(n.z) + 0.5f - pos.z));
                if (d < bestD && std::abs(static_cast<float>(n.y) - pos.y) < 4.0f)
                {
                    bestD = d;
                    best = n;
                }
            }
    return best;
}

size_t NodeIndex::columnsIndexed() const
{
    std::lock_guard lock(m_mutex);
    return m_columns.size();
}

} // namespace bq::sim
