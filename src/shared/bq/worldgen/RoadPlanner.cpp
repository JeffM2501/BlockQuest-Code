#include "bq/worldgen/RoadPlanner.h"

#include "bq/core/Clock.h"
#include "bq/core/Log.h"
#include "bq/worldgen/TownPlanner.h"

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <format>
#include <functional>
#include <limits>
#include <queue>
#include <thread>

namespace bq
{

namespace
{

constexpr i32 kTile = 256;           // metres per road tile (the roads whose window touches it are listed)
constexpr float kPointStep = 2.0f;   // metres between centre-line points
constexpr u32 kSpanPoints = 16;      // points per bounding box
constexpr float kBlockMargin = 2.0f; // metres kept clear around POIs and town parts
constexpr float kSqrt2 = 1.41421356f;
constexpr float kNoY = std::numeric_limits<float>::quiet_NaN();

float smooth01(float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Distance from a point to the segment a-b; *t is where along it the nearest point lies (0..1).
float segDistance(float px, float pz, float ax, float az, float bx, float bz, float* t)
{
    const float dx = bx - ax, dz = bz - az;
    const float len2 = dx * dx + dz * dz;
    float u = len2 > 0.0f ? ((px - ax) * dx + (pz - az) * dz) / len2 : 0.0f;
    u = std::clamp(u, 0.0f, 1.0f);
    const float ex = px - (ax + u * dx), ez = pz - (az + u * dz);
    if (t) *t = u;
    return std::sqrt(ex * ex + ez * ez);
}

float dist(float ax, float az, float bx, float bz)
{
    const float dx = bx - ax, dz = bz - az;
    return std::sqrt(dx * dx + dz * dz);
}

bool before(i32 ax, i32 az, i32 bx, i32 bz) { return az != bz ? az < bz : ax < bx; }

struct Pt
{
    float x = 0.0f, z = 0.0f;
};

// Corner cutting (Chaikin), ends kept.
std::vector<Pt> chaikin(std::vector<Pt> p, int iterations)
{
    for (int it = 0; it < iterations && p.size() > 2; ++it)
    {
        std::vector<Pt> q;
        q.reserve(p.size() * 2);
        q.push_back(p.front());
        for (size_t k = 0; k + 1 < p.size(); ++k)
        {
            const Pt a = p[k], b = p[k + 1];
            if (k > 0) q.push_back({a.x * 0.75f + b.x * 0.25f, a.z * 0.75f + b.z * 0.25f});
            if (k + 2 < p.size()) q.push_back({a.x * 0.25f + b.x * 0.75f, a.z * 0.25f + b.z * 0.75f});
        }
        q.push_back(p.back());
        p = std::move(q);
    }
    return p;
}

// Points every `step` metres along a polyline (ends kept); `arc` gets each one's distance along it.
std::vector<Pt> resample(const std::vector<Pt>& p, float step, std::vector<float>& arc)
{
    std::vector<Pt> out;
    arc.clear();
    if (p.empty()) return out;
    out.push_back(p.front());
    arc.push_back(0.0f);
    float along = 0.0f, next = step;
    for (size_t k = 0; k + 1 < p.size(); ++k)
    {
        const float len = dist(p[k].x, p[k].z, p[k + 1].x, p[k + 1].z);
        while (len > 0.0f && next < along + len)
        {
            const float t = (next - along) / len;
            out.push_back({p[k].x + (p[k + 1].x - p[k].x) * t, p[k].z + (p[k + 1].z - p[k].z) * t});
            arc.push_back(next);
            next += step;
        }
        along += len;
    }
    if (along - arc.back() > step * 0.25f)
    {
        out.push_back(p.back());
        arc.push_back(along);
    }
    else
    {
        out.back() = p.back();
        arc.back() = along;
    }
    return out;
}

} // namespace

Bridge::Cells Bridge::cells() const
{
    Cells c;
    const float a0 = alongX() ? std::min(ax, bx) : std::min(az, bz), a1 = alongX() ? std::max(ax, bx) : std::max(az, bz);
    const float mid = alongX() ? az : ax;
    c.along0 = static_cast<i32>(std::floor(a0));
    c.along1 = static_cast<i32>(std::floor(a1));
    c.across0 = static_cast<i32>(std::floor(mid - halfWidth + 0.5f));
    c.across1 = static_cast<i32>(std::floor(mid + halfWidth - 0.5f));
    return c;
}

// The search grid of one route: a cell per `cell` metres over its window.
struct RoadPlanner::Grid
{
    static constexpr u8 kBlocked = 1, kStream = 2, kTownRoad = 4, kExistingRoad = 8;
    float x0 = 0.0f, z0 = 0.0f, cell = 8.0f;
    i32 nx = 0, nz = 0;
    std::vector<u8> flags;
    std::vector<float> height; // natural height at the cell centres, NaN until asked

