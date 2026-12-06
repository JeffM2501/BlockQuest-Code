#pragma once
// Natural terrain: climate -> biome weights -> blended height. Pure functions of (seed, x, z), so
// any chunk can be generated independently and client/server agree. See docs/WORLDGEN.md.
#include "bq/worldgen/WorldGenData.h"

namespace bq
{

struct TerrainSample
{
    float height = 0.0f; // world Y of the natural surface, metres
    int biome = 0;       // index into WorldGenData::biomes (nearest in climate space)
};

class TerrainShaper
{
public:
    TerrainShaper(u64 seed, const WorldGenData& data);

    TerrainSample sample(float x, float z) const;
    float naturalHeight(float x, float z) const { return sample(x, z).height; }
    int biomeAt(float x, float z) const;

    const WorldGenData& data() const { return m_data; }
    u64 seed() const { return m_seed; }

private:
    void climate(float x, float z, float& t, float& m) const;
    // Squared climate-space distance to each biome (n = min(biomes, 32)), with buffer biomes pulled
    // closer between biomes that may not touch. Returns the nearest biome.
    int distances(float x, float z, float* dist, size_t& n) const;

    u64 m_seed;
    const WorldGenData& m_data;
    u64 m_seedT, m_seedM, m_seedRoll, m_seedDetail, m_seedRidge;
};

} // namespace bq
