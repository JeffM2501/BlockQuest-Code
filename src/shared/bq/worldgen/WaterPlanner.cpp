#include "bq/worldgen/WaterPlanner.h"

#include "bq/worldgen/Noise.h"

#include <algorithm>
#include <cmath>

namespace bq
{

namespace
{

u64 regionKey(i32 rx, i32 rz) { return (static_cast<u64>(static_cast<u32>(rx)) << 32) | static_cast<u32>(rz); }

float smoothstep01(float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Distance from (px, pz) to the segment a-b.
float segmentDistance(const StreamSegment& s, float px, float pz)
{
    const float dx = s.bx - s.ax, dz = s.bz - s.az;
    const float len2 = dx * dx + dz * dz;
    float t = len2 > 0.0f ? ((px - s.ax) * dx + (pz - s.az) * dz) / len2 : 0.0f;
    t = std::clamp(t, 0.0f, 1.0f);
    const float qx = s.ax + dx * t - px, qz = s.az + dz * t - pz;
    return std::sqrt(qx * qx + qz * qz);
}

constexpr float kShoreNoise = 0.3f;  // how far the shore wanders, as a fraction of the radius
constexpr float kFullRim = 2.5f;     // metres outside the shore that are held at level + 1
constexpr float kStreamStep = 4.0f;  // metres between stream path points
constexpr float kPondRadius = 3.5f;

} // namespace

float Lake::reach() const { return radius * (1.0f + kShoreNoise) + kFullRim + 8.0f; }

WaterPlanner::WaterPlanner(u64 seed, const WorldGenData& data, const TerrainShaper& shaper, const StampPlacer& placer)
    : m_seedLake(gen::subSeed(seed, 0x1A4E)), m_seedShore(gen::subSeed(seed, 0x5402E)), m_seedStream(gen::subSeed(seed, 0x572EA)), m_params(data.params.water), m_data(data), m_shaper(shaper), m_placer(placer)
{
    m_maxStreamWidth = m_params.streamWidth;
    m_maxStreamLength = m_params.streamMaxLength;
    for (const auto& b : data.biomes)
    {
        if (b.streamWidth > 0.0f) m_maxStreamWidth = std::max(m_maxStreamWidth, b.streamWidth);
        if (b.streamMaxLength > 0) m_maxStreamLength = std::max(m_maxStreamLength, b.streamMaxLength);
    }
}

float WaterPlanner::landHeight(float x, float z) const { return m_shaper.naturalHeight(x, z); }

float WaterPlanner::shoreNoise(const Lake& l, float x, float z) const
{
    return gen::fbm2(l.shoreSeed, x / 11.0f, z / 11.0f, 3) * kShoreNoise;
}

// ---- lakes ------------------------------------------------------------------------------------

std::optional<Lake> WaterPlanner::lakeInRegion(i32 rx, i32 rz) const
{
    const u64 key = regionKey(rx, rz);
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_lakes.find(key); it != m_lakes.end()) return it->second;
    }
    auto lake = computeLake(rx, rz);
    std::lock_guard lock(m_mutex);
    if (m_lakes.size() > 4096) m_lakes.clear();
    return m_lakes.emplace(key, std::move(lake)).first->second;
}

std::optional<Lake> WaterPlanner::computeLake(i32 rx, i32 rz) const
{
    if (!enabled()) return std::nullopt;
    const auto& p = m_params;
    const u64 h = gen::hashCoords(m_seedLake, rx, rz);
    const float size = static_cast<float>(p.lakeRegion);
    Lake l;
    l.radius = p.lakeRadiusMin + (p.lakeRadiusMax - p.lakeRadiusMin) * gen::hashToUnit(gen::mix64(h ^ 1));
    l.minor = l.radius / (1.0f + 0.9f * gen::hashToUnit(gen::mix64(h ^ 5)));
    const float angle = 3.14159265f * gen::hashToUnit(gen::mix64(h ^ 6));
    l.axisX = std::cos(angle);
    l.axisZ = std::sin(angle);
    const float margin = l.reach();
    l.cx = static_cast<float>(rx) * size + margin + (size - 2.0f * margin) * gen::hashToUnit(gen::mix64(h ^ 2));
    l.cz = static_cast<float>(rz) * size + margin + (size - 2.0f * margin) * gen::hashToUnit(gen::mix64(h ^ 3));
    const int biome = m_shaper.biomeAt(l.cx, l.cz);
    const float chance = p.lakeChance * m_data.biomes[static_cast<size_t>(biome)].lakeWeight;
    if (gen::hashToUnit(h) >= chance) return std::nullopt;

    // The ground around the shore decides the level: a whole block under its lowest point, so the
    // rim only ever has to be raised a little. Too much relief (a hillside) and there's no lake.
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < 24; ++i)
    {
        const float a = static_cast<float>(i) * 0.26179939f; // 2 pi / 24
        const float u = std::cos(a) * l.radius * 1.15f, v = std::sin(a) * l.minor * 1.15f;
        const float s = landHeight(l.cx + u * l.axisX - v * l.axisZ, l.cz + u * l.axisZ + v * l.axisX);
        lo = std::min(lo, s);
        hi = std::max(hi, s);
    }
    if (hi - lo > p.lakeMaxRelief) return std::nullopt;
    l.level = static_cast<i32>(std::floor(lo)) - 1;
    if (l.level < kMinTerrainY + 8) return std::nullopt;
    l.depth = p.lakeDepthMin + static_cast<i32>(gen::mix64(h ^ 4) % static_cast<u64>(p.lakeDepthMax - p.lakeDepthMin + 1));
    l.shoreSeed = gen::mix64(m_seedShore ^ h);

    // Keep clear of POIs: their footprint and leveling band, with a few metres to spare.
    const i32 r = static_cast<i32>(std::ceil(l.reach())) + 4;
    const i32 cx = static_cast<i32>(std::floor(l.cx)), cz = static_cast<i32>(std::floor(l.cz));
    if (!m_placer.placementsTouching(cx - r, cz - r, cx + r, cz + r).empty()) return std::nullopt;
    return l;
}