    i32 cx(float x) const { return static_cast<i32>(std::floor((x - x0) / cell)); }
    i32 cz(float z) const { return static_cast<i32>(std::floor((z - z0) / cell)); }
    bool in(i32 ix, i32 iz) const { return ix >= 0 && iz >= 0 && ix < nx && iz < nz; }
    size_t at(i32 ix, i32 iz) const { return static_cast<size_t>(iz) * static_cast<size_t>(nx) + static_cast<size_t>(ix); }
    float centreX(i32 ix) const { return x0 + (static_cast<float>(ix) + 0.5f) * cell; }
    float centreZ(i32 iz) const { return z0 + (static_cast<float>(iz) + 0.5f) * cell; }
    // Every cell overlapping the rectangle gets `set` and loses `clear`.
    void mark(float minX, float minZ, float maxX, float maxZ, u8 set, u8 clear)
    {
        const i32 ix0 = std::max(0, cx(minX)), ix1 = std::min(nx - 1, cx(maxX));
        const i32 iz0 = std::max(0, cz(minZ)), iz1 = std::min(nz - 1, cz(maxZ));
        for (i32 iz = iz0; iz <= iz1; ++iz)
            for (i32 ix = ix0; ix <= ix1; ++ix)
            {
                u8& f = flags[at(ix, iz)];
                f = static_cast<u8>((f | set) & ~clear);
            }
    }
    void markPoint(float x, float z, u8 set, u8 clear)
    {
        const i32 ix = cx(x), iz = cz(z);
        if (!in(ix, iz)) return;
        u8& f = flags[at(ix, iz)];
        f = static_cast<u8>((f | set) & ~clear);
    }
};

RoadPlanner::RoadPlanner(const WorldGenData& data, const TerrainShaper& shaper, const StampPlacer& placer, const WaterPlanner& water)
    : m_params(data.params.roads), m_data(data), m_shaper(shaper), m_placer(placer), m_water(water)
{
}

MaterialId RoadPlanner::blockFor(int biome) const
{
    const auto& by = m_params.blockByBiome;
    return biome >= 0 && static_cast<size_t>(biome) < by.size() ? by[static_cast<size_t>(biome)] : m_params.blockId;
}

float RoadPlanner::landAt(float x, float z) const
{
    const i32 ix = static_cast<i32>(std::floor(x)), iz = static_cast<i32>(std::floor(z));
    const float h = m_shaper.naturalHeight(static_cast<float>(ix), static_cast<float>(iz));
    const auto placements = m_placer.placementsTouching(ix, iz, ix, iz);
    const float shaped = applyMounds(levelHeight(h, placements, ix, iz), m_placer.moundsTouching(ix, iz, ix, iz), ix, iz);
    return gradeTownRoads(shaped, m_placer.roadsTouching(ix, iz, ix, iz), placements, ix, iz);
}

RoadPlanner::Window RoadPlanner::townWindow(float ax, float az, float bx, float bz, float radius) const
{
    const float m = std::max(160.0f, 0.35f * dist(ax, az, bx, bz)) + radius;
    return {std::min(ax, bx) - m, std::min(az, bz) - m, std::max(ax, bx) + m, std::max(az, bz) + m};
}

RoadPlanner::Window RoadPlanner::spurExtent(float cx, float cz) const
{
    const float e = 1.35f * m_params.poiReach + 96.0f;
    return {cx - e, cz - e, cx + e, cz + e};
}

std::vector<std::pair<i32, i32>> RoadPlanner::townLinks(i32 trx, i32 trz) const
{
    if (!enabled() || m_params.townLinks <= 0) return {};
    const auto& towns = m_placer.towns();
    if (!towns.enabled()) return {};
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_links.find({trx, trz}); it != m_links.end()) return it->second;
    }
    std::vector<std::pair<i32, i32>> out;
    if (auto me = towns.siteInRegion(trx, trz))
    {
        struct Near
        {
            float d2;
            i32 rx, rz;
        };
        std::vector<Near> near;
        const i32 n = static_cast<i32>(std::ceil(m_params.townReach / static_cast<float>(towns.regionSize()))) + 1;
        for (i32 rz = trz - n; rz <= trz + n; ++rz)
            for (i32 rx = trx - n; rx <= trx + n; ++rx)
            {
                if (rx == trx && rz == trz) continue;
                auto s = towns.siteInRegion(rx, rz);
                if (!s) continue;
                const float dx = static_cast<float>(s->centerX - me->centerX), dz = static_cast<float>(s->centerZ - me->centerZ);
                const float d2 = dx * dx + dz * dz;
                if (d2 <= m_params.townReach * m_params.townReach) near.push_back({d2, rx, rz});
            }
        std::sort(near.begin(), near.end(), [](const Near& a, const Near& b)
        { return a.d2 != b.d2 ? a.d2 < b.d2 : before(a.rx, a.rz, b.rx, b.rz); });
        for (size_t i = 0; i < near.size() && i < static_cast<size_t>(m_params.townLinks); ++i) out.emplace_back(near[i].rx, near[i].rz);
    }
    std::lock_guard lock(m_mutex);
    if (m_links.size() > 4096) m_links.clear();
    m_links.emplace(std::make_pair(trx, trz), out);
    return out;
}

std::vector<RoadPlanner::Key> RoadPlanner::tile(i32 tx, i32 tz) const
{
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_tiles.find({tx, tz}); it != m_tiles.end()) return it->second;
    }
    std::vector<Key> keys;
    const float pad = m_params.halfWidth + m_params.band + 2.0f;
    const float x0 = static_cast<float>(tx * kTile) - pad, z0 = static_cast<float>(tz * kTile) - pad;
    const float x1 = static_cast<float>((tx + 1) * kTile) + pad, z1 = static_cast<float>((tz + 1) * kTile) + pad;

    // Town to town: every link whose search window touches the tile.
    const auto& towns = m_placer.towns();
    if (towns.enabled() && m_params.townLinks > 0 && m_params.townReach > 0.0f)
    {
        const float out = m_params.townReach * 1.35f + 160.0f + static_cast<float>(towns.regionSize());
        for (i32 rz = towns.regionOf(static_cast<i32>(std::floor(z0 - out))); rz <= towns.regionOf(static_cast<i32>(std::ceil(z1 + out))); ++rz)
            for (i32 rx = towns.regionOf(static_cast<i32>(std::floor(x0 - out))); rx <= towns.regionOf(static_cast<i32>(std::ceil(x1 + out))); ++rx)
            {
                auto a = towns.siteInRegion(rx, rz);
                if (!a) continue;
                for (const auto& [bx, bz] : townLinks(rx, rz))
                {
                    const Key k = before(rx, rz, bx, bz) ? Key{0, rx, rz, bx, bz} : Key{0, bx, bz, rx, rz};
                    if (std::find(keys.begin(), keys.end(), k) != keys.end()) continue;
                    auto b = towns.siteInRegion(bx, bz);
                    if (!b) continue;
                    const Window w = townWindow(static_cast<float>(a->centerX), static_cast<float>(a->centerZ), static_cast<float>(b->centerX),
                        static_cast<float>(b->centerZ), static_cast<float>(std::max(a->radius, b->radius)));
                    if (w.touches(x0, z0, x1, z1)) keys.push_back(k);
                }
            }
    }
    // POI spurs whose reach touches the tile.
    if (!m_params.poiTypes.empty() && m_params.poiReach > 0.0f)
    {
        const float e = 1.35f * m_params.poiReach + 96.0f;
        for (i32 rz = m_placer.regionOf(static_cast<i32>(std::floor(z0 - e))); rz <= m_placer.regionOf(static_cast<i32>(std::ceil(z1 + e))); ++rz)
            for (i32 rx = m_placer.regionOf(static_cast<i32>(std::floor(x0 - e))); rx <= m_placer.regionOf(static_cast<i32>(std::ceil(x1 + e))); ++rx)
            {
                auto p = m_placer.placementInRegion(rx, rz);
                if (!p || std::find(m_params.poiTypes.begin(), m_params.poiTypes.end(), p->stamp->meta.type) == m_params.poiTypes.end()) continue;
                const float cx = static_cast<float>(p->minX) + static_cast<float>(p->sizeX) * 0.5f;
                const float cz = static_cast<float>(p->minZ) + static_cast<float>(p->sizeZ) * 0.5f;
                if (spurExtent(cx, cz).touches(x0, z0, x1, z1)) keys.push_back({1, rx, rz, 0, 0});
            }
    }
    std::lock_guard lock(m_mutex);
    if (m_tiles.size() > 4096) m_tiles.clear();
    m_tiles.emplace(std::make_pair(tx, tz), keys);
    return keys;
}

std::shared_ptr<const std::vector<std::shared_ptr<const Road>>> RoadPlanner::tileRoads(i32 tx, i32 tz) const
{
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_tileRoads.find({tx, tz}); it != m_tileRoads.end()) return it->second;
    }
    auto roads = std::make_shared<std::vector<std::shared_ptr<const Road>>>();
    const std::vector<Key> keys = tile(tx, tz);
    warm(keys);
    for (const Key& k : keys)
        if (auto r = road(k); !r->points.empty()) roads->push_back(std::move(r));
    std::lock_guard lock(m_mutex);
    if (m_tileRoads.size() > 4096) m_tileRoads.clear();
    m_tileRoads.emplace(std::make_pair(tx, tz), roads);
    return roads;
}

