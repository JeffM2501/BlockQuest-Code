#include "bq/worldgen/TownStart.h"

#include "bq/worldgen/TownPlanner.h"
#include "bq/worldgen/WorldGenerator.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <deque>
#include <set>
#include <tuple>
#include <utility>

namespace bq
{

namespace
{

constexpr float kFromKeeper = 2.0f;

glm::vec3 standingOn(const glm::ivec3& cell) { return {static_cast<float>(cell.x) + 0.5f, static_cast<float>(cell.y), static_cast<float>(cell.z) + 0.5f}; }

} // namespace

std::vector<glm::vec3> indoorSpots(const PlacedStamp& b, const std::string& tag, glm::vec3* anchor)
{
    std::optional<glm::ivec3> from;
    for (const auto& m : b.markers())
        if (m.type == StampMarkerType::NpcAnchor && m.tag == tag) from = m.pos;
    if (!from) return {};
    const i32 y = from->y, top = b.baseY() + b.stamp->body.size.y;
    const auto air = [&](i32 x, i32 ay, i32 z)
    {
        const Voxel v = b.voxelAt(x, ay, z);
        return v.bits != kStampKeepVoxel.bits && v.isEmpty();
    };
    const auto room = [&](i32 x, i32 z) // one can stand here, indoors
    {
        const Voxel floor = b.voxelAt(x, y - 1, z);
        if (floor.bits == kStampKeepVoxel.bits || floor.shape() != VoxelShape::Full || !air(x, y, z) || !air(x, y + 1, z)) return false;
        for (i32 ry = y + 2; ry < top; ++ry)
            if (const Voxel v = b.voxelAt(x, ry, z); v.bits != kStampKeepVoxel.bits && !v.isEmpty()) return true;
        return false;
    };
    std::set<std::pair<i32, i32>> seen{{from->x, from->z}};
    std::deque<std::pair<i32, i32>> open{{from->x, from->z}};
    std::vector<glm::vec3> spots;
    const glm::vec3 keeper = standingOn(*from);
    while (!open.empty())
    {
        const auto [x, z] = open.front();
        open.pop_front();
        bool clear = true;
        for (i32 dz = -1; dz <= 1; ++dz)
            for (i32 dx = -1; dx <= 1; ++dx) clear = clear && room(x + dx, z + dz);
        const glm::vec3 at = standingOn({x, y, z});
        if (clear && glm::length(at - keeper) >= kFromKeeper) spots.push_back(at);
        for (const auto& [dx, dz] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}})
            if (room(x + dx, z + dz) && seen.insert({x + dx, z + dz}).second) open.push_back({x + dx, z + dz});
    }
    std::sort(spots.begin(), spots.end(), [&](const glm::vec3& a, const glm::vec3& c)
    {
        const float da = glm::length(a - keeper), dc = glm::length(c - keeper);
        return da != dc ? da < dc : std::pair(a.z, a.x) < std::pair(c.z, c.x);
    });
    if (anchor) *anchor = keeper;
    return spots;
}

std::optional<TownStart> startInTown(const TownPlan& plan)
{
    if (!plan.ok() || !plan.site.def) return std::nullopt;
    for (const auto& part : plan.parts)
    {
        TownStart s{plan.site.name, plan.site.def->id, {}, {}};
        s.spots = indoorSpots(part, "innkeeper", &s.keeper);
        if (!s.spots.empty()) return s;
    }
    return std::nullopt;
}

std::optional<TownStart> findTownStart(const WorldGenerator& gen, float reach)
{
    const TownPlanner& towns = gen.placer().towns();
    if (!towns.enabled() || towns.regionSize() <= 0) return std::nullopt;
    const float size = static_cast<float>(towns.regionSize());
    const auto distance = [](const TownSite& s)
    { return std::hypot(static_cast<float>(s.centerX), static_cast<float>(s.centerZ)); };
    const auto walled = [](const TownDef& d)
    { return std::find(d.districts.begin(), d.districts.end(), "wall") != d.districts.end(); };
    std::vector<TownSite> sites; // found, not yet tried
    // Squares of regions around the origin. Ring r + 1 is at least r regions away, so any town nearer
    // than that is the nearest there is, and the rest of the world needn't be looked at.
    for (i32 r = 0; static_cast<float>(r - 1) * size <= reach || !sites.empty(); ++r)
    {
        const float settled = static_cast<float>(r) * size;
        if (static_cast<float>(r - 1) * size <= reach)
            for (i32 z = -r; z <= r; ++z)
                for (i32 x = -r; x <= r; ++x)
                    if (std::max(std::abs(x), std::abs(z)) == r)
                        if (auto s = towns.siteInRegion(x, z); s && s->def && walled(*s->def) && distance(*s) <= reach)
                            sites.push_back(std::move(*s));
        std::sort(sites.begin(), sites.end(), [&](const TownSite& a, const TownSite& b)
        { return std::tuple(distance(a), a.regionZ, a.regionX) < std::tuple(distance(b), b.regionZ, b.regionX); });
        while (!sites.empty() && distance(sites.front()) <= settled)
        {
            if (const auto plan = towns.planInRegion(sites.front().regionX, sites.front().regionZ))
                if (auto s = startInTown(*plan)) return s;
            sites.erase(sites.begin());
        }
    }
    return std::nullopt;
}

} // namespace bq
