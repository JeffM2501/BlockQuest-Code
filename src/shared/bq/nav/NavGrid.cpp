#include "bq/nav/NavGrid.h"

#include "bq/schema/Chunk.h"
#include "bq/world/VoxelShapes.h"
#include "bq/world/Water.h"

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>

namespace bq::nav
{

namespace
{

constexpr i32 kSkyQ = (kWorldMaxY + 64) * 4;

i32 toQ(float metres) { return static_cast<i32>(std::lround(metres * 4.0f)); }
float fromQ(i32 q) { return static_cast<float>(q) * 0.25f; }

// A node is a floor of a cell: x, z and the floor height in quarters.
u64 packNode(i32 x, i32 z, i32 q)
{
    return (static_cast<u64>(static_cast<u32>(x) & 0x1FFFFFu) << 43) | (static_cast<u64>(static_cast<u32>(z) & 0x1FFFFFu) << 22) |
        (static_cast<u64>(static_cast<u32>(q + 0x100000) & 0x3FFFFFu));
}
i32 signExtend21(u64 v)
{
    const i32 x = static_cast<i32>(v & 0x1FFFFFu);
    return (x & 0x100000) ? x - 0x200000 : x;
}
void unpackNode(u64 k, i32& x, i32& z, i32& q)
{
    x = signExtend21(k >> 43);
    z = signExtend21(k >> 22);
    q = static_cast<i32>(k & 0x3FFFFFu) - 0x100000;
}

// Index into Cell::edge for the side facing (dx, dz): +x, -x, +z, -z.
int sideIndex(int dx, int dz) { return dx > 0 ? 0 : dx < 0 ? 1 :
        dz > 0                                             ? 2 :
                                                             3; }

float octile(i32 dx, i32 dz)
{
    const float ax = static_cast<float>(std::abs(dx)), az = static_cast<float>(std::abs(dz));
    return std::max(ax, az) + (1.41421356f - 1.0f) * std::min(ax, az);
}

} // namespace

NavGrid::NavGrid(const NavSource& source, const BlockRegistry& blocks, NavConfig cfg) : m_source(source), m_blocks(blocks), m_cfg(cfg) {}
NavGrid::~NavGrid() = default;

void NavGrid::invalidate(ColumnCoord c) { m_columns.erase(c); }
void NavGrid::clear() { m_columns.clear(); }

void NavGrid::build(ColumnCoord c, Column& out) const
{
    const std::vector<Chunk>* chunks = m_source.columnChunks(c);
    const i32 clearanceQ = toQ(m_cfg.clearance);
    const i32 maxWadeQ = toQ(m_cfg.maxWade);
    for (i32 lz = 0; lz < kChunkSize; ++lz)
        for (i32 lx = 0; lx < kChunkSize; ++lx)
        {
            const i32 wx = c.x * kChunkSize + lx, wz = c.z * kChunkSize + lz;
            Cell& cell = out.cells[static_cast<size_t>(lx + lz * kChunkSize)];
            cell = {};
            std::array<i16, kMaxFloors> f{}, ceil{};
            std::array<std::array<i16, 4>, kMaxFloors> edges{};
            u8 n = 0, wet = 0, hazard = 0;
            i32 ceilQ = kSkyQ;
            i32 waterQ = -32768; // surface of the liquid directly above the scan (none: very low)
            bool prevWater = false, prevHazard = false;
            // The solid block just scanned, for runs of the same one (nearly everything underground):
            // a solid block right under another is never a floor, whatever its shape. Reading a
            // column is most of what a search costs the first time creatures come somewhere.
            Voxel above;
            i32 aboveY = kWorldMaxY + 1;
            for (i32 y = kWorldMaxY - 1; y >= kWorldMinY && n < kMaxFloors; --y)
            {
                Voxel v;
                if (chunks)
                {
                    const i32 ry = y - kWorldMinY;
                    const Chunk& ch = (*chunks)[static_cast<size_t>(ry / kChunkSize)];
                    if (ch.isEmpty())
                    { // skip a whole empty chunk
                        y -= ry % kChunkSize;
                        continue;
                    }
                    v = ch.get(lx, ry % kChunkSize, lz);
                    if (aboveY == y + 1 && v == above)
                    {
                        if (ch.isUniform()) y -= ry % kChunkSize; // and a whole solid one
                        ceilQ = y * 4;
                        aboveY = y;
                        continue;
                    }
                }
                else
                {
                    v = m_source.voxelAt(wx, y, wz);
                }
                if (m_blocks.liquid(v))
                {
                    if (!prevWater) waterQ = y * 4 + toQ(water::topMetres(v, false));
                    prevWater = true;
                    if (m_blocks.contactDamage(v.material()) > 0.0f) prevHazard = true;
                    continue;
                }
                const bool underWater = prevWater;
                const bool underHazard = prevHazard;
                prevWater = false;
                prevHazard = false;
                const ShapeGeom g = m_blocks.collisionGeom(v);
                if (g.empty)
                {
                    waterQ = -32768;
                    continue;
                }
                above = v;
                aboveY = y;
                const i32 topQ = y * 4 + toQ(surfaceHeight(g, 0.5f, 0.5f));
                const i32 depthQ = underWater ? waterQ - topQ : 0;
                waterQ = -32768;
                if (depthQ > maxWadeQ)
                {
                    ceilQ = y * 4; // too deep: not a floor
                    continue;
                }
                if (ceilQ - topQ >= clearanceQ)
                {
                    if (depthQ > 0) wet |= static_cast<u8>(1u << n);
                    if ((depthQ > 0 && underHazard) || m_blocks.contactDamage(v.material()) > 0.0f) hazard |= static_cast<u8>(1u << n);
                    f[n] = static_cast<i16>(topQ);
                    ceil[n] = static_cast<i16>(std::min(ceilQ, 32000));
                    auto edgeQ = [&](float x0, float z0, float x1, float z1)
                    {
                        return static_cast<i16>(y * 4 + toQ(std::max(surfaceHeight(g, x0, z0), surfaceHeight(g, x1, z1))));
                    };
                    edges[n] = {edgeQ(1, 0, 1, 1), edgeQ(0, 0, 0, 1), edgeQ(0, 1, 1, 1), edgeQ(0, 0, 1, 0)};
                    ++n;
                }
                ceilQ = y * 4;
            }
            // Lowest first.
            for (u8 i = 0; i < n; ++i)
            {
                cell.floor[i] = f[n - 1 - i];
                cell.ceiling[i] = ceil[n - 1 - i];
                cell.edge[i] = edges[n - 1 - i];
                if (wet & (1u << (n - 1 - i))) cell.wet |= static_cast<u8>(1u << i);
                if (hazard & (1u << (n - 1 - i))) cell.hazard |= static_cast<u8>(1u << i);
            }
            cell.count = n;
        }
}

const NavGrid::Column* NavGrid::column(ColumnCoord c)
{
    if (m_searching && m_lastColumn && c.x == m_lastCoord.x && c.z == m_lastCoord.z) return m_lastColumn;
    const Column* found = lookUpColumn(c);
    if (m_searching)
    {
        m_lastCoord = c;
        m_lastColumn = found;
    }
    return found;
}

const NavGrid::Column* NavGrid::lookUpColumn(ColumnCoord c)
{
    if (!m_source.columnReady(c))
    {
        m_columns.erase(c);
        return nullptr;
    }
    const u32 version = m_source.columnVersion(c);
    auto it = m_columns.find(c);
    if (it != m_columns.end() && it->second->version == version) return it->second.get();
    auto col = std::make_unique<Column>();
    col->version = version;
    build(c, *col);
    ++m_stats.columnsBuilt;
    const Column* out = col.get();
    m_columns[c] = std::move(col);
    return out;
}

const NavGrid::Cell* NavGrid::cell(i32 x, i32 z)
{
    const Column* col = column({floorDiv(x, kChunkSize), floorDiv(z, kChunkSize)});
    if (!col) return nullptr;
    const i32 lx = x - floorDiv(x, kChunkSize) * kChunkSize, lz = z - floorDiv(z, kChunkSize) * kChunkSize;
    return &col->cells[static_cast<size_t>(lx + lz * kChunkSize)];
}

std::vector<float> NavGrid::floors(i32 x, i32 z)
{
    std::vector<float> out;
    if (const Cell* c = cell(x, z))
        for (u8 i = 0; i < c->count; ++i) out.push_back(fromQ(c->floor[i]));
    return out;
}

std::optional<float> NavGrid::floorNear(const glm::vec3& feet, float maxDelta)
{
    const Cell* c = cell(floorToInt(feet.x), floorToInt(feet.z));
    if (!c) return std::nullopt;
    std::optional<float> best;
    for (u8 i = 0; i < c->count; ++i)
    {
        const float h = fromQ(c->floor[i]);
        if (std::abs(h - feet.y) <= maxDelta && (!best || std::abs(h - feet.y) < std::abs(*best - feet.y))) best = h;
    }
    return best;
}

bool NavGrid::wetAt(const glm::vec3& feet)
{
    const Cell* c = cell(floorToInt(feet.x), floorToInt(feet.z));
    if (!c) return false;
    int best = -1;
    for (u8 i = 0; i < c->count; ++i)
        if (best < 0 || std::abs(fromQ(c->floor[i]) - feet.y) < std::abs(fromQ(c->floor[static_cast<size_t>(best)]) - feet.y)) best = i;
    return best >= 0 && (c->wet & (1u << best)) != 0;
}

bool NavGrid::walkableLine(const glm::vec3& a, const glm::vec3& b)
{
    const auto start = floorNear(a, m_cfg.stepHeight + 0.5f);
    if (!start) return false;
    const glm::vec2 d{b.x - a.x, b.z - a.z};
    const float len = glm::length(d);
    if (len < 1e-3f) return true;
    const glm::vec2 dir = d / len, side{-dir.y, dir.x};
    const float step = m_cfg.stepHeight;
    // Centre line and both shoulders (creatures are ~0.6-1 m wide): each sample must find a floor
    // within a step of the previous one along its own line.
    for (float offset : {0.0f, -0.3f, 0.3f})
    {
        float h = *start;
        const int samples = static_cast<int>(std::ceil(len / 0.25f));
        for (int i = 1; i <= samples; ++i)
        {
            const float t = std::min(len, static_cast<float>(i) * 0.25f);
            const float x = a.x + dir.x * t + side.x * offset, z = a.z + dir.y * t + side.y * offset;
            const Cell* c = cell(floorToInt(x), floorToInt(z));
            if (!c) return false;
            std::optional<float> next;
            bool nextHazard = false;
            for (u8 k = 0; k < c->count; ++k)
            {
                const float f = fromQ(c->floor[k]);
                if (std::abs(f - h) <= step && (!next || std::abs(f - h) < std::abs(*next - h)))
                {
                    next = f;
                    nextHazard = (c->hazard & (1u << k)) != 0;
                }
            }
            if (!next || nextHazard) return false;
            h = *next;
        }
    }
    return true;
}

bool NavGrid::canJumpTo(const glm::vec3& feet, const glm::vec3& to)
{
    const i32 x = floorToInt(feet.x), z = floorToInt(feet.z);
    const i32 dx = floorToInt(to.x) - x, dz = floorToInt(to.z) - z;
    if (std::abs(dx) + std::abs(dz) != 1) return false; // cardinal neighbours only: no diagonal jumps
    const Cell* here = cell(x, z);
    const Cell* there = cell(x + dx, z + dz);
    if (!here || !there) return false;
    // Take-off floor: the one under the feet.
    const i32 feetQ = toQ(feet.y);
    int hi = -1;
    for (u8 i = 0; i < here->count; ++i)
        if (std::abs(here->floor[i] - feetQ) <= 4 && (hi < 0 || std::abs(here->floor[i] - feetQ) < std::abs(here->floor[static_cast<size_t>(hi)] - feetQ)))
            hi = i;
    if (hi < 0) return false;
    const size_t h = static_cast<size_t>(hi);
    const i32 stepQ = toQ(m_cfg.stepHeight), jumpQ = toQ(m_cfg.jumpHeight), clearanceQ = toQ(m_cfg.clearance);
    const i32 fromEdge = here->edge[h][static_cast<size_t>(sideIndex(dx, dz))];
    for (u8 i = 0; i < there->count; ++i)
    {
        const i32 dh = there->edge[i][static_cast<size_t>(sideIndex(-dx, -dz))] - fromEdge;
        if (dh > stepQ && dh <= jumpQ && here->ceiling[h] >= std::max<i32>(here->floor[h], there->floor[i]) + clearanceQ) return true;
    }
    return false;
}

NavPath NavGrid::findPath(const glm::vec3& from, const glm::vec3& to, const PathQuery& q)
{
    m_searching = true;
    m_lastColumn = nullptr;
    struct EndSearch
    {
        NavGrid& g;
        ~EndSearch()
        {
            g.m_searching = false;
            g.m_lastColumn = nullptr;
        }
    } endSearch{*this};
    NavPath out;
    ++m_stats.searches;
    const i32 sx = floorToInt(from.x), sz = floorToInt(from.z);
    const i32 gx = floorToInt(to.x), gz = floorToInt(to.z);
    const auto startFloor = floorNear(from, 1.5f);
    if (!startFloor) return out;
    const auto goalFloor = floorNear(to, 2.5f);
    const i32 startQ = toQ(*startFloor);
    const i32 stepQ = toQ(m_cfg.stepHeight), jumpQ = toQ(m_cfg.jumpHeight), dropQ = toQ(m_cfg.maxDrop), clearanceQ = toQ(m_cfg.clearance);
    const float r2 = q.maxRadius * q.maxRadius;

    struct Rec { float g; u64 parent; };
    std::unordered_map<u64, Rec> recs;
    recs.reserve(q.maxNodes * 4);
    using Entry = std::pair<float, u64>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> open;
    const u64 startKey = packNode(sx, sz, startQ);
    recs[startKey] = {0.0f, startKey};
    open.push({octile(gx - sx, gz - sz), startKey});
    u64 bestKey = startKey, goalKey = 0;
    float bestH = octile(gx - sx, gz - sz), bestG = 0.0f;
    bool reached = false;

    auto indexOf = [](const Cell& c, i32 floorQ) -> int
    {
        for (u8 i = 0; i < c.count; ++i)
            if (c.floor[i] == floorQ) return i;
        return -1;
    };
    auto hasFloorNear = [](const Cell* c, i32 a, i32 b, i32 tol)
    {
        if (!c) return false;
        for (u8 i = 0; i < c->count; ++i)
            if (std::abs(c->floor[i] - a) <= tol && std::abs(c->floor[i] - b) <= tol) return true;
        return false;
    };

    while (!open.empty() && out.expanded < q.maxNodes)
    {
        const auto [f, key] = open.top();
        open.pop();
        const Rec rec = recs[key];
        i32 x, z, h;
        unpackNode(key, x, z, h);
        if (f - octile(gx - x, gz - z) > rec.g + 1e-4f) continue; // stale entry
        ++out.expanded;
        const bool atGoal = x == gx && z == gz;
        const bool beside = q.arriveBeside && std::abs(x - gx) + std::abs(z - gz) == 1;
        if ((atGoal || beside) && (!goalFloor || std::abs(h - toQ(*goalFloor)) <= stepQ))
        {
            reached = true;
            goalKey = key;
            break;
        }
        const float hDist = octile(gx - x, gz - z);
        if (hDist < bestH || (hDist == bestH && rec.g < bestG))
        {
            bestH = hDist;
            bestG = rec.g;
            bestKey = key;
        }
        const Cell* here = cell(x, z);
        if (!here) continue;
        const int hereIdx = indexOf(*here, h);
        if (hereIdx < 0) continue;
        const i32 hereCeil = here->ceiling[static_cast<size_t>(hereIdx)];
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx)
            {
                if (dx == 0 && dz == 0) continue;
                const i32 nx = x + dx, nz = z + dz;
                const float fx = static_cast<float>(nx - sx), fz = static_cast<float>(nz - sz);
                if (fx * fx + fz * fz > r2) continue;
                const Cell* there = cell(nx, nz);
                if (!there) continue;
                const bool diagonal = dx != 0 && dz != 0;
                for (u8 i = 0; i < there->count; ++i)
                {
                    const i32 h2 = there->floor[i];
                    // Cardinal moves compare the two surfaces where they meet (ramps); diagonal
                    // ones the centres.
                    const i32 dh = diagonal ? h2 - h : there->edge[i][static_cast<size_t>(sideIndex(-dx, -dz))] - here->edge[static_cast<size_t>(hereIdx)][static_cast<size_t>(sideIndex(dx, dz))];
                    float cost = diagonal ? 1.41421356f : 1.0f;
                    if (dh > jumpQ || -dh > dropQ) continue;
                    if (diagonal && std::abs(dh) > stepQ) continue; // no diagonal jumps or drops
                    if (dh > stepQ)
                    {
                        if (hereCeil < std::max(h, h2) + clearanceQ) continue; // no head room to jump
                        cost += m_cfg.jumpCost;
                    }
                    else if (dh < -stepQ)
                    {
                        if (there->ceiling[i] < h + clearanceQ) continue; // must fit while walking off the ledge
                        cost += m_cfg.dropCost * fromQ(-dh);
                    }
                    if (diagonal && (!hasFloorNear(cell(x + dx, z), h, h2, stepQ) || !hasFloorNear(cell(x, z + dz), h, h2, stepQ))) continue;
                    if (there->wet & (1u << i)) cost += m_cfg.wadeCost;
                    if (there->hazard & (1u << i)) cost += m_cfg.hazardCost;
                    const u64 nk = packNode(nx, nz, h2);
                    const float g = rec.g + cost;
                    auto it = recs.find(nk);
                    if (it != recs.end() && it->second.g <= g) continue;
                    recs[nk] = {g, key};
                    open.push({g + octile(gx - nx, gz - nz), nk});
                }
            }
    }
    m_stats.expanded += out.expanded;

