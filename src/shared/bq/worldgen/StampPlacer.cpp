#include "bq/worldgen/StampPlacer.h"

#include "bq/core/Hash.h"
#include "bq/world/VoxelShapes.h"
#include "bq/worldgen/Noise.h"
#include "bq/worldgen/TownPlanner.h"

#include <glm/gtc/matrix_transform.hpp>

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

void fromStampLocalF(float lx, float lz, int rotation, i32 sx, i32 sz, float& rx, float& rz)
{
    float w = static_cast<float>(sx), d = static_cast<float>(sz);
    for (int i = 0; i < rotation; ++i)
    {
        const float nx = d - lz, nz = lx;
        lx = nx;
        lz = nz;
        std::swap(w, d);
    }
    rx = lx;
    rz = lz;
}

float wrapYaw(float deg)
{
    float r = std::fmod(deg, 360.0f);
    if (r < 0.0f) r += 360.0f;
    return r;
}

u64 regionKey(i32 rx, i32 rz) { return (static_cast<u64>(static_cast<u32>(rx)) << 32) | static_cast<u32>(rz); }

float centerDistance(const PlacedStamp& a, const PlacedStamp& b)
{
    const float ax = static_cast<float>(a.minX) + static_cast<float>(a.sizeX) * 0.5f;
    const float az = static_cast<float>(a.minZ) + static_cast<float>(a.sizeZ) * 0.5f;
    const float bx = static_cast<float>(b.minX) + static_cast<float>(b.sizeX) * 0.5f;
    const float bz = static_cast<float>(b.minZ) + static_cast<float>(b.sizeZ) * 0.5f;
    return std::hypot(ax - bx, az - bz);
}

