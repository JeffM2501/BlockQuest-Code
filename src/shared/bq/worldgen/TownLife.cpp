#include "bq/worldgen/TownLife.h"

#include "bq/schema/Stamp.h"
#include "bq/worldgen/StampLibrary.h"
#include "bq/worldgen/TownPlanner.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>
#include <unordered_map>

namespace bq
{

namespace
{

constexpr float kRoadStep = 5.0f;     // metres between points along a road
constexpr float kSquareStep = 6.0f;   // grid spacing across squares
constexpr float kMerge = 1.6f;        // points closer than this are one point
constexpr float kJunction = 4.5f;     // surface points this close are joined (crossings, road ends)
constexpr float kStepUp = 2.5f;       // ...if their heights differ by less than this

std::string_view districtOf(const PlacedStamp& p)
{
    return p.stamp && p.stamp->meta.town ? std::string_view(p.stamp->meta.town->district) : std::string_view();
}

float flat2(const glm::vec3& a, const glm::vec3& b)
{
    const float dx = a.x - b.x, dz = a.z - b.z;
    return dx * dx + dz * dz;
}

// Gap between two footprints (0 when they touch or overlap).
i32 gapBetween(const PlacedStamp& a, const PlacedStamp& b)
{
    const i32 gx = std::max({0, b.minX - (a.minX + a.sizeX), a.minX - (b.minX + b.sizeX)});
    const i32 gz = std::max({0, b.minZ - (a.minZ + a.sizeZ), a.minZ - (b.minZ + b.sizeZ)});
    return std::max(gx, gz);
}

struct Builder
{
    TownLife& life;
    std::unordered_map<u64, std::vector<u32>> cells; // 4 m buckets

    static u64 cellKey(i32 cx, i32 cz) { return (static_cast<u64>(static_cast<u32>(cx)) << 32) | static_cast<u32>(cz); }
    static i32 bucket(float v) { return static_cast<i32>(std::floor(v / 4.0f)); }

    template <class Fn>
    void near(const glm::vec3& p, float radius, Fn&& fn) const
    {
        const i32 r = static_cast<i32>(std::ceil(radius / 4.0f));
        const i32 bx = bucket(p.x), bz = bucket(p.z);
        for (i32 dz = -r; dz <= r; ++dz)
            for (i32 dx = -r; dx <= r; ++dx)
                if (auto it = cells.find(cellKey(bx + dx, bz + dz)); it != cells.end())
                    for (u32 i : it->second) fn(i);
    }

    u32 add(const glm::vec3& p, bool underground)
    {
        std::optional<u32> same;
        near(p, kMerge, [&](u32 i)
        {
            const auto& n = life.nodes[i];
            if (!same && n.underground == underground && flat2(n.pos, p) < kMerge * kMerge && std::abs(n.pos.y - p.y) < kStepUp) same = i;
        });
        if (same) return *same;
        const u32 id = static_cast<u32>(life.nodes.size());
        life.nodes.push_back({p, underground, {}});
        cells[cellKey(bucket(p.x), bucket(p.z))].push_back(id);
        return id;
    }

    void link(u32 a, u32 b)
    {
        if (a == b) return;
        auto& la = life.nodes[a].links;
        if (std::find(la.begin(), la.end(), b) != la.end()) return;
        la.push_back(b);
        life.nodes[b].links.push_back(a);
    }