// ---- streams ----------------------------------------------------------------------------------

const Stream* WaterPlanner::streamInRegion(i32 rx, i32 rz) const
{
    const u64 key = regionKey(rx, rz);
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_streams.find(key); it != m_streams.end()) return it->second ? &*it->second : nullptr;
    }
    auto s = computeStream(rx, rz);
    std::lock_guard lock(m_mutex);
    // Never cleared: pointers into the map are handed out (an unordered_map keeps them stable).
    auto& slot = m_streams.emplace(key, std::move(s)).first->second;
    return slot ? &*slot : nullptr;
}

std::optional<Stream> WaterPlanner::computeStream(i32 rx, i32 rz) const
{
    if (!enabled()) return std::nullopt;
    const auto& p = m_params;
    const u64 h = gen::hashCoords(m_seedStream, rx, rz);
    const float size = static_cast<float>(p.streamRegion);
    float x = static_cast<float>(rx) * size + size * (0.1f + 0.8f * gen::hashToUnit(gen::mix64(h ^ 1)));
    float z = static_cast<float>(rz) * size + size * (0.1f + 0.8f * gen::hashToUnit(gen::mix64(h ^ 2)));
    const int biome = m_shaper.biomeAt(x, z);
    const BiomeDef& bd = m_data.biomes[static_cast<size_t>(biome)];
    if (gen::hashToUnit(h) >= p.streamChance * bd.streamWeight) return std::nullopt;
    // The spring's biome sets the stream's size (biomes.json stream_width / depth / max_length).
    const float width = bd.streamWidth > 0.0f ? bd.streamWidth : p.streamWidth;
    const i32 maxLength = bd.streamMaxLength > 0 ? bd.streamMaxLength : p.streamMaxLength;
    const float seaLevel = m_data.params.seaLevel;
    float height = landHeight(x, z);
    if (height < seaLevel + p.springMinHeight) return std::nullopt;

    auto nearPoi = [&](float px, float pz)
    {
        const i32 ix = static_cast<i32>(std::floor(px)), iz = static_cast<i32>(std::floor(pz));
        const i32 r = static_cast<i32>(std::ceil(width + p.bankWidth)) + 3;
        return !m_placer.placementsTouching(ix - r, iz - r, ix + r, iz + r).empty();
    };
    // The lake (if any) whose water a point is in.
    auto lakeAt = [&](float px, float pz) -> std::optional<Lake>
    {
        const i32 lrx = floorDiv(static_cast<i32>(std::floor(px)), p.lakeRegion), lrz = floorDiv(static_cast<i32>(std::floor(pz)), p.lakeRegion);
        auto l = lakeInRegion(lrx, lrz);
        if (!l) return std::nullopt;
        const float dx = px - l->cx, dz = pz - l->cz;
        const float u = (dx * l->axisX + dz * l->axisZ) / l->radius, v = (dz * l->axisX - dx * l->axisZ) / l->minor;
        if (u * u + v * v < 0.7f) return l;
        return std::nullopt;
    };
    if (nearPoi(x, z) || lakeAt(x, z)) return std::nullopt;

    // Follow the steepest way down in 4 m steps. Each point's water level is a block under the
    // ground there and never higher than the point before (so it steps down in small falls). Small
    // hollows are crossed by cutting a channel (the level holds) instead of ending the stream.
    struct Node { float x, z; i32 level; };
    std::vector<Node> nodes;
    nodes.push_back({x, z, static_cast<i32>(std::floor(height)) - 1});
    Stream s;
    s.width = width;
    s.depth = bd.streamDepth;
    bool ended = false; // reached a lake: no pond
    const int maxSteps = std::max(2, static_cast<int>(static_cast<float>(maxLength) / kStreamStep));
    float dirX = 0.0f, dirZ = 0.0f;
    int climbing = 0;
    for (int step = 0; step < maxSteps; ++step)
    {
        float bestH = 1e9f, bx = x, bz = z;
        for (int i = 0; i < 16; ++i)
        {
            const float a = static_cast<float>(i) * 0.39269908f;
            const float cx = std::cos(a), cz = std::sin(a);
            if (step > 0 && cx * dirX + cz * dirZ < 0.3f) continue; // keep going roughly forward
            const float nx = x + cx * kStreamStep, nz = z + cz * kStreamStep;
            const float nh = landHeight(nx, nz);
            if (nh < bestH)
            {
                bestH = nh;
                bx = nx;
                bz = nz;
            }
        }
        if (bestH > height + 0.02f)
        {
            // Uphill: cut through up to a few metres of rise, then give up in a pond.
            if (++climbing > 4 || bestH > static_cast<float>(nodes.back().level) + 3.0f) break;
        }
        else
        {
            climbing = 0;
        }
        if (nearPoi(bx, bz)) break;
        dirX = (bx - x) / kStreamStep;
        dirZ = (bz - z) / kStreamStep;
        x = bx;
        z = bz;
        height = bestH;
        i32 level = std::min(nodes.back().level, static_cast<i32>(std::floor(height)) - 1);
        if (auto l = lakeAt(x, z))
        {
            nodes.push_back({x, z, std::max(level, l->level)});
            ended = true;
            break;
        }
        nodes.push_back({x, z, level});
    }
    if (nodes.size() < 4) return std::nullopt; // a trickle: not worth a stream

    // Segments: each step carries its start's level for the first half and its end's for the second,
    // so a drop in level is a fall halfway between two points.
    for (size_t i = 0; i + 1 < nodes.size(); ++i)
    {
        const Node& a = nodes[i];
        const Node& b = nodes[i + 1];
        const float mx = (a.x + b.x) * 0.5f, mz = (a.z + b.z) * 0.5f;
        s.segments.push_back({a.x, a.z, mx, mz, a.level});
        s.segments.push_back({mx, mz, b.x, b.z, b.level});
    }
    if (!ended)
    {
        s.pond = true;
        s.pondX = nodes.back().x;
        s.pondZ = nodes.back().z;
        s.pondRadius = kPondRadius;
        s.pondLevel = nodes.back().level;
    }
    const float pad = width + p.bankWidth + kPondRadius + kFullRim + 2.0f;
    s.minX = s.maxX = nodes.front().x;
    s.minZ = s.maxZ = nodes.front().z;
    for (const auto& n : nodes)
    {
        s.minX = std::min(s.minX, n.x);
        s.maxX = std::max(s.maxX, n.x);
        s.minZ = std::min(s.minZ, n.z);
        s.maxZ = std::max(s.maxZ, n.z);
    }
    s.minX -= pad;
    s.minZ -= pad;
    s.maxX += pad;
    s.maxZ += pad;
    return s;
}

