#pragma once
// Seed-based, deterministic chunk generation:
//   natural terrain (TerrainShaper) -> POI leveling (StampPlacer) -> lakes and streams
//   (WaterPlanner) -> surface shaping with partial blocks and ramps -> water fill -> caves
//   (CavePlanner: only systems that reach the surface) ->
//   trees -> stamp voxels + foundation skirts.
// generateColumn() is pure and thread-safe: the result depends only on the seed, the content and
// the column coordinate, never on what was generated before. See docs/WORLDGEN.md.
#include "bq/schema/Chunk.h"
#include "bq/worldgen/CavePlanner.h"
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
    const CavePlanner& caves() const { return m_caves; }
    const WorldGenData& data() const { return m_data; }
    const BlockRegistry& blocks() const { return m_blocks; }

private:
    // The terrain a cave region is planned against (CavePlanner::SurfaceFn).
    void caveSurface(i32 x0, i32 z0, i32 size, CavePlanner::Surface& out) const;
    void shapeSurface(i32 gn, const std::vector<float>& height, const std::vector<int>& biome, const std::vector<u8>& wet,
        const std::vector<u8>& noRamps, std::vector<i32>& quarters, std::vector<u8>& gentle, std::vector<Voxel>& shape, std::vector<i32>& surface) const;
    // The y of the top solid cell for a surface level (quarters), its shape and whether it is wet.
    static i32 topSolidOf(i32 s, const Voxel& shape, bool wet);

    u64 m_seed;
    const WorldGenData& m_data;
    const BlockRegistry& m_blocks;
    TerrainShaper m_shaper;
    StampPlacer m_placer;
    WaterPlanner m_water;
    CavePlanner m_caves;
    u64 m_seedTrees, m_seedFeatures;
};

} // namespace bq
