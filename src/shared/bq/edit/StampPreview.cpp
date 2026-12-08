#include "bq/edit/StampPreview.h"

#include "bq/world/BlockRegistry.h"
#include "bq/worldgen/WorldGenData.h"
#include "bq/worldgen/WorldGenerator.h"

#include <algorithm>
#include <cmath>

namespace bq::edit
{

Voxel StampVoxelSampler::voxelAt(i32 x, i32 y, i32 z) const
{
    const glm::ivec3 size = m_s.body.size;
    if (x < 0 || z < 0 || y < m_min || y > m_max || x >= size.x || y >= size.y || z >= size.z) return Voxel::air();
    const Voxel v = m_s.body.voxels[static_cast<size_t>(x + z * size.x + y * size.x * size.z)];
    return v == kStampKeepVoxel ? Voxel::air() : v;
}

std::vector<ChunkCoord> stampChunks(glm::ivec3 size)
{
    std::vector<ChunkCoord> out;
    if (size.x <= 0 || size.y <= 0 || size.z <= 0) return out;
    const glm::ivec3 hi = (size - 1) / kChunkSize;
    for (i32 y = 0; y <= hi.y; ++y)
        for (i32 z = 0; z <= hi.z; ++z)
            for (i32 x = 0; x <= hi.x; ++x) out.push_back({x, y, z});
    return out;
}

struct TerrainPreview::Sampler final : VoxelSampler
{
    const std::unordered_map<ChunkCoord, Chunk, ChunkCoordHash>* chunks = nullptr;
    Voxel voxelAt(i32 x, i32 y, i32 z) const override
    {
        const ChunkCoord c = chunkOf(x, y, z);
        auto it = chunks->find(c);
        if (it == chunks->end()) return Voxel::air();
        return it->second.get(localOf(x), localOf(y), localOf(z));
    }
};

TerrainPreview::TerrainPreview() : m_sampler(std::make_unique<Sampler>()) { m_sampler->chunks = &m_generated; }
TerrainPreview::~TerrainPreview() = default;

const VoxelSampler& TerrainPreview::sampler() const { return *m_sampler; }

void TerrainPreview::clear()
{
    m_placement.reset();
    m_generator.reset();
    m_generated.clear();
    m_chunks.clear();
    m_library = StampLibrary{};
    m_note.clear();
}

glm::vec3 TerrainPreview::boundsMin() const
{
    const auto& p = *m_placement;
    return {static_cast<float>(p.minX), static_cast<float>(p.baseY()), static_cast<float>(p.minZ)};
}

glm::vec3 TerrainPreview::boundsMax() const
{
    const auto& p = *m_placement;
    return {static_cast<float>(p.minX + p.sizeX), static_cast<float>(p.baseY() + p.stamp->meta.size.y), static_cast<float>(p.minZ + p.sizeZ)};
}

std::string TerrainPreview::build(const StampState& stamp, const WorldGenData& worldgen, const BlockRegistry& blocks, const TerrainPreviewOptions& opts)
{
    clear();
    if (stamp.body.voxels.empty()) return "the stamp is empty";
    int biomeIndex = -1;
    if (!opts.biome.empty())
    {
        for (size_t i = 0; i < worldgen.biomes.size(); ++i)
            if (worldgen.biomes[i].name == opts.biome) biomeIndex = static_cast<int>(i);
        if (biomeIndex < 0) return "unknown biome '" + opts.biome + "'";
    }
    const int wantRotation = ((opts.rotation % 4) + 4) % 4;
    m_worldgen = std::make_unique<WorldGenData>(worldgen);
    m_worldgen->params.towns.enabled = false;

    for (int pass = 0; pass < 2 && !m_placement; ++pass)
    {
        // A library holding only this stamp, eligible everywhere (or in the asked biome).
        CookedStamp cooked;
        cooked.meta = stamp.meta;
        cooked.meta.size = stamp.body.size;
        cooked.body = stamp.body;
        // Dungeon rooms and town parts are previewed as ordinary POIs.
        if (!cooked.meta.isStandalonePoi()) cooked.meta.type = "ruin";
        cooked.meta.room.reset();
        cooked.meta.town.reset();
        cooked.meta.placement.weight = 1.0f;
        cooked.meta.placement.biomes.clear();
        if (!opts.biome.empty()) cooked.meta.placement.biomes.push_back(opts.biome);
        if (pass == 1) cooked.meta.placement.maxSlope = 1000;
        if (!cooked.meta.blend.foundationBlock.empty())
            if (auto id = blocks.find(cooked.meta.blend.foundationBlock)) cooked.foundationId = *id;
        m_library = StampLibrary{};
        m_library.add(std::move(cooked));
        m_generator = std::make_unique<WorldGenerator>(opts.seed, *m_worldgen, blocks, m_library);

        // Spiral outwards from region (0, 0) for the first placement with the asked rotation.
        const auto& placer = m_generator->placer();
        for (i32 r = 0; r <= opts.searchRadius && !m_placement; ++r)
            for (i32 rz = -r; rz <= r && !m_placement; ++rz)
                for (i32 rx = -r; rx <= r && !m_placement; ++rx)
                {
                    if (std::max(std::abs(rx), std::abs(rz)) != r) continue;
                    auto p = placer.placementInRegion(rx, rz);
                    if (p && p->rotation == wantRotation) m_placement = p;
                }
        if (m_placement && pass == 1) m_note = "no spot within the stamp's max_slope: shown on steeper ground than the game would pick";
    }
    if (!m_placement) return "no spot found for this stamp (try another seed, biome or rotation)";

    // Generate the columns around the footprint.
    const auto& p = *m_placement;
    const i32 reach = p.levelingRadius() + opts.margin;
    const ColumnCoord lo{floorDiv(p.minX - reach, kChunkSize), floorDiv(p.minZ - reach, kChunkSize)};
    const ColumnCoord hi{floorDiv(p.minX + p.sizeX + reach, kChunkSize), floorDiv(p.minZ + p.sizeZ + reach, kChunkSize)};
    const i32 yLo = floorDiv(p.baseY() - p.stamp->meta.blend.foundationDepth - 12, kChunkSize);
    const i32 yHi = floorDiv(p.baseY() + p.stamp->meta.size.y + 12, kChunkSize);
    for (i32 cz = lo.z; cz <= hi.z; ++cz)
        for (i32 cx = lo.x; cx <= hi.x; ++cx)
            for (auto& chunk : m_generator->generateColumn({cx, cz}))
            {
                const ChunkCoord c = chunk.coord();
                m_generated.emplace(c, std::move(chunk));
                if (c.y >= yLo && c.y <= yHi) m_chunks.push_back(c);
            }
    return {};
}

} // namespace bq::edit
