#pragma once
// Seed-based, deterministic chunk generation:
//   natural terrain (TerrainShaper) -> POI leveling (StampPlacer) -> lakes and streams
//   (WaterPlanner) -> surface shaping with partial blocks and ramps -> water fill -> caves ->
//   trees -> stamp voxels + foundation skirts.
// generateColumn() is pure and thread-safe: the result depends only on the seed, the content and
// the column coordinate, never on what was generated before. See docs/WORLDGEN.md.
#include "bq/schema/Chunk.h"
#include "bq/worldgen/ColumnSource.h"
#include "bq/world/BlockRegistry.h"
#include "bq/worldgen/StampPlacer.h"
#include "bq/worldgen/TerrainShaper.h"
#include "bq/worldgen/WaterPlanner.h"

#include <vector>

namespace bq
{

struct ColumnSurface
{
    float height = 0.0f;  // final surface height (natural, levelled under POIs), metres
    i32 quarters = 0;     // quantised surface height in 0.25 m units
    int biome = 0;
};

class WorldGenerator : public ColumnSource
{
public:
    WorldGenerator(u64 seed, const WorldGenData& data, const BlockRegistry& blocks, const StampLibrary& stamps);

    // All kChunkRows chunks of a column, bottom (kMinChunkY) first.
    std::vector<Chunk> generateColumn(ColumnCoord column) const override;
    Chunk generateChunk(ChunkCoord coord) const;

    // Final (POI-levelled, water-shaped) ground height at a column, before shaping into blocks.
    // Under water this is the lake or stream bed.
    float surfaceHeight(i32 x, i32 z) const override;
    // The y of the top water cell at a column (its surface is 7/8 of the way up it), or kNoWater.
    i32 waterLevelAt(i32 x, i32 z) const;
    bool wetAt(i32 x, i32 z) const override;
    // POI-levelled height before lakes and streams (what the water planner shapes).
    float landHeight(i32 x, i32 z) const;
    int biomeAt(i32 x, i32 z) const { return m_shaper.biomeAt(static_cast<float>(x), static_cast<float>(z)); }

    u64 seed() const override { return m_seed; }
    const TerrainShaper& shaper() const { return m_shaper; }
    const StampPlacer& placer() const { return m_placer; }
    const WaterPlanner& water() const { return m_water; }
    const WorldGenData& data() const { return m_data; }
    const BlockRegistry& blocks() const { return m_blocks; }

private:
    u64 m_seed;
    const WorldGenData& m_data;
    const BlockRegistry& m_blocks;
    TerrainShaper m_shaper;
    StampPlacer m_placer;
    WaterPlanner m_water;
    u64 m_seedCaveA, m_seedCaveB, m_seedTrees, m_seedFeatures;
};

} // namespace bq