std::shared_ptr<const Road> RoadPlanner::road(const Key& key) const
{
    std::shared_future<std::shared_ptr<const Road>> future;
    std::promise<std::shared_ptr<const Road>> promise;
    bool mine = false;
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_roads.find(key); it != m_roads.end()) future = it->second;
        else
        {
            if (m_roads.size() > 4096) m_roads.clear(); // holders keep their roads alive
            future = promise.get_future().share();
            m_roads.emplace(key, future);
            mine = true;
        }
    }
    if (mine)
    {
        const auto start = Clock::now();
        std::shared_ptr<const Road> r;
        try
        {
            r = key[0] == 0 ? computeTownRoad(key) : computeSpur(key);
        }
        catch (...)
        {
            promise.set_exception(std::current_exception());
            throw;
        }
        if (r && !r->points.empty())
        {
            BQ_LOG_DEBUG("roads", "{} -> {}: {:.0f} m, {} bridge(s), {} ford(s), {:.0f} ms", r->from, r->to, r->length, r->bridges.size(), r->fords,
                secondsSince(start) * 1000.0);
            for (const auto& b : r->bridges)
                BQ_LOG_DEBUG("roads", "  bridge at {:.0f}, {:.0f}: {:.0f} m along {}, deck at y {}", (b.ax + b.bx) * 0.5f, (b.az + b.bz) * 0.5f,
                    std::abs(b.bx - b.ax) + std::abs(b.bz - b.az), b.alongX() ? "x" : "z", b.deckY);
        }
        promise.set_value(r);
    }
    return future.get();
}

void RoadPlanner::warm(const std::vector<Key>& keys) const
{
    // Planning a road plans the lower-tier roads it may merge onto first, so the first request near
    // a spot can need dozens. Helpers are capped across all callers; past the cap, roads are planned
    // on the calling thread. Two threads asking for one road share its future (road()).
    static std::atomic<i32> helpers{0};
    const i32 cap = static_cast<i32>(std::max(2u, std::thread::hardware_concurrency()));
    std::atomic<size_t> next{0};
    auto work = [&]
    {
        for (size_t i; (i = next++) < keys.size();)
        {
            try
            {
                road(keys[i]);
            }
            catch (...)
            {
                // The caller asks for the road again and gets the error then.
            }
        }
    };
    std::vector<std::thread> threads;
    while (threads.size() + 1 < keys.size())
    {
        if (helpers.fetch_add(1) >= cap)
        {
            --helpers;
            break;
        }
        threads.emplace_back([&]
        {
            work();
            --helpers;
        });
    }
    work();
    for (auto& t : threads) t.join();
}

std::pair<float, float> RoadPlanner::gate(const TownPlan& plan, float towardX, float towardZ)
{
    const float cx = static_cast<float>(plan.site.centerX), cz = static_cast<float>(plan.site.centerZ);
    float dx = towardX - cx, dz = towardZ - cz;
    const float len = std::sqrt(dx * dx + dz * dz);
    if (len > 0.0f)
    {
        dx /= len;
        dz /= len;
    }
    bool found = false;
    float best = 0.0f, bx = cx, bz = cz;
    for (const auto& r : plan.roads)
    {
        if (r.rect) continue;
        for (const auto& [x, z] : {std::pair{r.x1, r.z1}, std::pair{r.x2, r.z2}})
        {
            const float px = static_cast<float>(x) + 0.5f, pz = static_cast<float>(z) + 0.5f;
            const float s = (px - cx) * dx + (pz - cz) * dz;
            if (!found || s > best || (s == best && before(x, z, static_cast<i32>(std::floor(bx)), static_cast<i32>(std::floor(bz)))))
            {
                found = true;
                best = s;
                bx = px;
                bz = pz;
            }
        }
    }
    if (!found)
    {
        bx = cx + dx * static_cast<float>(plan.site.radius);
        bz = cz + dz * static_cast<float>(plan.site.radius);
    }
    return {bx, bz};
}

static i32 townRoadTier(const TownSite& a, const TownSite& b, const std::array<i32, 5>& key)
{
    const double dx = static_cast<double>(b.centerX) - static_cast<double>(a.centerX);
    const double dz = static_cast<double>(b.centerZ) - static_cast<double>(a.centerZ);
    const i32 bucket = std::sqrt(dx * dx + dz * dz) < 900.0 ? 0 : 1;
    const u32 h = static_cast<u32>(key[1] * 73856093 ^ key[2] * 19349663 ^ key[3] * 83492791 ^ key[4] * 2971215073u);
    return bucket * 4 + static_cast<i32>(h & 3u);
}

static i32 spurTier(const std::array<i32, 5>& key) { return ((key[1] & 1) << 1) | (key[2] & 1); }

std::shared_ptr<const Road> RoadPlanner::computeTownRoad(const Key& key) const
{
    const auto& towns = m_placer.towns();
    auto a = towns.siteInRegion(key[1], key[2]), b = towns.siteInRegion(key[3], key[4]);
    auto pa = a ? towns.planInRegion(key[1], key[2]) : nullptr, pb = b ? towns.planInRegion(key[3], key[4]) : nullptr;
    if (!pa || !pa->ok() || !pb || !pb->ok()) return std::make_shared<Road>();
    const auto [ax, az] = gate(*pa, static_cast<float>(b->centerX), static_cast<float>(b->centerZ));
    const auto [bx, bz] = gate(*pb, static_cast<float>(a->centerX), static_cast<float>(a->centerZ));
    const Window w = townWindow(static_cast<float>(a->centerX), static_cast<float>(a->centerZ), static_cast<float>(b->centerX),
        static_cast<float>(b->centerZ), static_cast<float>(std::max(a->radius, b->radius)));

    // Shorter-tier town-to-town roads are planned first (bounded 0..15) so longer or parallel
    // roads can merge onto them without unbounded recursion across the world.
    const i32 myTier = townRoadTier(*a, *b, key);
    std::vector<Key> seen;
    std::vector<std::shared_ptr<const Road>> existing;
    if (myTier > 0)
    {
        std::vector<Key> lower;
        for (i32 tz = floorDiv(static_cast<i32>(std::floor(w.minZ)), kTile); tz <= floorDiv(static_cast<i32>(std::ceil(w.maxZ)), kTile); ++tz)
            for (i32 tx = floorDiv(static_cast<i32>(std::floor(w.minX)), kTile); tx <= floorDiv(static_cast<i32>(std::ceil(w.maxX)), kTile); ++tx)
                for (const Key& k : tile(tx, tz))
                {
                    if (k[0] != 0 || k == key || std::find(seen.begin(), seen.end(), k) != seen.end()) continue;
                    seen.push_back(k);
                    auto ka = towns.siteInRegion(k[1], k[2]), kb = towns.siteInRegion(k[3], k[4]);
                    if (!ka || !kb) continue;
                    if (townRoadTier(*ka, *kb, k) >= myTier) continue;
                    const Window kw = townWindow(static_cast<float>(ka->centerX), static_cast<float>(ka->centerZ), static_cast<float>(kb->centerX),
                        static_cast<float>(kb->centerZ), static_cast<float>(std::max(ka->radius, kb->radius)));
                    if (!kw.touches(w.minX, w.minZ, w.maxX, w.maxZ)) continue;
                    lower.push_back(k);
                }
        warm(lower);
        for (const Key& k : lower)
            if (auto er = road(k); er && !er->points.empty()) existing.push_back(std::move(er));
    }

    auto r = build(ax, az, bx, bz, kNoY, w, 8.0f, existing);
    r->from = a->name;
    r->to = b->name;
    return r;
}

