#include "bq/worldgen/StampPlacer.h"

#include "bq/world/VoxelShapes.h"
#include "bq/worldgen/Noise.h"

#include <algorithm>
#include <cmath>

namespace bq
{

namespace
{

// One clockwise quarter turn of a cell inside a w x d footprint: (x, z) -> (d-1-z, x).
// The inverse, from the rotated d x w frame back: (x', z') -> (z', d-1-x').
void toStampLocal(i32 rx, i32 rz, int rotation, i32 sx, i32 sz, i32& lx, i32& lz)
{
    // Undo the rotations one at a time, last first.
    for (int i = rotation; i >= 1; --i)
    {
        const i32 d = ((i - 1) % 2 == 0) ? sz : sx; // depth of the frame before step i
        const i32 nx = rz, nz = d - 1 - rx;
        rx = nx;
        rz = nz;
    }
    lx = rx;
    lz = rz;
}

void fromStampLocal(i32 lx, i32 lz, int rotation, i32 sx, i32 sz, i32& rx, i32& rz)
{
    i32 w = sx, d = sz;
    for (int i = 0; i < rotation; ++i)
    {
        const i32 nx = d - 1 - lz, nz = lx;
        lx = nx;
        lz = nz;
        std::swap(w, d);
    }
    rx = lx;
    rz = lz;
}

} // namespace

Voxel PlacedStamp::voxelAt(i32 wx, i32 wy, i32 wz) const
{
    const i32 rx = wx - minX, rz = wz - minZ, ly = wy - baseY();
    if (rx < 0 || rz < 0 || rx >= sizeX || rz >= sizeZ || ly < 0 || ly >= stamp->meta.size.y) return kStampKeepVoxel;
    i32 lx, lz;
    toStampLocal(rx, rz, rotation, stamp->meta.size.x, stamp->meta.size.z, lx, lz);
    const Voxel v = stamp->at(lx, ly, lz);
    if (v == kStampKeepVoxel) return v;
    return rotateVoxelCW(v, rotation);
}

float PlacedStamp::distanceToFootprint(float x, float z) const
{
    const float dx = std::max({static_cast<float>(minX) - x, 0.0f, x - static_cast<float>(minX + sizeX)});
    const float dz = std::max({static_cast<float>(minZ) - z, 0.0f, z - static_cast<float>(minZ + sizeZ)});
    return std::sqrt(dx * dx + dz * dz);
}

float PlacedStamp::blendWeight(i32 x, i32 z) const
{
    const float d = distanceToFootprint(static_cast<float>(x) + 0.5f, static_cast<float>(z) + 0.5f);
    if (d <= 0.0f) return 1.0f;
    const float r = static_cast<float>(levelingRadius()) + 0.5f;
    if (d >= r) return 0.0f;
    const float t = 1.0f - d / r;
    return t * t * (3.0f - 2.0f * t);
}

glm::ivec3 PlacedStamp::toWorld(const glm::ivec3& local) const
{
    i32 rx, rz;
    fromStampLocal(local.x, local.z, rotation, stamp->meta.size.x, stamp->meta.size.z, rx, rz);
    return {minX + rx, baseY() + local.y, minZ + rz};
}

std::vector<WorldMarker> PlacedStamp::markers() const
{
    std::vector<WorldMarker> out;
    for (const auto& m : stamp->meta.markers)
    {
        i32 rx, rz;
        fromStampLocal(m.pos.x, m.pos.z, rotation, stamp->meta.size.x, stamp->meta.size.z, rx, rz);
        out.push_back({m.type, {minX + rx, baseY() + m.pos.y, minZ + rz}, m.tag});
    }
    return out;
}

StampPlacer::StampPlacer(u64 seed, const TerrainShaper& shaper, const StampLibrary& library)
    : m_seed(gen::subSeed(seed, 0x57A3B)), m_shaper(shaper), m_library(library), m_regionSize(shaper.data().params.poiRegionSize), m_margin(library.maxReach() + 2) {}

std::optional<PlacedStamp> StampPlacer::placementInRegion(i32 rx, i32 rz) const
{
    const u64 key = (static_cast<u64>(static_cast<u32>(rx)) << 32) | static_cast<u32>(rz);
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_cache.find(key); it != m_cache.end()) return it->second;
    }
    auto result = compute(rx, rz); // computed outside the lock; identical if two threads race
    std::lock_guard lock(m_mutex);
    if (m_cache.size() > 8192) m_cache.clear();
    m_cache.emplace(key, result);
    return result;
}

std::vector<PlacedStamp> StampPlacer::placementsTouching(i32 minX, i32 minZ, i32 maxX, i32 maxZ) const
{
    std::vector<PlacedStamp> out;
    for (i32 rz = regionOf(minZ); rz <= regionOf(maxZ); ++rz)
        for (i32 rx = regionOf(minX); rx <= regionOf(maxX); ++rx)
            if (auto p = placementInRegion(rx, rz))
            {
                const i32 r = p->levelingRadius() + 1;
                if (p->minX - r <= maxX && p->minX + p->sizeX + r >= minX && p->minZ - r <= maxZ &&
                    p->minZ + p->sizeZ + r >= minZ)
                    out.push_back(*p);
            }
    return out;
}

