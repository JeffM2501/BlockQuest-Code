#include "bq/worldgen/TerrainShaper.h"

#include "bq/worldgen/Noise.h"

#include <algorithm>

namespace bq
{

TerrainShaper::TerrainShaper(u64 seed, const WorldGenData& data)
    : m_seed(seed), m_data(data), m_seedT(gen::subSeed(seed, 0x7E3D)), m_seedM(gen::subSeed(seed, 0x3015)), m_seedRoll(gen::subSeed(seed, 0x2011)), m_seedDetail(gen::subSeed(seed, 0xDE7A)), m_seedRidge(gen::subSeed(seed, 0x21D6)) {}

void TerrainShaper::climate(float x, float z, float& t, float& m) const
{
    const float s = 1.0f / m_data.params.climateScale;
    t = std::clamp(gen::fbm2(m_seedT, x * s, z * s, 3) * 1.6f, -1.0f, 1.0f);
    m = std::clamp(gen::fbm2(m_seedM, x * s + 31.7f, z * s - 12.3f, 3) * 1.6f, -1.0f, 1.0f);
}

int TerrainShaper::distances(float x, float z, float* dist, size_t& n) const
{
    const auto& biomes = m_data.biomes;
    float t, m;
    climate(x, z, t, m);
    // Squared distances in climate space. The blend band is also expressed in squared units, which
    // avoids sqrt and keeps the result bit-identical across compilers.
    n = std::min<size_t>(biomes.size(), 32);
    for (size_t i = 0; i < n; ++i)
    {
        const float dt = t - biomes[i].temperature, dm = m - biomes[i].moisture;
        dist[i] = dt * dt + dm * dm;
    }
    // Biomes that may not touch (docs/WORLDGEN.md "Neighbour rules"): near the border between a and
    // b, where |dist[a] - dist[b]| < gap, the buffer biome is pulled closer than both. The distance
    // stays continuous, so heights still blend smoothly into and out of the buffer.
    if (!m_data.biomeBuffers.empty())
    {
        float raw[32];
        std::copy(dist, dist + n, raw);
        for (const auto& b : m_data.biomeBuffers)
        {
            if (b.a >= n || b.b >= n || b.buffer >= n) continue;
            // A third biome nearer than both a and b owns this ground: they would not meet here, so
            // the pull fades fast (x4) by how much nearer it is (still continuous).
            float other = 1e30f;
            for (size_t i = 0; i < n; ++i)
                if (i != b.a && i != b.b && i != b.buffer) other = std::min(other, raw[i]);
            const float lo = std::min(raw[b.a], raw[b.b]), hi = std::max(raw[b.a], raw[b.b]);
            dist[b.buffer] = std::min(dist[b.buffer], hi - b.gap + 4.0f * std::max(0.0f, lo - other));
        }
    }
    int nearest = 0;
    for (size_t i = 1; i < n; ++i)
        if (dist[i] < dist[static_cast<size_t>(nearest)]) nearest = static_cast<int>(i);
    return nearest;
}

int TerrainShaper::biomeAt(float x, float z) const
{
    float dist[32];
    size_t n = 0;
    return distances(x, z, dist, n);
}

TerrainSample TerrainShaper::sample(float x, float z) const
{
    const auto& biomes = m_data.biomes;
    const auto& p = m_data.params;
    float dist[32];
    size_t n = 0;
    const int nearest = distances(x, z, dist, n);
    const float dMin = dist[static_cast<size_t>(nearest)];

    float wSum = 0.0f, base = 0.0f, roll = 0.0f, detail = 0.0f, ridge = 0.0f;
    const float band = p.biomeBlend * p.biomeBlend;
    for (size_t i = 0; i < n; ++i)
    {
        float w = 1.0f - (dist[i] - dMin) / band;
        if (w <= 0.0f) continue;
        w = w * w;
        wSum += w;
        base += biomes[i].baseHeight * w;
        roll += biomes[i].rollAmp * w;
        detail += biomes[i].detailAmp * w;
        ridge += biomes[i].ridgeAmp * w;
    }
    const float inv = 1.0f / wSum;
    base *= inv;
    roll *= inv;
    detail *= inv;
    ridge *= inv;

    float h = p.seaLevel + base;
    h += gen::fbm2(m_seedRoll, x / p.rollScale, z / p.rollScale, 4) * roll;
    h += gen::fbm2(m_seedDetail, x / p.detailScale, z / p.detailScale, 3) * detail;
    if (ridge > 0.01f) h += gen::ridged2(m_seedRidge, x / p.ridgeScale, z / p.ridgeScale, 5) * ridge;
    h = std::clamp(h, static_cast<float>(kMinTerrainY), static_cast<float>(kMaxTerrainY));
    return {h, nearest};
}

} // namespace bq