std::shared_ptr<const Road> RoadPlanner::computeSpur(const Key& key) const
{
    auto p = m_placer.placementInRegion(key[1], key[2]);
    if (!p) return std::make_shared<Road>();
    const float cx = static_cast<float>(p->minX) + static_cast<float>(p->sizeX) * 0.5f;
    const float cz = static_cast<float>(p->minZ) + static_cast<float>(p->sizeZ) * 0.5f;
    const float reach = m_params.poiReach;

    // The nearest point of a town-to-town road (or earlier spur, off bridges), or of a town's gate, within reach.
    bool found = false;
    float best = reach, tx = 0.0f, tz = 0.0f, ty = kNoY;
    std::string to;
    std::vector<Key> seen;
    std::vector<std::shared_ptr<const Road>> existing;
    const i32 mySpurTier = spurTier(key);
    std::vector<Key> near; // the roads to join, in the order they're considered
    for (i32 kz = static_cast<i32>(std::floor((cz - reach) / kTile)); kz <= static_cast<i32>(std::floor((cz + reach) / kTile)); ++kz)
        for (i32 kx = static_cast<i32>(std::floor((cx - reach) / kTile)); kx <= static_cast<i32>(std::floor((cx + reach) / kTile)); ++kx)
            for (const Key& k : tile(kx, kz))
            {
                if ((k[0] != 0 && !(k[0] == 1 && spurTier(k) < mySpurTier)) || std::find(seen.begin(), seen.end(), k) != seen.end()) continue;
                seen.push_back(k);
                if (k[0] == 1)
                {
                    if (auto op = m_placer.placementInRegion(k[1], k[2]))
                    {
                        const float ocx = static_cast<float>(op->minX) + static_cast<float>(op->sizeX) * 0.5f;
                        const float ocz = static_cast<float>(op->minZ) + static_cast<float>(op->sizeZ) * 0.5f;
                        if (dist(ocx, ocz, cx, cz) > 2.0f * reach) continue;
                    }
                }
                near.push_back(k);
            }
    warm(near);
    for (const Key& k : near)
    {
        const auto r = road(k);
        if (!r || r->points.empty()) continue;
        existing.push_back(r);
        for (const auto& pt : r->points)
        {
            const float d = dist(pt.x, pt.z, cx, cz);
            if (d >= best) continue;
            bool onBridge = false;
            for (const auto& br : r->bridges)
                onBridge = onBridge || (pt.x >= std::min(br.ax, br.bx) - 6.0f && pt.x <= std::max(br.ax, br.bx) + 6.0f && pt.z >= std::min(br.az, br.bz) - 6.0f && pt.z <= std::max(br.az, br.bz) + 6.0f);
            if (onBridge) continue;
            found = true;
            best = d;
            tx = pt.x;
            tz = pt.z;
            ty = pt.y;
            to = r->spur ? r->from : (r->from + " - " + r->to);
        }
    }
    const auto& towns = m_placer.towns();
    if (towns.enabled())
    {
        const float out = reach + static_cast<float>(towns.regionSize());
        for (i32 rz = towns.regionOf(static_cast<i32>(std::floor(cz - out))); rz <= towns.regionOf(static_cast<i32>(std::ceil(cz + out))); ++rz)
            for (i32 rx = towns.regionOf(static_cast<i32>(std::floor(cx - out))); rx <= towns.regionOf(static_cast<i32>(std::ceil(cx + out))); ++rx)
            {
                auto s = towns.siteInRegion(rx, rz);
                if (!s || dist(static_cast<float>(s->centerX), static_cast<float>(s->centerZ), cx, cz) - static_cast<float>(s->radius) > best) continue;
                auto plan = towns.planInRegion(rx, rz);
                if (!plan || !plan->ok()) continue;
                const auto [gx, gz] = gate(*plan, cx, cz);
                const float d = dist(gx, gz, cx, cz);
                if (d >= best) continue;
                found = true;
                best = d;
                tx = gx;
                tz = gz;
                ty = kNoY;
                to = s->name;
            }
    }
    if (!found) return std::make_shared<Road>();

    // Leave from the middle of the POI's side facing the target.
    const float fx0 = static_cast<float>(p->minX), fz0 = static_cast<float>(p->minZ);
    const float fx1 = fx0 + static_cast<float>(p->sizeX), fz1 = fz0 + static_cast<float>(p->sizeZ);
    float sx = cx, sz = cz;
    if (std::abs(tx - cx) >= std::abs(tz - cz)) sx = tx > cx ? fx1 + 1.5f : fx0 - 1.5f;
    else sz = tz > cz ? fz1 + 1.5f : fz0 - 1.5f;
    const float m = std::max(48.0f, 0.35f * dist(sx, sz, tx, tz));
    const Window ext = spurExtent(cx, cz);
    const Window w{std::max(ext.minX, std::min(sx, tx) - m), std::max(ext.minZ, std::min(sz, tz) - m), std::min(ext.maxX, std::max(sx, tx) + m),
        std::min(ext.maxZ, std::max(sz, tz) + m)};
    auto r = build(sx, sz, tx, tz, ty, w, 4.0f, existing);
    r->spur = true;
    r->from = p->stamp->meta.id + std::format(" at {}, {}", static_cast<i32>(cx), static_cast<i32>(cz));
    r->to = to;
    return r;
}