// ---- queries ----------------------------------------------------------------------------------

WaterPlanner::Area WaterPlanner::gather(i32 minX, i32 minZ, i32 maxX, i32 maxZ) const
{
    Area area;
    if (!enabled()) return area;
    const auto& p = m_params;
    const i32 lakePad = static_cast<i32>(std::ceil(p.lakeRadiusMax * (1.0f + kShoreNoise) + kFullRim + 10.0f));
    for (i32 rz = floorDiv(minZ - lakePad, p.lakeRegion); rz <= floorDiv(maxZ + lakePad, p.lakeRegion); ++rz)
        for (i32 rx = floorDiv(minX - lakePad, p.lakeRegion); rx <= floorDiv(maxX + lakePad, p.lakeRegion); ++rx)
            if (auto l = lakeInRegion(rx, rz))
            {
                const float r = l->reach();
                if (l->cx + r >= static_cast<float>(minX) && l->cx - r <= static_cast<float>(maxX + 1) && l->cz + r >= static_cast<float>(minZ) &&
                    l->cz - r <= static_cast<float>(maxZ + 1))
                    area.lakes.push_back(*l);
            }
    const i32 streamPad = m_maxStreamLength + static_cast<i32>(std::ceil(m_maxStreamWidth + p.bankWidth + kPondRadius + kFullRim)) + 8;
    for (i32 rz = floorDiv(minZ - streamPad, p.streamRegion); rz <= floorDiv(maxZ + streamPad, p.streamRegion); ++rz)
        for (i32 rx = floorDiv(minX - streamPad, p.streamRegion); rx <= floorDiv(maxX + streamPad, p.streamRegion); ++rx)
            if (const Stream* s = streamInRegion(rx, rz))
                if (s->maxX >= static_cast<float>(minX) && s->minX <= static_cast<float>(maxX + 1) && s->maxZ >= static_cast<float>(minZ) &&
                    s->minZ <= static_cast<float>(maxZ + 1))
                    area.streams.push_back(s);
    return area;
}