float requiredDistance(const PlacedStamp& a, const PlacedStamp& b)
{
    if (!a.stamp || !b.stamp) return 0.0f;
    const auto& pa = a.stamp->meta.placement;
    const auto& pb = b.stamp->meta.placement;
    float req = std::max(pa.minDistance, pb.minDistance);
    for (const auto& [tag, d] : pa.minDistanceFromTags)
        if (b.stamp->meta.hasTag(tag)) req = std::max(req, d);
    for (const auto& [tag, d] : pb.minDistanceFromTags)
        if (a.stamp->meta.hasTag(tag)) req = std::max(req, d);
    return req;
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
    if (!level) return 0.0f;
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

glm::vec3 PlacedStamp::toWorldF(const glm::vec3& local) const
{
    float rx, rz;
    fromStampLocalF(local.x, local.z, rotation, stamp->meta.size.x, stamp->meta.size.z, rx, rz);
    return {static_cast<float>(minX) + rx, static_cast<float>(baseY()) + local.y, static_cast<float>(minZ) + rz};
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

std::vector<WorldZone> PlacedStamp::zones() const
{
    std::vector<WorldZone> out;
    if (!stamp) return out;
    out.reserve(stamp->meta.zones.size());
    for (const auto& z : stamp->meta.zones)
    {
        const glm::ivec3 a = toWorld(z.min), b = toWorld(z.max);
        out.push_back({z.type, glm::min(a, b), glm::max(a, b), z.tag, z.enabled, z.noAggro, z.nonAttackable, z.immobile, z.themeTags, z.singleUse});
    }
    return out;
}

glm::mat4 PlacedStamp::worldMatrix() const
{
    const float sx = static_cast<float>(stamp->meta.size.x);
    const float sz = static_cast<float>(stamp->meta.size.z);
    const int r = ((rotation % 4) + 4) % 4;
    float tx = 0.0f, tz = 0.0f;
    if (r == 1) tx = sz;
    else if (r == 2)
    {
        tx = sx;
        tz = sz;
    }
    else if (r == 3) tz = sx;
    return glm::translate(glm::mat4(1.0f), {static_cast<float>(minX) + tx, static_cast<float>(baseY()), static_cast<float>(minZ) + tz}) *
        glm::rotate(glm::mat4(1.0f), -glm::half_pi<float>() * static_cast<float>(r), glm::vec3(0.0f, 1.0f, 0.0f));
}

std::vector<WorldDecoration> PlacedStamp::decorations() const
{
    std::vector<WorldDecoration> out;
    if (!stamp || stamp->meta.decorations.empty()) return out;
    const glm::mat4 stampW = worldMatrix();
    const auto localMats = evaluateDecorations(stamp->meta.decorations);
    out.reserve(stamp->meta.decorations.size());
    for (size_t i = 0; i < stamp->meta.decorations.size(); ++i)
    {
        const auto& d = stamp->meta.decorations[i];
        WorldDecoration wd;
        wd.model = d.model;
        wd.worldMatrix = stampW * localMats[i];
        float pitch = 0.0f, roll = 0.0f;
        decomposeDecorationMatrix(wd.worldMatrix, wd.pos, wd.yaw, pitch, roll, wd.scale);
        wd.tint = d.tint;
        wd.vfx = d.vfx;
        wd.vfxSocket = d.vfxSocket;
        wd.vfxOffset = d.vfxOffset;
        wd.light = d.light;
        wd.colliders = d.colliders;
        out.push_back(std::move(wd));
    }
    return out;
}

std::vector<WorldVfx> PlacedStamp::vfx() const
{
    std::vector<WorldVfx> out;
    if (!stamp || stamp->meta.vfx.empty()) return out;
    const glm::mat4 stampW = worldMatrix();
    const auto localMats = evaluateDecorations(stamp->meta.decorations);
    out.reserve(stamp->meta.vfx.size());
    for (const auto& v : stamp->meta.vfx)
    {
        WorldVfx wv;
        wv.effect = v.effect;
        const glm::mat4 wm = stampW * evaluateStampVfx(v, localMats);
        float pitch = 0.0f, roll = 0.0f, scale = 1.0f;
        decomposeDecorationMatrix(wm, wv.pos, wv.yaw, pitch, roll, scale);
        wv.tint = v.tint;
        wv.radius = v.radius * scale;
        out.push_back(std::move(wv));
    }
    return out;
}

StampPlacer::StampPlacer(u64 seed, const TerrainShaper& shaper, const StampLibrary& library)
    : m_seed(gen::subSeed(seed, 0x57A3B)), m_shaper(shaper), m_library(library), m_regionSize(shaper.data().params.poiRegionSize), m_margin(library.maxReach() + 2), m_towns(std::make_unique<TownPlanner>(seed, shaper, library, shaper.data().towns, shaper.data().params.towns, m_regionSize))
{
    initConstraints();
    placeUniqueStamps();
}

StampPlacer::~StampPlacer() = default;

void StampPlacer::initConstraints()
{
    for (const auto& s : m_library.stamps())
    {
        if (!s.meta.isStandalonePoi()) continue;
        const auto& p = s.meta.placement;
        if (p.minDistance > 0.0f)
        {
            m_hasDistanceConstraints = true;
            m_maxAnyMinDistance = std::max(m_maxAnyMinDistance, p.minDistance);
        }
        for (const auto& [tag, d] : p.minDistanceFromTags)
        {
            if (d <= 0.0f) continue;
            m_hasDistanceConstraints = true;
            auto& cur = m_maxIncomingTagDistance[tag];
            cur = std::max(cur, d);
        }
    }
}

float StampPlacer::relevantCheckDistance(const CookedStamp& s) const
{
    float d = std::max(s.meta.placement.minDistance, m_maxAnyMinDistance);
    for (const auto& [tag, req] : s.meta.placement.minDistanceFromTags) d = std::max(d, req);
    for (const auto& tag : s.meta.tags)
        if (auto it = m_maxIncomingTagDistance.find(tag); it != m_maxIncomingTagDistance.end()) d = std::max(d, it->second);
    return d;
}

bool StampPlacer::hasHigherPriority(const PlacedStamp& a, const PlacedStamp& b) const
{
    const bool au = a.stamp && a.stamp->meta.placement.unique;
    const bool bu = b.stamp && b.stamp->meta.placement.unique;
    if (au != bu) return au;
    const u64 pa = gen::mix64(gen::hashCoords(m_seed, a.regionX, a.regionZ) ^ 0xD157A4CEULL);
    const u64 pb = gen::mix64(gen::hashCoords(m_seed, b.regionX, b.regionZ) ^ 0xD157A4CEULL);
    if (pa != pb) return pa > pb;
    if (a.regionZ != b.regionZ) return a.regionZ < b.regionZ;
    return a.regionX < b.regionX;
}

std::optional<PlacedStamp> StampPlacer::tryPlaceStampInRegion(const CookedStamp& chosen, i32 rx, i32 rz, u64 h) const
{
    const auto& biomes = m_shaper.data().biomes;
    auto allowedIn = [&](int biome)
    {
        const auto& list = chosen.meta.placement.biomes;
        if (list.empty()) return true;
        return std::find(list.begin(), list.end(), biomes[static_cast<size_t>(biome)].name) != list.end();
    };
    const i32 ox = rx * m_regionSize, oz = rz * m_regionSize;

    PlacedStamp p;
    p.stamp = &chosen;
    p.regionX = rx;
    p.regionZ = rz;
    p.rotation = static_cast<int>(gen::mix64(h ^ 2u) & 3u);
    p.sizeX = (p.rotation % 2 == 0) ? chosen.meta.size.x : chosen.meta.size.z;
    p.sizeZ = (p.rotation % 2 == 0) ? chosen.meta.size.z : chosen.meta.size.x;

    const i32 spanX = m_regionSize - 2 * m_margin - p.sizeX;
    const i32 spanZ = m_regionSize - 2 * m_margin - p.sizeZ;
    if (spanX <= 0 || spanZ <= 0) return std::nullopt;

    for (u64 attempt = 0; attempt < 8; ++attempt)
    {
        const u64 hc = gen::mix64(h ^ (16u + attempt));
        p.minX = ox + m_margin + static_cast<i32>(hc % static_cast<u64>(spanX));
        p.minZ = oz + m_margin + static_cast<i32>((hc >> 32) % static_cast<u64>(spanZ));

        const int biome = m_shaper.biomeAt(static_cast<float>(p.minX + p.sizeX / 2), static_cast<float>(p.minZ + p.sizeZ / 2));
        if (!allowedIn(biome)) continue;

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
        if (hi - lo > static_cast<float>(chosen.meta.placement.maxSlope)) continue;

        p.groundY = static_cast<i32>(std::floor(sum / static_cast<float>(count) + 0.5f));
        const i32 bottom = p.baseY() - chosen.meta.blend.foundationDepth;
        const i32 top = p.baseY() + chosen.meta.size.y;
        if (bottom < kWorldMinY + 2 || top >= kWorldMaxY - 1) continue;
        return p;
    }
    return std::nullopt;
}

void StampPlacer::placeUniqueStamps()
{
    std::vector<const CookedStamp*> uniques;
    for (const auto& s : m_library.stamps())
        if (s.meta.isStandalonePoi() && s.meta.placement.unique) uniques.push_back(&s);
    if (uniques.empty()) return;
    std::sort(uniques.begin(), uniques.end(), [](const CookedStamp* a, const CookedStamp* b)
    { return a->meta.id < b->meta.id; });

    constexpr i32 kMaxSearchRadius = 32;
    for (const CookedStamp* s : uniques)
    {
        const u64 sid = gen::mix64(m_seed ^ fnv1a64(s->meta.id));
        const i32 startRx = static_cast<i32>(sid % 9u) - 4;
        const i32 startRz = static_cast<i32>((sid >> 16) % 9u) - 4;

        bool placed = false;
        for (i32 ring = 0; ring <= kMaxSearchRadius && !placed; ++ring)
        {
            for (i32 dz = -ring; dz <= ring && !placed; ++dz)
            {
                for (i32 dx = -ring; dx <= ring && !placed; ++dx)
                {
                    if (ring > 0 && std::abs(dx) != ring && std::abs(dz) != ring) continue;
                    const i32 rx = startRx + dx, rz = startRz + dz;
                    const u64 key = regionKey(rx, rz);
                    if (m_uniqueByRegion.contains(key)) continue;
                    if (m_towns->coversPoiRegion(rx, rz)) continue;
                    const u64 h = gen::mix64(sid ^ gen::hashCoords(m_seed, rx, rz));
                    auto cand = tryPlaceStampInRegion(*s, rx, rz, h);
                    if (!cand) continue;
                    bool ok = true;
                    for (const auto& existing : m_uniquePlacements)
                    {
                        const float req = requiredDistance(*cand, existing);
                        if (req > 0.0f && centerDistance(*cand, existing) < req)
                        {
                            ok = false;
                            break;
                        }
                    }
                    if (!ok) continue;
                    m_uniquePlacements.push_back(*cand);
                    m_uniqueByRegion.emplace(key, *cand);
                    placed = true;
                }
            }
        }
    }
}

std::optional<PlacedStamp> StampPlacer::rawPlacement(i32 rx, i32 rz) const
{
    const u64 key = regionKey(rx, rz);
    if (auto it = m_uniqueByRegion.find(key); it != m_uniqueByRegion.end()) return it->second;
    if (!m_hasDistanceConstraints) return compute(rx, rz);
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_rawCache.find(key); it != m_rawCache.end()) return it->second;
    }
    auto result = compute(rx, rz);
    std::lock_guard lock(m_mutex);
    if (m_rawCache.size() > 8192) m_rawCache.clear();
    m_rawCache.emplace(key, result);
    return result;
}