std::shared_ptr<Road> RoadPlanner::build(float sx, float sz, float ex, float ez, float endY, const Window& w, float cell,
    const std::vector<std::shared_ptr<const Road>>& existingRoads) const
{
    auto road = std::make_shared<Road>();
    road->halfWidth = m_params.halfWidth;

    // ---- The grid: POIs, town parts and lakes blocked, streams marked, town roads open and cheap -----
    Grid g;
    g.cell = cell;
    g.x0 = w.minX;
    g.z0 = w.minZ;
    g.nx = std::max(1, static_cast<i32>(std::ceil((w.maxX - w.minX) / cell)));
    g.nz = std::max(1, static_cast<i32>(std::ceil((w.maxZ - w.minZ) / cell)));
    if (static_cast<size_t>(g.nx) * static_cast<size_t>(g.nz) > 600000) return road;
    g.flags.assign(static_cast<size_t>(g.nx) * static_cast<size_t>(g.nz), 0);
    g.height.assign(g.flags.size(), kNoY);
    const i32 wx0 = static_cast<i32>(std::floor(w.minX)), wz0 = static_cast<i32>(std::floor(w.minZ));
    const i32 wx1 = static_cast<i32>(std::ceil(w.maxX)), wz1 = static_cast<i32>(std::ceil(w.maxZ));
    for (const auto& p : m_placer.placementsTouching(wx0, wz0, wx1, wz1))
    {
        if (!p.level) continue; // underground town parts leave the surface alone
        g.mark(static_cast<float>(p.minX) - kBlockMargin, static_cast<float>(p.minZ) - kBlockMargin, static_cast<float>(p.minX + p.sizeX) + kBlockMargin,
            static_cast<float>(p.minZ + p.sizeZ) + kBlockMargin, Grid::kBlocked, 0);
    }
    const auto water = m_water.gather(wx0, wz0, wx1, wz1);
    auto blockCircle = [&](float x, float z, float r)
    {
        const i32 ix0 = std::max(0, g.cx(x - r)), ix1 = std::min(g.nx - 1, g.cx(x + r));
        const i32 iz0 = std::max(0, g.cz(z - r)), iz1 = std::min(g.nz - 1, g.cz(z + r));
        for (i32 iz = iz0; iz <= iz1; ++iz)
            for (i32 ix = ix0; ix <= ix1; ++ix)
            {
                // Blocked when any part of the cell is within r.
                const float qx = std::clamp(x, g.centreX(ix) - cell * 0.5f, g.centreX(ix) + cell * 0.5f);
                const float qz = std::clamp(z, g.centreZ(iz) - cell * 0.5f, g.centreZ(iz) + cell * 0.5f);
                if (dist(qx, qz, x, z) <= r) g.flags[g.at(ix, iz)] |= Grid::kBlocked;
            }
    };
    for (const auto& l : water.lakes) blockCircle(l.cx, l.cz, l.reach());
    for (const Stream* s : water.streams)
    {
        for (const auto& seg : s->segments)
        {
            const float len = dist(seg.ax, seg.az, seg.bx, seg.bz);
            const i32 steps = std::max(1, static_cast<i32>(std::ceil(len)));
            for (i32 k = 0; k <= steps; ++k)
            {
                const float t = static_cast<float>(k) / static_cast<float>(steps);
                g.markPoint(seg.ax + (seg.bx - seg.ax) * t, seg.az + (seg.bz - seg.az) * t, Grid::kStream, 0);
            }
        }
        if (s->pond) blockCircle(s->pondX, s->pondZ, s->pondRadius + 2.0f);
    }
    for (const auto& r : m_placer.roadsTouching(wx0, wz0, wx1, wz1))
    {
        const float x1 = static_cast<float>(r.x1) + 0.5f, z1 = static_cast<float>(r.z1) + 0.5f;
        const float x2 = static_cast<float>(r.x2) + 0.5f, z2 = static_cast<float>(r.z2) + 0.5f;
        if (r.rect)
        {
            g.mark(std::min(x1, x2), std::min(z1, z2), std::max(x1, x2), std::max(z1, z2), Grid::kTownRoad, Grid::kBlocked);
            continue;
        }
        const float len = dist(x1, z1, x2, z2);
        const i32 steps = std::max(1, static_cast<i32>(std::ceil(len / (cell * 0.5f))));
        for (i32 k = 0; k <= steps; ++k)
        {
            const float t = static_cast<float>(k) / static_cast<float>(steps);
            g.markPoint(x1 + (x2 - x1) * t, z1 + (z2 - z1) * t, Grid::kTownRoad, Grid::kBlocked);
        }
    }
    for (const auto& er : existingRoads)
    {
        for (const auto& sp : er->spans)
        {
            if (!w.touches(sp.minX - cell, sp.minZ - cell, sp.maxX + cell, sp.maxZ + cell)) continue;
            for (u32 k = sp.first; k < sp.last; ++k)
            {
                const auto& a = er->points[k];
                const auto& b = er->points[k + 1];
                const float len = dist(a.x, a.z, b.x, b.z);
                const i32 steps = std::max(1, static_cast<i32>(std::ceil(len / (cell * 0.25f))));
                for (i32 q = 0; q <= steps; ++q)
                {
                    const float t = static_cast<float>(q) / static_cast<float>(steps);
                    g.markPoint(a.x + (b.x - a.x) * t, a.z + (b.z - a.z) * t, Grid::kExistingRoad, 0);
                }
            }
        }
        for (const auto& br : er->bridges)
        {
            if (!w.touches(std::min(br.ax, br.bx) - cell, std::min(br.az, br.bz) - cell, std::max(br.ax, br.bx) + cell, std::max(br.az, br.bz) + cell)) continue;
            g.mark(std::min(br.ax, br.bx) - 1.0f, std::min(br.az, br.bz) - 1.0f, std::max(br.ax, br.bx) + 1.0f, std::max(br.az, br.bz) + 1.0f,
                Grid::kExistingRoad, Grid::kStream);
        }
    }
    const i32 sx0 = g.cx(sx), sz0 = g.cz(sz), ex0 = g.cx(ex), ez0 = g.cz(ez);
    if (!g.in(sx0, sz0) || !g.in(ex0, ez0)) return road;
    const u32 S = static_cast<u32>(g.at(sx0, sz0)), E = static_cast<u32>(g.at(ex0, ez0));
    g.flags[S] &= static_cast<u8>(~Grid::kBlocked);
    g.flags[E] &= static_cast<u8>(~Grid::kBlocked);

    // ---- A*: slopes cost more, a stream costs a crossing, town roads are cheap ----------------------
    auto heightOf = [&](u32 i)
    {
        float& h = g.height[i];
        if (std::isnan(h)) h = m_shaper.naturalHeight(g.centreX(static_cast<i32>(i % static_cast<u32>(g.nx))), g.centreZ(static_cast<i32>(i / static_cast<u32>(g.nx))));
        return h;
    };
    const size_t n = g.flags.size();
    std::vector<float> cost(n, std::numeric_limits<float>::infinity());
    std::vector<u32> from(n, UINT32_MAX);
    std::vector<u8> done(n, 0);
    using Entry = std::pair<float, u32>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> open;
    auto heuristic = [&](u32 i)
    { return dist(g.centreX(static_cast<i32>(i % static_cast<u32>(g.nx))), g.centreZ(static_cast<i32>(i / static_cast<u32>(g.nx))), ex, ez); };
    cost[S] = 0.0f;
    open.push({heuristic(S), S});
    static constexpr i32 kDirs[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}};
    while (!open.empty())
    {
        const u32 i = open.top().second;
        open.pop();
        if (done[i]) continue;
        done[i] = 1;
        if (i == E) break;
        const i32 ix = static_cast<i32>(i % static_cast<u32>(g.nx)), iz = static_cast<i32>(i / static_cast<u32>(g.nx));
        for (const auto& d : kDirs)
        {
            const i32 jx = ix + d[0], jz = iz + d[1];
            if (!g.in(jx, jz)) continue;
            const u32 j = static_cast<u32>(g.at(jx, jz));
            if (done[j] || (g.flags[j] & Grid::kBlocked)) continue;
            const bool diag = d[0] != 0 && d[1] != 0;
            if (diag && ((g.flags[g.at(jx, iz)] & Grid::kBlocked) || (g.flags[g.at(ix, jz)] & Grid::kBlocked))) continue;
            const float len = diag ? cell * kSqrt2 : cell;
            const float grade = std::abs(heightOf(j) - heightOf(i)) / len;
            float c = len * (1.0f + 2.0f * grade + 30.0f * grade * grade);
            if (grade > 0.8f) c *= 6.0f;
            if (g.flags[j] & Grid::kStream) c += 40.0f;
            if (g.flags[j] & Grid::kExistingRoad) c *= 0.25f;
            else if (g.flags[j] & Grid::kTownRoad) c *= 0.5f;
            const float nc = cost[i] + c;
            if (nc < cost[j])
            {
                cost[j] = nc;
                from[j] = i;
                open.push({nc + heuristic(j), j});
            }
        }
    }
    if (S != E && from[E] == UINT32_MAX) return road; // no way through

    std::vector<Pt> path;
    for (u32 i = E; i != S; i = from[i])
        if (i != E) path.push_back({g.centreX(static_cast<i32>(i % static_cast<u32>(g.nx))), g.centreZ(static_cast<i32>(i / static_cast<u32>(g.nx)))});
    std::reverse(path.begin(), path.end());
    path.insert(path.begin(), Pt{sx, sz});
    path.push_back({ex, ez});
    std::vector<float> arc;
    std::vector<Pt> pts = resample(chaikin(std::move(path), 3), kPointStep, arc);
    if (pts.size() < 2) return road;

    // ---- Combine with existing roads: snap shared runs to the existing road's exact centre & height -
    std::vector<float> snappedY(pts.size(), kNoY);
    std::vector<u8> snappedShared(pts.size(), 0);
    if (!existingRoads.empty())
    {
        const float snapR = std::max(8.0f, cell + 1.5f);
        const float snapR2 = snapR * snapR;
        auto onBridgeOf = [](const Road& r, float x, float z)
        {
            for (const auto& br : r.bridges)
                if (x >= std::min(br.ax, br.bx) - 4.0f && x <= std::max(br.ax, br.bx) + 4.0f &&
                    z >= std::min(br.az, br.bz) - 4.0f && z <= std::max(br.az, br.bz) + 4.0f)
                    return true;
            return false;
        };
        std::vector<i32> matchRoad(pts.size(), -1);
        std::vector<u32> matchPt(pts.size(), 0);
        for (size_t i = 0; i < pts.size(); ++i)
        {
            float bestD2 = snapR2;
            const float px = pts[i].x, pz = pts[i].z;
            for (size_t ri = 0; ri < existingRoads.size(); ++ri)
            {
                const Road& er = *existingRoads[ri];
                for (const auto& sp : er.spans)
                {
                    if (px < sp.minX - snapR || px > sp.maxX + snapR || pz < sp.minZ - snapR || pz > sp.maxZ + snapR) continue;
                    for (u32 k = sp.first; k <= sp.last; ++k)
                    {
                        const float dx = er.points[k].x - px, dz = er.points[k].z - pz;
                        const float d2 = dx * dx + dz * dz;
                        if (d2 < bestD2)
                        {
                            bestD2 = d2;
                            matchRoad[i] = static_cast<i32>(ri);
                            matchPt[i] = k;
                        }
                    }
                }
            }
        }
        std::vector<Pt> newPts;
        std::vector<float> newY;
        std::vector<u8> newShared;
        newPts.reserve(pts.size());
        newY.reserve(pts.size());
        newShared.reserve(pts.size());
        auto appendSubdiv = [&](Pt a, Pt b, bool skipFirst, bool skipLast)
        {
            const float len = dist(a.x, a.z, b.x, b.z);
            const i32 steps = std::max(1, static_cast<i32>(std::ceil(len / kPointStep)));
            const i32 q0 = skipFirst ? 1 : 0;
            const i32 q1 = skipLast ? steps - 1 : steps;
            for (i32 q = q0; q <= q1; ++q)
            {
                const float t = static_cast<float>(q) / static_cast<float>(steps);
                newPts.push_back({a.x + (b.x - a.x) * t, a.z + (b.z - a.z) * t});
                newY.push_back(kNoY);
                newShared.push_back(0);
            }
        };
        size_t i = 0;
        while (i < pts.size())
        {
            if (matchRoad[i] < 0)
            {
                newPts.push_back(pts[i]);
                newY.push_back(kNoY);
                newShared.push_back(0);
                ++i;
                continue;
            }
            const i32 ri = matchRoad[i];
            size_t j = i;
            while (j + 1 < pts.size() && matchRoad[j + 1] == ri) ++j;
            const Road& er = *existingRoads[static_cast<size_t>(ri)];
            // Avoid T-junctioning onto the middle of an existing bridge.
            size_t i0 = i, i1 = j;
            while (i0 < i1 && onBridgeOf(er, er.points[matchPt[i0]].x, er.points[matchPt[i0]].z)) ++i0;
            while (i1 > i0 && onBridgeOf(er, er.points[matchPt[i1]].x, er.points[matchPt[i1]].z)) --i1;
            const u32 k0 = matchPt[i0], k1 = matchPt[i1];
            const u32 kSpan = k0 <= k1 ? k1 - k0 : k0 - k1;
            if (i1 > i0 && arc[i1] - arc[i0] >= 12.0f && kSpan >= 4)
            {
                for (size_t q = i; q < i0; ++q)
                {
                    newPts.push_back(pts[q]);
                    newY.push_back(kNoY);
                    newShared.push_back(0);
                }
                if (!newPts.empty())
                    appendSubdiv(newPts.back(), {er.points[k0].x, er.points[k0].z}, true, true);
                const i32 step = k0 <= k1 ? 1 : -1;
                for (i32 k = static_cast<i32>(k0);; k += step)
                {
                    const auto& ep = er.points[static_cast<size_t>(k)];
                    newPts.push_back({ep.x, ep.z});
                    newY.push_back(ep.y);
                    newShared.push_back(1);
                    if (k == static_cast<i32>(k1)) break;
                }
                if (i1 + 1 < pts.size())
                    appendSubdiv({er.points[k1].x, er.points[k1].z}, pts[i1 + 1], true, true);
                for (size_t q = i1 + 1; q <= j; ++q)
                {
                    newPts.push_back(pts[q]);
                    newY.push_back(kNoY);
                    newShared.push_back(0);
                }
            }
            else
            {
                for (size_t q = i; q <= j; ++q)
                {
                    newPts.push_back(pts[q]);
                    newY.push_back(kNoY);
                    newShared.push_back(0);
                }
            }
            i = j + 1;
        }
        pts = std::move(newPts);
        snappedY = std::move(newY);
        snappedShared = std::move(newShared);
        arc.resize(pts.size());
        arc[0] = 0.0f;
        for (size_t k = 1; k < pts.size(); ++k)
            arc[k] = arc[k - 1] + dist(pts[k - 1].x, pts[k - 1].z, pts[k].x, pts[k].z);
    }

    // ---- Crossings: wide enough water gets a bridge; the route is straightened over it ------------
    auto wetAt = [&](float x, float z, i32* level, WaterKind* kind)
    {
        float h = 0.0f;
        const i32 lv = m_water.apply(water, static_cast<i32>(std::floor(x)), static_cast<i32>(std::floor(z)), h, kind);
        if (level) *level = lv;
        return lv != kNoWater;
    };
    auto pointAt = [&](float s)
    {
        size_t k = 0;
        while (k + 2 < pts.size() && arc[k + 1] < s) ++k;
        const float len = arc[k + 1] - arc[k];
        const float t = len > 0.0f ? std::clamp((s - arc[k]) / len, 0.0f, 1.0f) : 0.0f;
        return Pt{pts[k].x + (pts[k + 1].x - pts[k].x) * t, pts[k].z + (pts[k + 1].z - pts[k].z) * t};
    };
    struct Run
    {
        float s0, s1;
        bool lake;
    };
    std::vector<Run> runs;
    for (size_t k = 0; k + 1 < pts.size(); ++k)
    {
        const float len = arc[k + 1] - arc[k];
        const i32 steps = std::max(1, static_cast<i32>(std::ceil(len / 0.5f)));
        for (i32 q = 0; q < steps; ++q)
        {
            const float t = static_cast<float>(q) / static_cast<float>(steps);
            WaterKind kind = WaterKind::None;
            if (!wetAt(pts[k].x + (pts[k + 1].x - pts[k].x) * t, pts[k].z + (pts[k + 1].z - pts[k].z) * t, nullptr, &kind)) continue;
            const float s = arc[k] + len * t;
            if (!runs.empty() && s - runs.back().s1 < 2.0f)
            {
                runs.back().s1 = s;
                runs.back().lake = runs.back().lake || kind == WaterKind::Lake;
            }
            else runs.push_back({s, s, kind == WaterKind::Lake});
        }
    }
    struct Span
    {
        float sA, sB;
        Bridge bridge;
    };
    std::vector<Span> spans;
    const float total = arc.back();
    const float ext = m_data.params.water.bankWidth + 1.5f;
    for (const Run& run : runs)
    {
        const float sMid = (run.s0 + run.s1) * 0.5f;
        const Pt c = pointAt(sMid);
        {
            size_t k = 0;
            while (k + 2 < pts.size() && arc[k + 1] < sMid) ++k;
            if (snappedShared[k] || (k + 1 < pts.size() && snappedShared[k + 1])) continue;
        }
        if (!run.lake)
        {
            // The stream's own width: narrow ones are forded.
            float width = 0.0f, bestD = 1e9f;
            for (const Stream* s : water.streams)
                for (const auto& seg : s->segments)
                    if (const float d = segDistance(c.x, c.z, seg.ax, seg.az, seg.bx, seg.bz, nullptr) - s->width; d < bestD)
                    {
                        bestD = d;
                        width = s->width;
                    }
            if (2.0f * width < m_params.bridgeMinWidth)
            {
                ++road->fords;
                continue;
            }
        }
        // Along x or z, whichever crosses less water; the deck sits a clearance above the highest of it.
        i32 levelX = INT_MIN, levelZ = INT_MIN;
        auto extent = [&](float dx, float dz, i32& level)
        {
            float d = 0.0f;
            while (d < m_params.maxBridge)
            {
                i32 lv = kNoWater;
                if (!wetAt(c.x + dx * (d + 0.25f), c.z + dz * (d + 0.25f), &lv, nullptr)) break;
                level = std::max(level, lv);
                d += 0.25f;
            }
            return d;
        };
        const float nx = extent(-1.0f, 0.0f, levelX), px = extent(1.0f, 0.0f, levelX);
        const float nz = extent(0.0f, -1.0f, levelZ), pz = extent(0.0f, 1.0f, levelZ);
        const Pt back = pointAt(std::max(0.0f, sMid - 2.0f)), ahead = pointAt(std::min(total, sMid + 2.0f));
        const bool roadAlongX = std::abs(ahead.x - back.x) >= std::abs(ahead.z - back.z);
        const float spanX = nx + px, spanZ = nz + pz;
        bool alongX = spanX < spanZ || (spanX == spanZ && roadAlongX);
        if ((alongX ? levelX : levelZ) == INT_MIN) alongX = !alongX; // the middle was dry one way
        const i32 level = alongX ? levelX : levelZ;
        const float neg = alongX ? nx : nz, pos = alongX ? px : pz;
        if (level == INT_MIN || neg + pos >= m_params.maxBridge)
        {
            ++road->fords;
            continue;
        }
        const float half = std::max(neg, pos) + ext;
        const float sA = sMid - half - 4.0f, sB = sMid + half + 4.0f;
        if (sA <= kPointStep || sB >= total - kPointStep || (!spans.empty() && sA <= spans.back().sB))
        {
            ++road->fords;
            continue;
        }
        Bridge b;
        b.halfWidth = m_params.halfWidth;
        b.waterLevel = level;
        b.deckY = level + 1 + m_params.clearance;
        if (alongX)
        {
            b.ax = c.x - neg - ext;
            b.bx = c.x + pos + ext;
            b.az = b.bz = c.z;
        }
        else
        {
            b.az = c.z - neg - ext;
            b.bz = c.z + pos + ext;
            b.ax = b.bx = c.x;
        }
        spans.push_back({sA, sB, b});
    }

    // Splice the bridges in: the points over a crossing give way to the straight deck.
    std::vector<Pt> spliced;
    std::vector<float> pinnedY; // deck top or snapped road height, NaN elsewhere
    size_t next = 0;
    for (size_t k = 0; k < pts.size(); ++k)
    {
        if (next < spans.size() && arc[k] >= spans[next].sA)
        {
            const Bridge& b = spans[next].bridge;
            const Pt last = spliced.back();
            const bool aFirst = dist(last.x, last.z, b.ax, b.az) <= dist(last.x, last.z, b.bx, b.bz);
            spliced.push_back(aFirst ? Pt{b.ax, b.az} : Pt{b.bx, b.bz});
            spliced.push_back(aFirst ? Pt{b.bx, b.bz} : Pt{b.ax, b.az});
            pinnedY.push_back(static_cast<float>(b.deckY + 1));
            pinnedY.push_back(static_cast<float>(b.deckY + 1));
            road->bridges.push_back(b);
            while (k + 1 < pts.size() && arc[k + 1] <= spans[next].sB) ++k;
            ++next;
            continue;
        }
        spliced.push_back(pts[k]);
        pinnedY.push_back(snappedY[k]);
    }

    // ---- Height: the land, averaged, then held to max_grade from the pinned ends and decks ----------
    const size_t count = spliced.size();
    std::vector<float> land(count), y(count);
    for (size_t k = 0; k < count; ++k) land[k] = landAt(spliced[k].x, spliced[k].z);
    for (size_t k = 0; k < count; ++k)
    {
        float sum = 0.0f;
        int used = 0;
        for (size_t q = k >= 4 ? k - 4 : 0; q <= std::min(count - 1, k + 4); ++q)
            if (std::isnan(pinnedY[q]))
            {
                sum += land[q];
                ++used;
            }
        y[k] = used > 0 ? sum / static_cast<float>(used) : land[k];
    }
    std::vector<u8> fixed(count, 0);
    for (size_t k = 0; k < count; ++k)
        if (!std::isnan(pinnedY[k]))
        {
            y[k] = pinnedY[k];
            fixed[k] = 1;
        }
    if (!fixed.front()) y.front() = land.front();
    if (!std::isnan(endY)) y.back() = endY;
    else if (!fixed.back()) y.back() = land.back();
    fixed.front() = fixed.back() = 1;
    for (int pass = 0; pass < 2; ++pass)
    {
        for (size_t k = 1; k < count; ++k)
            if (!fixed[k])
            {
                const float step = m_params.maxGrade * dist(spliced[k - 1].x, spliced[k - 1].z, spliced[k].x, spliced[k].z);
                y[k] = std::clamp(y[k], y[k - 1] - step, y[k - 1] + step);
            }
        for (size_t k = count - 1; k-- > 0;)
            if (!fixed[k])
            {
                const float step = m_params.maxGrade * dist(spliced[k].x, spliced[k].z, spliced[k + 1].x, spliced[k + 1].z);
                y[k] = std::clamp(y[k], y[k + 1] - step, y[k + 1] + step);
            }
    }

    road->points.resize(count);
    for (size_t k = 0; k < count; ++k)
    {
        road->points[k] = {spliced[k].x, spliced[k].z, y[k]};
        if (k > 0) road->length += dist(spliced[k - 1].x, spliced[k - 1].z, spliced[k].x, spliced[k].z);
    }
    for (u32 first = 0; first + 1 < count; first += kSpanPoints)
    {
        Road::Span sp;
        sp.first = first;
        sp.last = std::min<u32>(first + kSpanPoints, static_cast<u32>(count - 1));
        sp.minX = sp.maxX = spliced[first].x;
        sp.minZ = sp.maxZ = spliced[first].z;
        for (u32 k = first; k <= sp.last; ++k)
        {
            sp.minX = std::min(sp.minX, spliced[k].x);
            sp.maxX = std::max(sp.maxX, spliced[k].x);
            sp.minZ = std::min(sp.minZ, spliced[k].z);
            sp.maxZ = std::max(sp.maxZ, spliced[k].z);
        }
        road->spans.push_back(sp);
    }
    return road;
}