    // A grid of points over a rectangle (inclusive cells), joined 4-way.
    void grid(i32 x1, i32 z1, i32 x2, i32 z2, const std::function<float(i32, i32)>& y)
    {
        auto axis = [](i32 lo, i32 hi)
        {
            std::vector<i32> v;
            const i32 a = lo + 1, b = hi - 1;
            if (b <= a) v.push_back((lo + hi) / 2);
            else
            {
                const i32 steps = std::max(1, static_cast<i32>(std::round(static_cast<float>(b - a) / kSquareStep)));
                for (i32 i = 0; i <= steps; ++i) v.push_back(a + (b - a) * i / steps);
            }
            return v;
        };
        const auto xs = axis(std::min(x1, x2), std::max(x1, x2)), zs = axis(std::min(z1, z2), std::max(z1, z2));
        std::vector<u32> ids;
        for (i32 z : zs)
            for (i32 x : xs) ids.push_back(add({static_cast<float>(x) + 0.5f, y(x, z), static_cast<float>(z) + 0.5f}, false));
        for (size_t r = 0; r < zs.size(); ++r)
            for (size_t c = 0; c < xs.size(); ++c)
            {
                const u32 i = ids[r * xs.size() + c];
                if (c + 1 < xs.size()) link(i, ids[r * xs.size() + c + 1]);
                if (r + 1 < zs.size()) link(i, ids[(r + 1) * xs.size() + c]);
            }
    }
};

} // namespace

std::optional<u32> TownLife::nearest(const glm::vec3& p) const
{
    std::optional<u32> best;
    float bestD = std::numeric_limits<float>::max();
    for (u32 i = 0; i < nodes.size(); ++i)
    {
        const auto& n = nodes[i];
        float d = flat2(n.pos, p);
        if (n.underground && std::abs(n.pos.y - p.y) > 6.0f) continue;
        d += (n.pos.y - p.y) * (n.pos.y - p.y) * 4.0f; // another floor counts for more
        if (d < bestD)
        {
            bestD = d;
            best = i;
        }
    }
    return best;
}

std::vector<u32> TownLife::route(u32 from, u32 to) const
{
    if (from >= nodes.size() || to >= nodes.size()) return {};
    // Dijkstra on flat distance (the graph is small: a few hundred points).
    std::vector<float> dist(nodes.size(), std::numeric_limits<float>::max());
    std::vector<u32> prev(nodes.size(), std::numeric_limits<u32>::max());
    std::vector<bool> done(nodes.size(), false);
    dist[from] = 0.0f;
    for (size_t iter = 0; iter < nodes.size(); ++iter)
    {
        u32 u = std::numeric_limits<u32>::max();
        float best = std::numeric_limits<float>::max();
        for (u32 i = 0; i < nodes.size(); ++i)
            if (!done[i] && dist[i] < best)
            {
                best = dist[i];
                u = i;
            }
        if (u == std::numeric_limits<u32>::max() || u == to) break;
        done[u] = true;
        for (u32 v : nodes[u].links)
        {
            const float d = dist[u] + std::sqrt(flat2(nodes[u].pos, nodes[v].pos));
            if (d < dist[v])
            {
                dist[v] = d;
                prev[v] = u;
            }
        }
    }
    if (dist[to] == std::numeric_limits<float>::max()) return {};
    std::vector<u32> out;
    for (u32 v = to; v != std::numeric_limits<u32>::max(); v = prev[v]) out.push_back(v);
    std::reverse(out.begin(), out.end());
    return out;
}

size_t TownLife::reachableFrom(u32 from) const
{
    if (from >= nodes.size()) return 0;
    std::vector<bool> seen(nodes.size(), false);
    std::deque<u32> open{from};
    seen[from] = true;
    size_t n = 0;
    while (!open.empty())
    {
        const u32 u = open.front();
        open.pop_front();
        ++n;
        for (u32 v : nodes[u].links)
            if (!seen[v])
            {
                seen[v] = true;
                open.push_back(v);
            }
    }
    return n;
}

TownLife buildTownLife(const TownPlan& plan, const std::function<float(i32, i32)>& surface)
{
    TownLife life;
    life.name = plan.site.name;
    if (!plan.ok()) return life;
    Builder b{life, {}};

    // Roads: points along each painted path, a grid over each paved rectangle.
    for (const auto& r : plan.roads)
    {
        if (r.rect)
        {
            b.grid(r.x1, r.z1, r.x2, r.z2, surface);
            continue;
        }
        const glm::vec3 a{static_cast<float>(r.x1) + 0.5f, 0.0f, static_cast<float>(r.z1) + 0.5f};
        const glm::vec3 e{static_cast<float>(r.x2) + 0.5f, 0.0f, static_cast<float>(r.z2) + 0.5f};
        const float len = std::sqrt(flat2(a, e));
        const int steps = std::max(1, static_cast<int>(std::ceil(len / kRoadStep)));
        u32 prev = 0;
        for (int i = 0; i <= steps; ++i)
        {
            glm::vec3 p = a + (e - a) * (static_cast<float>(i) / static_cast<float>(steps));
            p.y = surface(static_cast<i32>(std::floor(p.x)), static_cast<i32>(std::floor(p.z)));
            const u32 id = b.add(p, false);
            if (i > 0) b.link(prev, id);
            prev = id;
        }
    }
    // Squares: a grid at the square's own height.
    for (const auto& p : plan.parts)
        if (districtOf(p) == "plaza")
            b.grid(p.minX, p.minZ, p.minX + p.sizeX - 1, p.minZ + p.sizeZ - 1, [&](i32, i32)
            { return static_cast<float>(p.groundY); });
    // Join surface points that meet: crossings, road ends on squares.
    const size_t surfaceCount = life.nodes.size();
    for (u32 i = 0; i < surfaceCount; ++i)
        b.near(life.nodes[i].pos, kJunction, [&](u32 j)
        {
            if (j > i && j < surfaceCount && flat2(life.nodes[i].pos, life.nodes[j].pos) <= kJunction * kJunction &&
                std::abs(life.nodes[i].pos.y - life.nodes[j].pos.y) < kStepUp)
                b.link(i, j);
        });

    // Underground halls (and the parts they open into, such as a gatehouse): a point in the middle
    // of each, joined to the halls it touches and to the roads outside it.
    std::vector<int> hallNode(plan.parts.size(), -1);
    for (size_t i = 0; i < plan.parts.size(); ++i)
    {
        const auto& p = plan.parts[i];
        bool hall = !p.level;
        for (size_t j = 0; !hall && j < plan.parts.size(); ++j)
            hall = !plan.parts[j].level && j != i && gapBetween(p, plan.parts[j]) == 0 && districtOf(p) != "plaza";
        if (!hall) continue;
        const glm::vec3 c{static_cast<float>(p.minX) + static_cast<float>(p.sizeX) * 0.5f, static_cast<float>(p.groundY),
            static_cast<float>(p.minZ) + static_cast<float>(p.sizeZ) * 0.5f};
        hallNode[i] = static_cast<int>(b.add(c, !p.level));
    }
    for (size_t i = 0; i < plan.parts.size(); ++i)
    {
        if (hallNode[i] < 0) continue;
        const auto& p = plan.parts[i];
        for (size_t j = i + 1; j < plan.parts.size(); ++j)
            if (hallNode[j] >= 0 && gapBetween(p, plan.parts[j]) == 0) b.link(static_cast<u32>(hallNode[i]), static_cast<u32>(hallNode[j]));
        if (!p.level) continue;
        // A surface part that opens into the halls: join it to the roads beside it.
        for (u32 n = 0; n < surfaceCount; ++n)
            if (p.distanceToFootprint(life.nodes[n].pos.x, life.nodes[n].pos.z) <= 4.0f) b.link(static_cast<u32>(hallNode[i]), n);
    }

    if (life.nodes.empty()) return life;
    const glm::vec3 centre{static_cast<float>(plan.site.centerX) + 0.5f, surface(plan.site.centerX, plan.site.centerZ),
        static_cast<float>(plan.site.centerZ) + 0.5f};
    // The square: the point nearest the centre that most of the town can reach.
    {
        float best = std::numeric_limits<float>::max();
        size_t bestReach = 0;
        for (u32 i = 0; i < life.nodes.size(); ++i)
        {
            const float d = flat2(life.nodes[i].pos, centre);
            if (d >= best + 1e-3f) continue;
            const size_t reach = life.reachableFrom(i);
            if (reach * 2 < bestReach) continue;
            best = d;
            bestReach = std::max(bestReach, reach);
            life.square = i;
        }
    }
    // Farms, and the night spot: by the inn (a civic part), else the square.
    std::vector<bool> joined(life.nodes.size(), false); // reachable from the square
    {
        std::deque<u32> open{life.square};
        joined[life.square] = true;
        while (!open.empty())
        {
            const u32 u = open.front();
            open.pop_front();
            for (u32 v : life.nodes[u].links)
                if (!joined[v])
                {
                    joined[v] = true;
                    open.push_back(v);
                }
        }
    }
    life.nightSpot = life.square;
    float innBest = std::numeric_limits<float>::max();
    for (size_t i = 0; i < plan.parts.size(); ++i)
    {
        const auto& p = plan.parts[i];
        const std::string_view d = districtOf(p);
        const glm::vec3 c{static_cast<float>(p.minX) + static_cast<float>(p.sizeX) * 0.5f, static_cast<float>(p.groundY),
            static_cast<float>(p.minZ) + static_cast<float>(p.sizeZ) * 0.5f};
        auto entry = [&]() -> u32 { // the reachable graph point nearest the part's edge
            u32 best = life.square;
            float bd = std::numeric_limits<float>::max();
            for (u32 n = 0; n < life.nodes.size(); ++n)
            {
                if (life.nodes[n].underground != !p.level) continue;
                const float dd = p.distanceToFootprint(life.nodes[n].pos.x, life.nodes[n].pos.z) + std::abs(life.nodes[n].pos.y - c.y);
                if (dd < bd && joined[n])
                {
                    bd = dd;
                    best = n;
                }
            }
            return best;
        };
        if (d == "farm")
            life.farms.push_back({p.minX, p.minZ, p.minX + p.sizeX - 1, p.minZ + p.sizeZ - 1, static_cast<float>(p.groundY),
                hallNode[i] >= 0 ? static_cast<u32>(hallNode[i]) : entry(), !p.level});
        else if (d == "civic")
        {
            const float dist = flat2(c, centre);
            if (dist < innBest)
            {
                innBest = dist;
                life.nightSpot = hallNode[i] >= 0 ? static_cast<u32>(hallNode[i]) : entry();
            }
        }
    }
    return life;
}

} // namespace bq
