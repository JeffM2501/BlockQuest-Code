#include "bq/worldgen/CavePlanner.h"

#include "bq/schema/Voxel.h"
#include "bq/world/WorldCoords.h"
#include "bq/worldgen/Noise.h"

#include <algorithm>
#include <array>
#include <optional>

namespace bq
{

namespace
{

constexpr i32 kEntranceInset = 3; // entrance tunnels stay this far inside their region
constexpr int kMaxFillPasses = 160; // stair-building passes before a system is given up on

} // namespace

const CaveColumn* CaveRegion::column(i32 x, i32 z) const
{
    const i32 lx = x - x0, lz = z - z0;
    if (lx < 0 || lz < 0 || lx >= size || lz >= size || columns.empty()) return nullptr;
    return &columns[static_cast<size_t>(lz * size + lx)];
}

CavePlanner::CavePlanner(u64 seed, const CaveParams& params, SurfaceFn surface)
    : m_seedA(gen::subSeed(seed, 0xCA7EA)), m_seedB(gen::subSeed(seed, 0xCA7EB)), m_seedEntrance(gen::subSeed(seed, 0xCA7EE)), m_params(params), m_surface(std::move(surface)) {}

std::shared_ptr<const CaveRegion> CavePlanner::regionAt(i32 x, i32 z) const
{
    const i32 rx = floorDiv(x, m_params.region), rz = floorDiv(z, m_params.region);
    const u64 key = (static_cast<u64>(static_cast<u32>(rx)) << 32) | static_cast<u32>(rz);
    std::shared_future<std::shared_ptr<const CaveRegion>> future;
    std::promise<std::shared_ptr<const CaveRegion>> promise;
    bool mine = false;
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_cache.find(key); it != m_cache.end()) future = it->second;
        else
        {
            if (m_cache.size() > 256) m_cache.clear(); // holders keep their regions alive
            future = promise.get_future().share();
            m_cache.emplace(key, future);
            mine = true;
        }
    }
    // One thread computes a region; others asking for it at the same time wait for that result.
    if (mine) promise.set_value(compute(rx, rz));
    return future.get();
}