std::vector<std::shared_ptr<const Road>> RoadPlanner::roadsTouching(i32 minX, i32 minZ, i32 maxX, i32 maxZ) const
{
    std::vector<std::shared_ptr<const Road>> out;
    if (!enabled()) return out;
    const float pad = m_params.halfWidth + m_params.band + 2.0f;
    const float x0 = static_cast<float>(minX) - pad, z0 = static_cast<float>(minZ) - pad;
    const float x1 = static_cast<float>(maxX + 1) + pad, z1 = static_cast<float>(maxZ + 1) + pad;
    for (i32 tz = floorDiv(static_cast<i32>(std::floor(z0)), kTile); tz <= floorDiv(static_cast<i32>(std::ceil(z1)), kTile); ++tz)
        for (i32 tx = floorDiv(static_cast<i32>(std::floor(x0)), kTile); tx <= floorDiv(static_cast<i32>(std::ceil(x1)), kTile); ++tx)
        {
            // Hold the list: iterating *tileRoads(...) directly destroys the returned shared_ptr before
            // the loop body runs, and another worker may clear m_tileRoads (its only other owner).
            const auto tileList = tileRoads(tx, tz);
            for (const auto& r : *tileList)
            {
                if (std::find(out.begin(), out.end(), r) != out.end()) continue;
                for (const auto& sp : r->spans)
                    if (sp.minX <= x1 && sp.maxX >= x0 && sp.minZ <= z1 && sp.maxZ >= z0)
                    {
                        out.push_back(r);
                        break;
                    }
            }
        }
    return out;
}