std::optional<PlacedStamp> StampPlacer::compute(i32 rx, i32 rz) const
{
    const auto& stamps = m_library.stamps();
    if (stamps.empty()) return std::nullopt;
    const auto& params = m_shaper.data().params;
    const u64 h = gen::hashCoords(m_seed, rx, rz);
    const i32 ox = rx * m_regionSize, oz = rz * m_regionSize;
    const auto& biomes = m_shaper.data().biomes;
    // The biome at the region centre scales the chance of a POI (stamp_density) and each stamp's
    // weight (stamp_weights).
    const int centreBiome = m_shaper.biomeAt(static_cast<float>(ox + m_regionSize / 2), static_cast<float>(oz + m_regionSize / 2));
    const BiomeDef& cb = biomes[static_cast<size_t>(centreBiome)];
    if (gen::hashToUnit(h) >= params.poiDensity * cb.stampDensity) return std::nullopt;
    auto weightOf = [&](const CookedStamp& s)
    {
        float w = s.meta.placement.weight;
        for (const auto& [name, mul] : cb.stampWeights)
            if (name == s.meta.id || name == s.meta.type) w *= mul; // a stamp id or a stamp type
        return w;
    };
    auto allowedIn = [&](const CookedStamp& s, int biome)
    {
        if (s.meta.isDungeonRoom()) return false; // dungeon rooms only appear in dungeon layouts
        const auto& list = s.meta.placement.biomes;
        if (list.empty()) return true;
        return std::find(list.begin(), list.end(), biomes[static_cast<size_t>(biome)].name) != list.end();
    };

    // Pick a stamp eligible for the biome at the region centre.
    float total = 0.0f;
    for (const auto& s : stamps)
        if (allowedIn(s, centreBiome)) total += weightOf(s);
    if (total <= 0.0f) return std::nullopt;
    float pick = gen::hashToUnit(gen::mix64(h ^ 1u)) * total;
    const CookedStamp* chosen = nullptr;
    for (const auto& s : stamps)
    {
        const float w = weightOf(s);
        if (!allowedIn(s, centreBiome) || w <= 0.0f) continue;
        chosen = &s;
        pick -= w;
        if (pick < 0.0f) break;
    }
    if (!chosen) return std::nullopt;

    PlacedStamp p;
    p.stamp = chosen;
    p.regionX = rx;
    p.regionZ = rz;
    p.rotation = static_cast<int>(gen::mix64(h ^ 2u) & 3u);
    p.sizeX = (p.rotation % 2 == 0) ? chosen->meta.size.x : chosen->meta.size.z;
    p.sizeZ = (p.rotation % 2 == 0) ? chosen->meta.size.z : chosen->meta.size.x;

    const i32 spanX = m_regionSize - 2 * m_margin - p.sizeX;
    const i32 spanZ = m_regionSize - 2 * m_margin - p.sizeZ;
    if (spanX <= 0 || spanZ <= 0) return std::nullopt;

    for (u64 attempt = 0; attempt < 8; ++attempt)
    {
        const u64 hc = gen::mix64(h ^ (16u + attempt));
        p.minX = ox + m_margin + static_cast<i32>(hc % static_cast<u64>(spanX));
        p.minZ = oz + m_margin + static_cast<i32>((hc >> 32) % static_cast<u64>(spanZ));

        const int biome = m_shaper.biomeAt(static_cast<float>(p.minX + p.sizeX / 2), static_cast<float>(p.minZ + p.sizeZ / 2));
        if (!allowedIn(*chosen, biome)) continue;

        // Sample the natural terrain over the footprint (every other cell plus the far edges).
        float lo = 1e30f, hi = -1e30f, sum = 0.0f;
        int count = 0;
        auto sampleAt = [&](i32 x, i32 z)
        {
            const float v = m_shaper.naturalHeight(static_cast<float>(x), static_cast<float>(z));
            lo = std::min(lo, v);
            hi = std::max(hi, v);
            sum += v;
            ++count;
        };
        for (i32 z = 0; z < p.sizeZ; z += 2)
            for (i32 x = 0; x < p.sizeX; x += 2) sampleAt(p.minX + x, p.minZ + z);
        sampleAt(p.minX + p.sizeX - 1, p.minZ + p.sizeZ - 1);
        if (hi - lo > static_cast<float>(chosen->meta.placement.maxSlope)) continue;

        p.groundY = static_cast<i32>(std::floor(sum / static_cast<float>(count) + 0.5f));
        const i32 bottom = p.baseY() - chosen->meta.blend.foundationDepth;
        const i32 top = p.baseY() + chosen->meta.size.y;
        if (bottom < kWorldMinY + 2 || top >= kWorldMaxY - 1) continue;
        return p;
    }
    return std::nullopt;
}

} // namespace bq