i32 WaterPlanner::apply(const Area& area, i32 x, i32 z, float& height, WaterKind* kind) const
{
    if (kind) *kind = WaterKind::None;
    if (area.lakes.empty() && area.streams.empty()) return kNoWater;
    const float px = static_cast<float>(x) + 0.5f, pz = static_cast<float>(z) + 0.5f;

    // Lakes: a bowl inside the shore, a rim held at level + 1 just outside it, then blended away.
    float rimFloor = -1e9f; // a lake's rim nothing else may lower (else the lake would leak)
    for (const auto& l : area.lakes)
    {
        const float dx = px - l.cx, dz = pz - l.cz;
        const float dist = std::sqrt(dx * dx + dz * dz);
        if (dist > l.reach()) continue;
        const float u = (dx * l.axisX + dz * l.axisZ) / l.radius, v = (dz * l.axisX - dx * l.axisZ) / l.minor;
        const float d = std::sqrt(u * u + v * v) + shoreNoise(l, px, pz);
        if (d < 1.0f)
        {
            const i32 depth = std::max(1, static_cast<i32>(std::lround(static_cast<float>(l.depth) * (1.0f - d * d))));
            height = std::min(std::floor(height), static_cast<float>(l.level + 1 - depth));
            if (kind) *kind = WaterKind::Lake;
            return l.level;
        }
        const float e = (d - 1.0f) * l.minor; // metres outside the shore (at least)
        const float rim = static_cast<float>(l.level + 1);
        if (e < kFullRim)
        {
            height = std::max(height, rim);
            rimFloor = rim;
        }
        else if (e < kFullRim + m_params.rimWidth && height < rim)
            height = rim + (height - rim) * smoothstep01((e - kFullRim) / m_params.rimWidth);
        break; // lakes never overlap; a stream may still cut through this rim into the lake (below)
    }

    // Streams: the segment whose water edge is nearest decides; ponds work like small lakes.
    const StreamSegment* best = nullptr;
    const Stream* bestStream = nullptr;
    float bestD = 1e9f; // metres from the nearest water edge (negative inside the water)
    i32 bankFloor = INT_MIN; // the highest water beside this cell: its bank must hold that water too
    for (const Stream* s : area.streams)
    {
        if (px < s->minX || px > s->maxX || pz < s->minZ || pz > s->maxZ) continue;
        if (s->pond)
        {
            const float dx = px - s->pondX, dz = pz - s->pondZ;
            const float d = std::sqrt(dx * dx + dz * dz);
            if (d < s->pondRadius)
            {
                height = std::min(std::floor(height), static_cast<float>(s->pondLevel + 1 - s->depth - (d < s->pondRadius * 0.5f ? 1 : 0)));
                if (kind) *kind = WaterKind::Stream;
                return s->pondLevel;
            }
            if (d < s->pondRadius + kFullRim) height = std::max(height, static_cast<float>(s->pondLevel + 1)); // the stream's channel still cuts in
        }
        for (const auto& seg : s->segments)
        {
            const float d = segmentDistance(seg, px, pz);
            if (d - s->width < bestD)
            {
                bestD = d - s->width;
                best = &seg;
                bestStream = s;
            }
            if (d < s->width + 1.5f) bankFloor = std::max(bankFloor, seg.level + 1);
        }
    }
    if (!best)
    {
        height = std::max(height, rimFloor);
        return kNoWater;
    }
    const float bank = static_cast<float>(best->level + 1);
    if (bestD < 0.0f)
    {
        // stream_depth blocks deep in the middle, tapering to one at the edges (1 = wade across).
        const float w = bestStream->width, c = 1.0f + bestD / w; // 0 at the edge, 1 in the middle
        const i32 depth = std::max(1, static_cast<i32>(std::lround(static_cast<float>(bestStream->depth) * (1.0f - (1.0f - c) * (1.0f - c)))));
        height = std::min(std::floor(height), static_cast<float>(best->level + 1 - depth));
        if (kind) *kind = WaterKind::Stream;
        return best->level;
    }
    if (bestD < m_params.bankWidth)
    {
        // Banks: held at level + 1 by the water, blended back to the land across bank_width.
        const float t = smoothstep01(bestD / m_params.bankWidth);
        height = bank + (height - bank) * t;
    }
    if (bankFloor != INT_MIN) height = std::max(height, static_cast<float>(bankFloor));
    height = std::max(height, rimFloor);
    return kNoWater;
}

} // namespace bq