RoadPlanner::Area RoadPlanner::gather(i32 minX, i32 minZ, i32 maxX, i32 maxZ) const
{
    Area area;
    const float pad = m_params.halfWidth + m_params.band + 2.0f;
    const float x0 = static_cast<float>(minX) - pad, z0 = static_cast<float>(minZ) - pad;
    const float x1 = static_cast<float>(maxX + 1) + pad, z1 = static_cast<float>(maxZ + 1) + pad;
    for (const auto& r : roadsTouching(minX, minZ, maxX, maxZ))
    {
        for (const auto& sp : r->spans)
        {
            if (sp.minX > x1 || sp.maxX < x0 || sp.minZ > z1 || sp.maxZ < z0) continue;
            for (u32 k = sp.first; k < sp.last; ++k)
            {
                const auto& a = r->points[k];
                const auto& b = r->points[k + 1];
                if (std::max(a.x, b.x) < x0 || std::min(a.x, b.x) > x1 || std::max(a.z, b.z) < z0 || std::min(a.z, b.z) > z1) continue;
                area.segments.push_back({a.x, a.z, a.y, b.x, b.z, b.y, r->halfWidth});
            }
        }
        for (const auto& b : r->bridges)
            if (std::min(b.ax, b.bx) - b.halfWidth - 2.0f <= static_cast<float>(maxX + 1) && std::max(b.ax, b.bx) + b.halfWidth + 2.0f >= static_cast<float>(minX) &&
                std::min(b.az, b.bz) - b.halfWidth - 2.0f <= static_cast<float>(maxZ + 1) && std::max(b.az, b.bz) + b.halfWidth + 2.0f >= static_cast<float>(minZ))
                area.bridges.push_back(b);
    }
    return area;
}