std::optional<PlacedStamp> StampPlacer::resolve(i32 rx, i32 rz) const
{
    auto cand = rawPlacement(rx, rz);
    if (!cand) return std::nullopt;
    if (cand->stamp && cand->stamp->meta.placement.unique) return cand;

    const float checkDist = cand->stamp ? relevantCheckDistance(*cand->stamp) : 0.0f;
    if (checkDist <= 0.0f) return cand;

    for (const auto& u : m_uniquePlacements)
    {
        const float req = requiredDistance(*cand, u);
        if (req > 0.0f && centerDistance(*cand, u) < req) return std::nullopt;
    }

    const i32 regionRange = static_cast<i32>(std::ceil(checkDist / static_cast<float>(m_regionSize))) + 1;
    for (i32 nrz = rz - regionRange; nrz <= rz + regionRange; ++nrz)
    {
        for (i32 nrx = rx - regionRange; nrx <= rx + regionRange; ++nrx)
        {
            if (nrx == rx && nrz == rz) continue;
            if (m_uniqueByRegion.contains(regionKey(nrx, nrz))) continue;
            auto other = rawPlacement(nrx, nrz);
            if (!other) continue;
            const float req = requiredDistance(*cand, *other);
            if (req <= 0.0f || centerDistance(*cand, *other) >= req) continue;
            if (!hasHigherPriority(*other, *cand)) continue;
            if (auto resolved = placementInRegion(nrx, nrz); resolved && centerDistance(*cand, *resolved) < requiredDistance(*cand, *resolved))
                return std::nullopt;
        }
    }
    return cand;
}