std::shared_ptr<const CaveRegion> CavePlanner::compute(i32 rx, i32 rz) const
{
    const auto& cp = m_params;
    auto region = std::make_shared<CaveRegion>();
    const i32 R = cp.region;
    region->x0 = rx * R;
    region->z0 = rz * R;
    region->size = R;
    region->columns.resize(static_cast<size_t>(R * R));
    if (!cp.enabled) return region;

    Surface surf;
    m_surface(region->x0, region->z0, R, surf);
    const i32 caveFloor = std::max(cp.floorY, kWorldMinY + 2);
    i32 caveTop = caveFloor;
    for (size_t i = 0; i < surf.top.size(); ++i)
        if (!surf.blocked[i]) caveTop = std::max(caveTop, surf.top[i] - cp.minDepth);
    if (caveTop <= caveFloor) return region;

    // ---- 1. Carve test: noise sampled every 4 m and interpolated ------------------------------
    const i32 y0 = floorDiv(caveFloor, 4) * 4;
    const i32 ny = (caveTop - y0) / 4 + 2;
    const i32 nxz = R / 4 + 1;
    std::vector<float> fa(static_cast<size_t>(nxz * nxz * ny)), fb(fa.size());
    const float inv = 1.0f / cp.scale, invY = 1.0f / (cp.scale * 0.75f);
    for (i32 iy = 0; iy < ny; ++iy)
        for (i32 iz = 0; iz < nxz; ++iz)
            for (i32 ix = 0; ix < nxz; ++ix)
            {
                const float wx = static_cast<float>(region->x0 + ix * 4), wy = static_cast<float>(y0 + iy * 4), wz = static_cast<float>(region->z0 + iz * 4);
                const size_t i = static_cast<size_t>((iy * nxz + iz) * nxz + ix);
                fa[i] = gen::gradient3(m_seedA, wx * inv, wy * invY, wz * inv);
                fb[i] = gen::gradient3(m_seedB, wx * inv, wy * invY, wz * inv);
            }
    auto lerp = [](float a, float b, float t)
    { return a + (b - a) * t; };
    auto sampleField = [&](const std::vector<float>& f, i32 lx, i32 wy, i32 lz)
    {
        const i32 ix = lx / 4, iz = lz / 4, iy = (wy - y0) / 4;
        const float tx = static_cast<float>(lx % 4) * 0.25f, tz = static_cast<float>(lz % 4) * 0.25f, ty = static_cast<float>((wy - y0) % 4) * 0.25f;
        auto at = [&](i32 x, i32 y, i32 z)
        { return f[static_cast<size_t>(((iy + y) * nxz + (iz + z)) * nxz + (ix + x))]; };
        const float c00 = lerp(at(0, 0, 0), at(1, 0, 0), tx), c10 = lerp(at(0, 1, 0), at(1, 1, 0), tx);
        const float c01 = lerp(at(0, 0, 1), at(1, 0, 1), tx), c11 = lerp(at(0, 1, 1), at(1, 1, 1), tx);
        return lerp(lerp(c00, c10, ty), lerp(c01, c11, ty), tz);
    };

    // cell: 0 rock, 1 open, 2 open and seen (another system), 3 open in the system being fixed,
    // 4 filled, 5 entrance tunnel air, 6 entrance ramp (solid), 7 a kept system's entrance tunnel. Index (y * R + z) * R + x, y from
    // caveFloor. The grid reaches above the highest ground so entrance tunnels fit in it.
    i32 gridTop = caveTop;
    for (const i32 t : surf.top) gridTop = std::max(gridTop, t + cp.minHeight + 2);
    const i32 H = gridTop - caveFloor + 1;
    const size_t layer = static_cast<size_t>(R) * static_cast<size_t>(R);
    std::vector<u8> cell(layer * static_cast<size_t>(H), 0);
    for (i32 lz = 0; lz < R; ++lz)
        for (i32 lx = 0; lx < R; ++lx)
        {
            const size_t c = static_cast<size_t>(lz * R + lx);
            if (surf.blocked[c]) continue;
            // Tunnels narrow to nothing across edge_taper metres inside the region's edge.
            const i32 edge = std::min({lx, lz, R - 1 - lx, R - 1 - lz});
            const float taper = std::clamp(static_cast<float>(edge - 1) / cp.edgeTaper, 0.0f, 1.0f);
            const float threshold = cp.threshold * taper;
            if (threshold <= 0.0f) continue;
            const i32 limit = surf.top[c] - cp.minDepth;
            for (i32 wy = caveFloor; wy <= limit; ++wy)
            {
                const float a = sampleField(fa, lx, wy, lz);
                if (a > threshold || a < -threshold) continue;
                const float b = sampleField(fb, lx, wy, lz);
                if (b > threshold || b < -threshold) continue;
                cell[static_cast<size_t>(wy - caveFloor) * layer + c] = 1;
            }
        }
    auto cellIndex = [&](u32 col, i32 wy)
    { return static_cast<size_t>(wy - caveFloor) * layer + col; };
    auto inGrid = [&](i32 wy)
    { return wy >= caveFloor && wy < caveFloor + H; };

    // ---- 1b. Minimum height: every carved run of open cells is at least min_height tall ---------
    // A run that's too short grows up (the ceiling rises) as far as min_depth allows, then down; one
    // that still doesn't fit is filled. Growing only ever opens cells in a column that's already
    // carved, so the edge taper still keeps every region's caves to itself.
    for (u32 c = 0; c < static_cast<u32>(layer); ++c)
    {
        if (surf.blocked[c]) continue;
        const i32 limit = surf.top[c] - cp.minDepth;
        for (i32 wy = caveFloor; wy <= limit;)
        {
            if (cell[cellIndex(c, wy)] != 1)
            {
                ++wy;
                continue;
            }
            i32 lo = wy, hi = wy;
            while (hi + 1 <= limit && cell[cellIndex(c, hi + 1)] == 1) ++hi;
            std::vector<i32> opened;
            auto grow = [&](i32 y)
            {
                if (cell[cellIndex(c, y)] == 0) opened.push_back(y);
                cell[cellIndex(c, y)] = 1;
            };
            while (hi + 1 <= limit && (hi - lo + 1 < cp.minHeight || cell[cellIndex(c, hi + 1)] == 1)) grow(++hi);
            while (hi - lo + 1 < cp.minHeight && lo - 1 >= caveFloor) grow(--lo);
            if (hi - lo + 1 < cp.minHeight)
            {
                for (i32 y = lo; y <= hi; ++y) cell[cellIndex(c, y)] = 0;
                region->lowCells += static_cast<u64>(hi - lo + 1) - opened.size();
            }
            else region->raisedCells += opened.size();
            wy = hi + 1;
        }
    }

    // ---- 2. Flood fill into cave systems; 3. entrances; 4. walk back; 5. keep or drop -----------
    std::vector<std::pair<u32, i16>> airCells; // (column, world y)
    std::vector<std::array<i32, 3>> rampCells; // column, world y, orientation
    std::vector<u32> system, stack;
    std::vector<u8> entranceCols(layer, 0);

    struct EntrancePlan
    {
        std::vector<std::pair<u32, i16>> air;
        std::vector<std::array<i32, 3>> ramps;
        std::vector<u32> cut;
        CaveEntrance entrance;
    };
    // Plan an entrance from the floor cell (sx, sy, sz) up to the surface, if one fits.
    auto planEntrance = [&](i32 sx, i32 sy, i32 sz, u64 h) -> std::optional<EntrancePlan>
    {
        static constexpr i32 kDir[4][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}}; // N, E, S, W (Orientation order)
        const i32 maxSteps = cp.entranceMaxDepth * 2 + 4;
        for (int attempt = 0; attempt < 4; ++attempt)
        {
            const int d = static_cast<int>((h + static_cast<u64>(attempt)) & 3u);
            const i32 dx = kDir[d][0], dz = kDir[d][1], px = -dz, pz = dx;
            EntrancePlan plan;
            auto ok = [&](i32 x, i32 z)
            {
                return x >= kEntranceInset && z >= kEntranceInset && x < R - kEntranceInset && z < R - kEntranceInset &&
                    !surf.blocked[static_cast<size_t>(z * R + x)];
            };
            // Headroom where the tunnel leaves the cave.
            for (i32 o = -1; o <= 1; ++o)
                if (ok(sx + px * o, sz + pz * o))
                    for (i32 y = sy; y < sy + cp.minHeight; ++y) plan.air.emplace_back(static_cast<u32>((sz + pz * o) * R + sx + px * o), static_cast<i16>(y));
            bool done = false;
            i32 steps = 0;
            for (i32 k = 1; k <= maxSteps && !done; ++k)
            {
                const i32 cx = sx + dx * k, cz = sz + dz * k;
                bool clear = true;
                for (i32 o = -1; o <= 1 && clear; ++o) clear = ok(cx + px * o, cz + pz * o);
                if (!clear) break;
                const i32 ry = sy + k - 1; // the ramp climbs one block per block
                const i32 top = surf.top[static_cast<size_t>(cz * R + cx)];
                if (ry > top)
                {
                    done = true; // the ground fell away: the tunnel opens out at the step before
                    break;
                }
                for (i32 o = -1; o <= 1; ++o)
                {
                    const i32 x = cx + px * o, z = cz + pz * o;
                    const u32 col = static_cast<u32>(z * R + x);
                    // A side column whose ground is lower gets no ramp: it would stand up out of the
                    // grass like a wall. It is just open there.
                    if (ry <= surf.top[col]) plan.ramps.push_back({static_cast<i32>(col), ry, d});
                    // Headroom; where that would leave a roof a single block thick (a ramp or partial
                    // up there would float), the tunnel opens to the sky instead.
                    const i32 roof = ry + cp.minHeight + 1 >= surf.top[col] ? std::max(ry + cp.minHeight, surf.top[col]) : ry + cp.minHeight;
                    for (i32 y = ry + 1; y <= roof; ++y) plan.air.emplace_back(col, static_cast<i16>(y));
                    if (roof >= surf.top[col]) plan.cut.push_back(col);
                }
                ++steps;
                // Done once the ground ahead is no higher than this ramp's top edge (a partial top
                // there is under half a block up: an auto-step).
                const i32 ax = cx + dx, az = cz + dz;
                if (ax < 0 || az < 0 || ax >= R || az >= R) break;
                if (surf.top[static_cast<size_t>(az * R + ax)] <= ry) done = true;
            }
            if (!done) continue;
            // The tunnel may not touch another cave system or any other entrance tunnel: systems never
            // join (so each one's walk-back check sees everything a walker in it can get to), and
            // tunnels never cross (a crossing turns ramps sideways into a ledge you'd have to jump).
            auto foreign = [&](size_t i)
            { return cell[i] == 1 || cell[i] == 2 || cell[i] == 5 || cell[i] == 6 || cell[i] == 7; };
            auto touches = [&](u32 col, i32 wy)
            {
                if (!inGrid(wy)) return false;
                const size_t i = cellIndex(col, wy);
                const i32 x = static_cast<i32>(col % static_cast<u32>(R)), z = static_cast<i32>(col / static_cast<u32>(R));
                if (foreign(i)) return true;
                if (x > 0 && foreign(i - 1)) return true;
                if (x < R - 1 && foreign(i + 1)) return true;
                if (z > 0 && foreign(i - static_cast<size_t>(R))) return true;
                if (z < R - 1 && foreign(i + static_cast<size_t>(R))) return true;
                if (wy > caveFloor && foreign(i - layer)) return true;
                if (inGrid(wy + 1) && foreign(i + layer)) return true;
                return false;
            };
            bool clash = false;
            for (const auto& [col, wy] : plan.air)
                if ((clash = touches(col, wy))) break;
            for (size_t r = 0; r < plan.ramps.size() && !clash; ++r)
            {
                const u32 col = static_cast<u32>(plan.ramps[r][0]);
                const i32 wy = plan.ramps[r][1];
                clash = touches(col, wy);
                // A ramp needs rock under it: over open cave it would float.
                if (!clash && inGrid(wy - 1) && cell[cellIndex(col, wy - 1)] != 0) clash = true;
            }
            if (clash) continue;
            plan.entrance = {region->x0 + sx, sy, region->z0 + sz, static_cast<u8>(d), steps};
            return plan;
        }
        return std::nullopt;
    };

    // ---- Walk back: every spot a player can get to must have a walking route out -------------------
    // A cell is standable if it is open with something solid under it and open above (2 m of
    // room). A walker moves to a 4-neighbour column: on the level, up one block with a jump (needs a
    // third open cell above), or off an edge, falling to the first floor below. Walkers come in from
    // outside: entrance cells above the ground. A spot reachable from there with no way back out is
    // a trap. Each pass fills the cell at the foot of every drop from a safe spot into a trap,
    // raising that floor a block; repeated, this builds a staircase (a block up per column) out of
    // every pit and leaves the rest of the cave alone. Spots nobody can reach (high ledges) are no
    // trap and stay. Afterwards, cave cells cut off from the entrance by the stairs are filled.
    auto walkFix = [&](std::vector<u32>& sys, std::vector<EntrancePlan>& plans, u32 start) -> bool
    {
        for (const u32 i : sys) cell[i] = 3;
        std::vector<std::pair<size_t, u8>> saved; // tunnel cells and what they were
        std::vector<u32> candidates = sys;
        auto addTunnel = [&](const EntrancePlan& plan)
        {
            for (const auto& [col, wy] : plan.air)
                if (inGrid(wy))
                {
                    const size_t i = cellIndex(col, wy);
                    saved.emplace_back(i, cell[i]);
                    if (cell[i] != 3) cell[i] = 5;
                    candidates.push_back(static_cast<u32>(i));
                }
            for (const auto& r : plan.ramps)
                if (inGrid(r[1]))
                {
                    const size_t i = cellIndex(static_cast<u32>(r[0]), r[1]);
                    saved.emplace_back(i, cell[i]);
                    cell[i] = 6;
                }
            std::sort(candidates.begin(), candidates.end());
            candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
        };
        for (const auto& p : plans) addTunnel(p);
        auto open = [&](size_t i)
        { return cell[i] == 3 || cell[i] == 5; };
        // Another system or a kept system's tunnel next to (or at) cell i.
        auto touchesForeign = [&](size_t i)
        {
            auto foreign = [&](size_t j)
            { return cell[j] == 1 || cell[j] == 2 || cell[j] == 7; };
            const i32 x = static_cast<i32>(i % static_cast<size_t>(R)), z = static_cast<i32>((i / static_cast<size_t>(R)) % static_cast<size_t>(R));
            const size_t y = i / layer;
            return foreign(i) || (x > 0 && foreign(i - 1)) || (x < R - 1 && foreign(i + 1)) || (z > 0 && foreign(i - static_cast<size_t>(R))) ||
                (z < R - 1 && foreign(i + static_cast<size_t>(R))) || (y > 0 && foreign(i - layer)) || (y + 1 < static_cast<size_t>(H) && foreign(i + layer));
        };
        auto standable = [&](size_t i)
        {
            if (!open(i)) return false;
            const size_t y = i / layer;
            const bool floor = y == 0 || !open(i - layer);
            const bool head = y + 1 < static_cast<size_t>(H) && open(i + layer);
            return floor && head;
        };
        bool fixed = false, stuck = false, noMoreEntrances = false;
        std::vector<u32> nodes;
        // Node ids in a dense array over the candidates' bounding box (much faster than a hash map).
        std::vector<i32> nodeOf;
        size_t reboxed = 0;
        i32 bx0 = 0, bz0 = 0, by0 = 0, bw = 0, bd = 0, bh = 0;
        auto boxIndex = [&](size_t i) -> i64
        {
            const i32 x = static_cast<i32>(i % static_cast<size_t>(R)) - bx0, z = static_cast<i32>((i / static_cast<size_t>(R)) % static_cast<size_t>(R)) - bz0;
            const i32 y = static_cast<i32>(i / layer) - by0;
            if (x < 0 || z < 0 || y < 0 || x >= bw || z >= bd || y >= bh) return -1;
            return (static_cast<i64>(y) * bd + z) * bw + x;
        };
        std::vector<std::pair<u32, u32>> inEdges; // (to, from) node ids
        std::vector<u8> back;
        std::vector<u32> queue;
        for (int pass = 0; pass < kMaxFillPasses && !fixed && !stuck; ++pass)
        {
            if (reboxed != candidates.size())
            {
                // The box changes only when a tunnel adds cells.
                reboxed = candidates.size();
                i32 bx1 = INT32_MIN, bz1 = INT32_MIN, by1 = INT32_MIN;
                bx0 = bz0 = by0 = INT32_MAX;
                for (const u32 i : candidates)
                {
                    const i32 x = static_cast<i32>(i % static_cast<u32>(R)), z = static_cast<i32>((i / static_cast<u32>(R)) % static_cast<u32>(R));
                    const i32 y = static_cast<i32>(i / layer);
                    bx0 = std::min(bx0, x), bx1 = std::max(bx1, x);
                    bz0 = std::min(bz0, z), bz1 = std::max(bz1, z);
                    by0 = std::min(by0, y), by1 = std::max(by1, y);
                }
                bw = bx1 - bx0 + 1, bd = bz1 - bz0 + 1, bh = by1 - by0 + 1;
                nodeOf.assign(static_cast<size_t>(bw) * static_cast<size_t>(bd) * static_cast<size_t>(bh), -1);
            }
            else
                for (const u32 i : nodes) nodeOf[static_cast<size_t>(boxIndex(i))] = -1; // last pass's ids
            nodes.clear();
            for (const u32 i : candidates)
                if (standable(i))
                {
                    nodeOf[static_cast<size_t>(boxIndex(i))] = static_cast<i32>(nodes.size());
                    nodes.push_back(i);
                }
            inEdges.clear();
            back.assign(nodes.size(), 0);
            queue.clear();
            for (u32 a = 0; a < nodes.size(); ++a)
            {
                const u32 i = nodes[a];
                const i32 x = static_cast<i32>(i % static_cast<u32>(R)), z = static_cast<i32>((i / static_cast<u32>(R)) % static_cast<u32>(R));
                const i32 y = static_cast<i32>(i / layer);
                if (caveFloor + y > surf.top[static_cast<size_t>(z * R + x)])
                {
                    back[a] = 1; // outside, above the ground: the way out
                    queue.push_back(a);
                }
                const bool canJump = y + 2 < H && open(i + 2 * layer);
                static constexpr i32 kN[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                for (const auto& o : kN)
                {
                    const i32 nx = x + o[0], nz = z + o[1];
                    if (nx < 0 || nz < 0 || nx >= R || nz >= R) continue;
                    const size_t j = static_cast<size_t>(y) * layer + static_cast<size_t>(nz * R + nx);
                    auto edge = [&](size_t t)
                    {
                        const i64 b = boxIndex(t);
                        if (b >= 0 && nodeOf[static_cast<size_t>(b)] >= 0) inEdges.emplace_back(static_cast<u32>(nodeOf[static_cast<size_t>(b)]), a);
                    };
                    if (standable(j)) edge(j);
                    else if (open(j) && y + 1 < H && open(j + layer))
                    {
                        size_t k = j; // walk off the edge and fall
                        while (k >= layer && open(k - layer)) k -= layer;
                        edge(k);
                    }
                    if (canJump && y + 1 < H && standable(j + layer)) edge(j + layer);
                }
            }
            if (queue.empty())
            {
                stuck = true; // the tunnel never reaches open air in the grid
                break;
            }
            std::sort(inEdges.begin(), inEdges.end());
            for (const u32 q : queue) back[q] = 1;
            while (!queue.empty())
            {
                const u32 t = queue.back();
                queue.pop_back();
                for (auto it = std::lower_bound(inEdges.begin(), inEdges.end(), std::pair<u32, u32>{t, 0}); it != inEdges.end() && it->first == t; ++it)
                    if (!back[it->second])
                    {
                        back[it->second] = 1;
                        queue.push_back(it->second);
                    }
            }
            // A move from a safe spot into one with no way back means a reachable trap. First choice:
            // another entrance (up to max_entrances) from the trapped floor nearest the surface.
            fixed = true;
            for (const auto& [to, from] : inEdges)
                if (back[from] && !back[to])
                {
                    fixed = false;
                    break;
                }
            if (fixed) break;
            if (static_cast<i32>(plans.size()) < cp.maxEntrances && !noMoreEntrances)
            {
                // Spots reachable from outside (forward along the moves) with no way back.
                std::vector<std::pair<u32, u32>> outEdges;
                outEdges.reserve(inEdges.size());
                for (const auto& [to, from] : inEdges) outEdges.emplace_back(from, to);
                std::sort(outEdges.begin(), outEdges.end());
                std::vector<u8> reach(back);
                std::vector<u32> fq;
                for (u32 a = 0; a < nodes.size(); ++a)
                    if (back[a]) fq.push_back(a);
                while (!fq.empty())
                {
                    const u32 f = fq.back();
                    fq.pop_back();
                    for (auto it = std::lower_bound(outEdges.begin(), outEdges.end(), std::pair<u32, u32>{f, 0}); it != outEdges.end() && it->first == f; ++it)
                        if (!reach[it->second])
                        {
                            reach[it->second] = 1;
                            fq.push_back(it->second);
                        }
                }
                i32 bestTrapDepth = INT32_MAX;
                u32 bestTrap = 0;
                for (u32 a = 0; a < nodes.size(); ++a)
                {
                    if (!reach[a] || back[a] || cell[nodes[a]] != 3) continue;
                    const u32 i = nodes[a];
                    const i32 depth = surf.top[static_cast<size_t>(i % layer)] - (caveFloor + static_cast<i32>(i / layer));
                    if (depth < bestTrapDepth || (depth == bestTrapDepth && i < bestTrap))
                    {
                        bestTrapDepth = depth;
                        bestTrap = i;
                    }
                }
                std::optional<EntrancePlan> extra;
                if (bestTrapDepth <= cp.entranceMaxDepth)
                {
                    const i32 tx = static_cast<i32>(bestTrap % static_cast<u32>(R)), tz = static_cast<i32>((bestTrap / static_cast<u32>(R)) % static_cast<u32>(R));
                    const i32 ty = caveFloor + static_cast<i32>(bestTrap / layer);
                    extra = planEntrance(tx, ty, tz, gen::hashCoords(m_seedEntrance, region->x0 + tx, ty, region->z0 + tz));
                }
                if (extra)
                {
                    addTunnel(*extra);
                    plans.push_back(std::move(*extra));
                    continue; // look again with the new way out
                }
                noMoreEntrances = true;
            }
            // Otherwise: at the foot of each drop from a safe spot into a trap, fill up to a block below
            // the ledge (one stair step per pass; the walker then jumps up to the ledge). The room
            // over the new floor stays min_height tall: the ceiling rises where there's rock to cut
            // (within min_depth, touching nothing foreign), else the step is lower.
            bool progress = false;
            for (const auto& [to, from] : inEdges)
                if (back[from] && !back[to])
                {
                    const i32 ledge = static_cast<i32>(nodes[from] / layer);
                    const size_t t0 = nodes[to];
                    const u32 col = static_cast<u32>(t0 % layer);
                    const i32 floorY = static_cast<i32>(t0 / layer);
                    const i32 ceilingLimit = surf.top[col] - cp.minDepth - caveFloor;
                    i32 top = floorY;
                    while (top + 1 < H && open(static_cast<size_t>(top + 1) * layer + col)) ++top;
                    const i32 want = std::max(ledge - 1, floorY + 1); // the new floor's standing cell
                    while (top < want + cp.minHeight - 1 && top + 1 <= ceilingLimit && !surf.blocked[col])
                    {
                        const size_t up = static_cast<size_t>(top + 1) * layer + col;
                        // Never the rock a ramp stands on: that would leave the ramp floating.
                        if (cell[up] != 0 || touchesForeign(up) || (top + 2 < H && cell[up + layer] == 6)) break;
                        cell[up] = 3;
                        sys.push_back(static_cast<u32>(up));
                        candidates.push_back(static_cast<u32>(up));
                        ++region->raisedCells;
                        ++top;
                    }
                    const i32 stand = std::min(want, top - cp.minHeight + 1);
                    for (i32 y = floorY; y < stand; ++y)
                    {
                        const size_t t = static_cast<size_t>(y) * layer + col;
                        if (cell[t] != 3) break;
                        cell[t] = 4;
                        ++region->filledCells;
                        progress = true;
                    }
                }
            if (!progress) stuck = true; // the trap is in a tunnel itself
        }
        for (const auto& [i, was] : saved)
            if (cell[i] == 5 || cell[i] == 6) cell[i] = was;
        if (!fixed)
        {
            for (const u32 i : sys)
                if (cell[i] == 3 || cell[i] == 4) cell[i] = 2;
            return false;
        }
        // Keep only cave cells still connected (through the cave) to an entrance's start; fill the rest.
        std::vector<u32> kept, todo;
        std::vector<u32> starts{start};
        for (const auto& p : plans)
            starts.push_back(static_cast<u32>(cellIndex(static_cast<u32>((p.entrance.z - region->z0) * R + (p.entrance.x - region->x0)), p.entrance.y)));
        for (const u32 s0 : starts)
            if (cell[s0] == 3)
            {
                todo.push_back(s0);
                cell[s0] = 2;
            }
        while (!todo.empty())
        {
            const u32 i = todo.back();
            todo.pop_back();
            kept.push_back(i);
            const i32 x = static_cast<i32>(i % static_cast<u32>(R)), z = static_cast<i32>((i / static_cast<u32>(R)) % static_cast<u32>(R));
            const i32 y = static_cast<i32>(i / layer);
            auto go = [&](size_t j)
            {
                if (cell[j] == 3)
                {
                    cell[j] = 2;
                    todo.push_back(static_cast<u32>(j));
                }
            };
            if (x > 0) go(i - 1);
            if (x < R - 1) go(i + 1);
            if (z > 0) go(i - static_cast<u32>(R));
            if (z < R - 1) go(i + static_cast<u32>(R));
            if (y > 0) go(i - layer);
            if (y < H - 1) go(i + layer);
        }
        for (const u32 i : sys)
            if (cell[i] == 3)
            {
                cell[i] = 4;
                ++region->cutOffCells;
            }
        sys = std::move(kept);
        return !sys.empty();
    };

    const size_t total = cell.size();
    for (size_t start = 0; start < total; ++start)
    {
        if (cell[start] != 1) continue;
        system.clear();
        stack.clear();
        stack.push_back(static_cast<u32>(start));
        cell[start] = 2;
        i32 bestDepth = INT32_MAX;
        u32 best = static_cast<u32>(start);
        while (!stack.empty())
        {
            const u32 i = stack.back();
            stack.pop_back();
            system.push_back(i);
            const i32 x = static_cast<i32>(i % static_cast<u32>(R)), z = static_cast<i32>((i / static_cast<u32>(R)) % static_cast<u32>(R));
            const i32 y = static_cast<i32>(i / layer);
            // The entrance starts from the highest floor cell (rock under it), so the way out is
            // level with ground a walker can reach.
            const bool floor = y == 0 || cell[i - layer] == 0;
            const i32 depth = surf.top[static_cast<size_t>(z * R + x)] - (caveFloor + y);
            if (floor && (depth < bestDepth || (depth == bestDepth && i < best)))
            {
                bestDepth = depth;
                best = i;
            }
            auto visit = [&](size_t j)
            {
                if (cell[j] == 1)
                {
                    cell[j] = 2;
                    stack.push_back(static_cast<u32>(j));
                }
            };
            if (x > 0) visit(i - 1);
            if (x < R - 1) visit(i + 1);
            if (z > 0) visit(i - static_cast<u32>(R));
            if (z < R - 1) visit(i + static_cast<u32>(R));
            if (y > 0) visit(i - layer);
            if (y < H - 1) visit(i + layer);
        }
        const u64 n = system.size();
        std::vector<EntrancePlan> plans;
        if (n < static_cast<u64>(cp.minVolume)) region->smallCells += n;
        else if (bestDepth > cp.entranceMaxDepth) region->deepCells += n;
        else
        {
            const i32 bx = static_cast<i32>(best % static_cast<u32>(R)), bz = static_cast<i32>((best / static_cast<u32>(R)) % static_cast<u32>(R));
            const i32 by = caveFloor + static_cast<i32>(best / layer);
            for (const u32 i : system) cell[i] = 3; // the system's own cells don't count as foreign
            auto plan = planEntrance(bx, by, bz, gen::hashCoords(m_seedEntrance, region->x0 + bx, by, region->z0 + bz));
            if (!plan)
                for (const u32 i : system) cell[i] = 2;
            if (plan)
            {
                plans.push_back(std::move(*plan));
                if (!walkFix(system, plans, best))
                {
                    region->trappedCells += n;
                    plans.clear();
                }
            }
            else region->blockedCells += n;
        }
        if (plans.empty())
        {
            ++region->dropped;
            continue;
        }
        ++region->caves;
        region->keptCells += system.size();
        for (const u32 i : system)
            airCells.emplace_back(static_cast<u32>(i % layer), static_cast<i16>(caveFloor + static_cast<i32>(i / layer)));
        for (const auto& plan : plans)
        {
            for (const auto& [col, wy] : plan.air)
                if (inGrid(wy) && cell[cellIndex(col, wy)] != 2) cell[cellIndex(col, wy)] = 7;
            for (const auto& r : plan.ramps)
                if (inGrid(r[1])) cell[cellIndex(static_cast<u32>(r[0]), r[1])] = 7;
            airCells.insert(airCells.end(), plan.air.begin(), plan.air.end());
            rampCells.insert(rampCells.end(), plan.ramps.begin(), plan.ramps.end());
            for (const u32 c : plan.cut) entranceCols[c] = 1;
            region->entrances.push_back(plan.entrance);
        }
    }

    // ---- Per-column air runs and ramps ----------------------------------------------------------
    std::sort(airCells.begin(), airCells.end());
    airCells.erase(std::unique(airCells.begin(), airCells.end()), airCells.end());
    for (size_t i = 0; i < airCells.size();)
    {
        const u32 col = airCells[i].first;
        auto& out = region->columns[col].air;
        i16 a = airCells[i].second, b = a;
        ++i;
        while (i < airCells.size() && airCells[i].first == col)
        {
            if (airCells[i].second == b + 1) ++b;
            else
            {
                out.emplace_back(a, b);
                a = b = airCells[i].second;
            }
            ++i;
        }
        out.emplace_back(a, b);
    }
    for (const auto& r : rampCells) region->columns[static_cast<size_t>(r[0])].ramps.emplace_back(static_cast<i16>(r[1]), static_cast<u8>(r[2]));
    for (size_t c = 0; c < layer; ++c) region->columns[c].entrance = entranceCols[c] != 0;
    return region;
}

} // namespace bq