float RoadPlanner::apply(const Area& area, i32 x, i32 z, float& height, float poiWeight) const
{
    if (area.segments.empty()) return 1e9f;
    const float px = static_cast<float>(x) + 0.5f, pz = static_cast<float>(z) + 0.5f;
    const float band = m_params.band;
    float bestW = 0.0f, bestY = 0.0f, edge = 1e9f;
    for (const auto& s : area.segments)
    {
        const float r = s.halfWidth + band;
        if (px < std::min(s.ax, s.bx) - r || px > std::max(s.ax, s.bx) + r || pz < std::min(s.az, s.bz) - r || pz > std::max(s.az, s.bz) + r) continue;
        float t = 0.0f;
        const float d = segDistance(px, pz, s.ax, s.az, s.bx, s.bz, &t);
        edge = std::min(edge, d - s.halfWidth);
        if (d >= r) continue;
        const float w = d <= s.halfWidth ? 1.0f : 1.0f - smooth01((d - s.halfWidth) / band);
        if (w > bestW)
        {
            bestW = w;
            bestY = s.ay + (s.by - s.ay) * t;
        }
    }
    if (bestW > 0.0f) height += (bestY - height) * bestW * (1.0f - std::clamp(poiWeight, 0.0f, 1.0f));
    return edge;
}

const Bridge* RoadPlanner::bridgeAt(const Area& area, i32 x, i32 z)
{
    for (const auto& b : area.bridges)
    {
        const Bridge::Cells c = b.cells();
        const i32 along = b.alongX() ? x : z, across = b.alongX() ? z : x;
        if (along >= c.along0 && along <= c.along1 && across >= c.across0 - 1 && across <= c.across1 + 1) return &b;
    }
    return nullptr;
}

} // namespace bq