std::optional<PlacedStamp> StampPlacer::placementInRegion(i32 rx, i32 rz) const
{
    const u64 key = regionKey(rx, rz);
    if (auto it = m_uniqueByRegion.find(key); it != m_uniqueByRegion.end()) return it->second;
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_cache.find(key); it != m_cache.end()) return it->second;
    }
    auto result = m_hasDistanceConstraints ? resolve(rx, rz) : compute(rx, rz); // computed outside the lock; identical if two threads race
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
    if (m_towns->enabled())
        for (const auto& plan : m_towns->plansTouching(minX, minZ, maxX, maxZ))
            for (const auto& p : plan->parts)
            {
                const i32 r = p.levelingRadius() + 1;
                if (p.minX - r <= maxX && p.minX + p.sizeX + r >= minX && p.minZ - r <= maxZ && p.minZ + p.sizeZ + r >= minZ) out.push_back(p);
            }
    return out;
}

std::vector<TownRoad> StampPlacer::roadsTouching(i32 minX, i32 minZ, i32 maxX, i32 maxZ) const
{
    std::vector<TownRoad> out;
    if (!m_towns->enabled()) return out;
    for (const auto& plan : m_towns->plansTouching(minX, minZ, maxX, maxZ))
        for (const auto& r : plan->roads)
        {
            const i32 w = static_cast<i32>(std::ceil(r.halfWidth + 2.5f)) + 1; // with the grading band (gradeTownRoads)
            if (std::min(r.x1, r.x2) - w <= maxX && std::max(r.x1, r.x2) + w >= minX && std::min(r.z1, r.z2) - w <= maxZ && std::max(r.z1, r.z2) + w >= minZ)
                out.push_back(r);
        }
    return out;
}

std::vector<TownMound> StampPlacer::moundsTouching(i32 minX, i32 minZ, i32 maxX, i32 maxZ) const
{
    std::vector<TownMound> out;
    if (!m_towns->enabled()) return out;
    for (const auto& plan : m_towns->plansTouching(minX, minZ, maxX, maxZ))
        for (const auto& m : plan->mounds)
        {
            const i32 r = m.reach();
            if (m.x1 - r <= maxX && m.x2 + r >= minX && m.z1 - r <= maxZ && m.z2 + r >= minZ) out.push_back(m);
        }
    return out;
}

namespace
{
constexpr float kMoundCurve = 0.02f; // the slope steepens by this much per metre out
constexpr float kMoundDrop = 48.0f;  // reach(): how far the hill can fall before it no longer matters
} // namespace

i32 TownMound::reach() const
{
    // slope * d + curve * d^2 = drop
    const float d = (-slope + std::sqrt(slope * slope + 4.0f * kMoundCurve * kMoundDrop)) / (2.0f * kMoundCurve);
    return static_cast<i32>(std::ceil(d)) + 1;
}