    u64 endKey = 0;
    if (reached) endKey = goalKey;
    else if (q.allowPartial && bestKey != startKey) endKey = bestKey;
    else return out;
    out.found = reached;
    out.partial = !reached;

    std::vector<glm::vec3> cells;
    for (u64 k = endKey; k != startKey; k = recs[k].parent)
    {
        i32 x, z, h;
        unpackNode(k, x, z, h);
        cells.push_back({static_cast<float>(x) + 0.5f, fromQ(h), static_cast<float>(z) + 0.5f});
    }
    std::reverse(cells.begin(), cells.end());
    if (reached && !cells.empty() && cells.back().x == static_cast<float>(gx) + 0.5f && cells.back().z == static_cast<float>(gz) + 0.5f)
    {
        cells.back().x = to.x;
        cells.back().z = to.z;
    }

    // Smooth: from each anchor, skip ahead to the farthest waypoint reachable in a straight line.
    glm::vec3 anchor{from.x, *startFloor, from.z};
    size_t i = 0;
    while (i < cells.size())
    {
        size_t j = i;
        while (j + 1 < cells.size() && walkableLine(anchor, cells[j + 1])) ++j;
        out.points.push_back(cells[j]);
        anchor = cells[j];
        i = j + 1;
    }
    return out;
}

} // namespace bq::nav