float TownMound::heightAt(float x, float z) const
{
    const float dx = std::max({static_cast<float>(x1) - x, 0.0f, x - static_cast<float>(x2 + 1)});
    const float dz = std::max({static_cast<float>(z1) - z, 0.0f, z - static_cast<float>(z2 + 1)});
    const float d = std::sqrt(dx * dx + dz * dz);
    if (d <= 0.0f) return top;
    // A little noise on the slopes (none at the rim), so the hill isn't a perfect cone.
    const float wobble = gen::gradient2(seed, x * 0.11f, z * 0.11f) * 2.0f * std::min(d / 4.0f, 1.0f);
    return top - slope * d - kMoundCurve * d * d + wobble;
}

bool TownMound::cuts(float x, float z, float* approach) const
{
    if (approach) *approach = -1e9f;
    if (open < 0) return false;
    float s = 0.0f, side = 0.0f; // metres out in front of the open face; metres beyond its ends
    if (open == 0 || open == 2)
    {
        s = open == 0 ? static_cast<float>(z1) - z : z - static_cast<float>(z2 + 1);
        side = std::max({static_cast<float>(x1) - x, 0.0f, x - static_cast<float>(x2 + 1)});
    }
    else
    {
        s = open == 3 ? static_cast<float>(x1) - x : x - static_cast<float>(x2 + 1);
        side = std::max({static_cast<float>(z1) - z, 0.0f, z - static_cast<float>(z2 + 1)});
    }
    // A cut as wide as the face (plus a metre each side), flaring out as it leaves the hill.
    if (!(s > 0.0f && s < static_cast<float>(reach()) && side <= 1.0f + 0.8f * s)) return false;
    if (approach && floor) *approach = *floor - std::max(s - 2.0f, 0.0f) / 3.0f - 0.8f * side;
    return true;
}

float applyMounds(float h, const std::vector<TownMound>& mounds, i32 x, i32 z)
{
    if (mounds.empty()) return h;
    const float px = static_cast<float>(x) + 0.5f, pz = static_cast<float>(z) + 0.5f;
    float hill = -1e9f, approach = -1e9f;
    bool cut = false;
    for (const auto& m : mounds)
    {
        float a = -1e9f;
        if (m.cuts(px, pz, &a))
        {
            cut = true;
            approach = std::max(approach, a);
        }
    }
    if (cut) hill = approach; // the cut: no hill, only its approach (if any)
    else
        for (const auto& m : mounds) hill = std::max(hill, m.heightAt(px, pz));
    // A soft maximum: the hill's foot blends into the land around it instead of creasing.
    constexpr float k = 2.0f;
    const float gap = std::abs(hill - h);
    if (gap >= k) return std::max(h, hill);
    return std::max(h, hill) + (k - gap) * (k - gap) / (4.0f * k);
}

float levelHeight(float h, const std::vector<PlacedStamp>& placements, i32 x, i32 z, bool* noRamps)
{
    // The common case (one ordinary POI) keeps the exact arithmetic it always had.
    const PlacedStamp* only = nullptr;
    float onlyW = 0.0f;
    int count = 0;
    float maxW = 0.0f, sumW = 0.0f, sumG = 0.0f;
    const PlacedStamp* inside = nullptr;
    for (const auto& p : placements)
    {
        const float w = p.blendWeight(x, z);
        if (w <= 0.0f) continue;
        if (noRamps && !p.stamp->meta.blend.useRamps) *noRamps = true;
        if (w >= 1.0f && !inside) inside = &p;
        only = &p;
        onlyW = w;
        ++count;
        const float w4 = w * w * w * w; // sharpen, so the nearest part dominates
        maxW = std::max(maxW, w);
        sumW += w4;
        sumG += w4 * static_cast<float>(p.groundY);
    }
    if (count == 0) return h;
    if (count == 1) return h + (static_cast<float>(only->groundY) - h) * onlyW;
    if (inside) return static_cast<float>(inside->groundY); // inside a footprint: exact
    return h + (sumG / sumW - h) * maxW;
}

std::optional<PlacedStamp> StampPlacer::compute(i32 rx, i32 rz) const
{
    const auto& stamps = m_library.stamps();
    if (stamps.empty()) return std::nullopt;
    if (m_towns->coversPoiRegion(rx, rz)) return std::nullopt; // a town stands here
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
        if (!s.meta.isStandalonePoi()) return false; // dungeon rooms and town parts only appear in their layouts
        if (s.meta.placement.unique) return false;   // unique stamps are placed once by placeUniqueStamps()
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
    return tryPlaceStampInRegion(*chosen, rx, rz, h);
}

} // namespace bq
