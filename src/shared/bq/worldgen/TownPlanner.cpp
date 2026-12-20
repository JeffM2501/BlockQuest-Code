#include "bq/worldgen/TownPlanner.h"

#include "bq/core/Log.h"
#include "bq/worldgen/Noise.h"
#include "bq/worldgen/TerrainShaper.h"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <sol/sol.hpp>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <tuple>
#include <variant>

namespace bq
{

namespace
{

constexpr i64 kInstructionBudget = 50'000'000; // per layout
constexpr size_t kMemoryLimit = 64u << 20;      // per layout state

// Natural-height statistics over a rectangle (every other cell plus the far corner, like the
// ordinary POI placer).
struct GroundStats
{
    float avg = 0.0f, lo = 0.0f, hi = 0.0f;
};

GroundStats groundOver(const TerrainShaper& shaper, i32 minX, i32 minZ, i32 sizeX, i32 sizeZ)
{
    float lo = 1e30f, hi = -1e30f, sum = 0.0f;
    int count = 0;
    auto at = [&](i32 x, i32 z)
    {
        const float v = shaper.naturalHeight(static_cast<float>(x), static_cast<float>(z));
        lo = std::min(lo, v);
        hi = std::max(hi, v);
        sum += v;
        ++count;
    };
    for (i32 z = 0; z < sizeZ; z += 2)
        for (i32 x = 0; x < sizeX; x += 2) at(minX + x, minZ + z);
    at(minX + sizeX - 1, minZ + sizeZ - 1);
    return {sum / static_cast<float>(count), lo, hi};
}

i32 floorToI32(double v) { return static_cast<i32>(std::floor(v)); }

// Optional fields of a Lua argument table.
double num(const sol::table& t, const char* key, double fallback)
{
    const sol::object o = t[key];
    return o.get_type() == sol::type::number ? o.as<double>() : fallback;
}
std::string str(const sol::table& t, const char* key, const std::string& fallback)
{
    const sol::object o = t[key];
    return o.get_type() == sol::type::string ? o.as<std::string>() : fallback;
}
bool flag(const sol::table& t, const char* key, bool fallback)
{
    const sol::object o = t[key];
    return o.get_type() == sol::type::boolean ? o.as<bool>() : fallback;
}

// The Lua side of one layout run: limits, the RNG and what has been placed so far.
struct Builder
{
    Builder(const TownSite& s, TownPlan& p) : site(s), plan(p) {}
    const TownSite& site;
    TownPlan& plan;
    u64 rng = 0;
    i64 budgetLeft = kInstructionBudget;
    size_t memUsed = 0;

    struct Taken
    {
        i32 minX, minZ, maxX, maxZ; // footprint (inclusive)
        i32 minY, maxY;             // vertical extent (inclusive)
        bool plaza = false;         // a levelled square parts may stand on (on_plaza)
        i32 groundY = 0;
        bool road = false;          // a road: parts may touch it (no gap)
    };
    std::vector<Taken> taken;

    u64 next()
    {
        rng += 0x9E3779B97F4A7C15ull;
        u64 z = rng;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    double unit() { return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0); }

    bool overlaps(const Taken& t, i32 gap, bool skipPlazas = false) const
    {
        for (const auto& o : taken)
        {
            const i32 g = o.road ? 0 : gap;
            if (!(skipPlazas && o.plaza) && t.minX - g <= o.maxX && t.maxX + g >= o.minX && t.minZ - g <= o.maxZ && t.maxZ + g >= o.minZ && t.minY <= o.maxY &&
                t.maxY >= o.minY)
                return true;
        }
        return false;
    }
};

Builder& builderOf(lua_State* L) { return **static_cast<Builder**>(lua_getextraspace(L)); }

void* luaAlloc(void* ud, void* ptr, size_t osize, size_t nsize)
{
    auto* b = static_cast<Builder*>(ud);
    if (!ptr) osize = 0;
    if (nsize == 0)
    {
        b->memUsed -= osize;
        std::free(ptr);
        return nullptr;
    }
    if (nsize > osize && b->memUsed - osize + nsize > kMemoryLimit) return nullptr;
    void* p = std::realloc(ptr, nsize);
    if (p) b->memUsed = b->memUsed - osize + nsize;
    return p;
}

void countHook(lua_State* L, lua_Debug*)
{
    Builder& b = builderOf(L);
    b.budgetLeft -= 1000;
    if (b.budgetLeft <= 0) luaL_error(L, "instruction limit exceeded (%d per town layout)", static_cast<int>(kInstructionBudget));
}

sol::object toLua(sol::state_view lua, const nlohmann::json& j)
{
    switch (j.type())
    {
        case nlohmann::json::value_t::object:
        {
            sol::table t = lua.create_table();
            for (const auto& [k, v] : j.items()) t[k] = toLua(lua, v);
            return t;
        }
        case nlohmann::json::value_t::array:
        {
            sol::table t = lua.create_table();
            int i = 1;
            for (const auto& v : j) t[i++] = toLua(lua, v);
            return t;
        }
        case nlohmann::json::value_t::string: return sol::make_object(lua, j.get<std::string>());
        case nlohmann::json::value_t::boolean: return sol::make_object(lua, j.get<bool>());
        case nlohmann::json::value_t::number_integer:
        case nlohmann::json::value_t::number_unsigned: return sol::make_object(lua, j.get<long long>());
        case nlohmann::json::value_t::number_float: return sol::make_object(lua, j.get<double>());
        default: return sol::make_object(lua, sol::lua_nil);
    }
}

// Helpers every layout script gets, written in Lua on top of the C++ calls.
constexpr const char* kPrelude = R"lua(
local ctx = ...
local rng = {}
function rng.float() return ctx._random() end
function rng.int(a, b) return ctx._random_int(a, b) end
function rng.chance(p) return ctx._random() < p end
function rng.pick(list)
  if #list == 0 then return nil end
  return list[ctx._random_int(1, #list)]
end
function rng.shuffle(list)
  for i = #list, 2, -1 do
    local j = ctx._random_int(1, i)
    list[i], list[j] = list[j], list[i]
  end
  return list
end
-- Pick from a list by weight: weights[i] (a number) or list[i][key].
function rng.weighted(list, weights)
  local total = 0
  for i = 1, #list do
    local w = type(weights) == "table" and weights[i] or list[i][weights or "weight"] or 1
    total = total + w
  end
  if total <= 0 then return nil end
  local r = ctx._random() * total
  for i = 1, #list do
    local w = type(weights) == "table" and weights[i] or list[i][weights or "weight"] or 1
    r = r - w
    if r < 0 then return list[i], i end
  end
  return list[#list], #list
end
ctx.rng = rng
local libs, getlib = {}, _town_lib
_town_lib = nil
function require(name)
  local v = libs[name]
  if v == nil then
    v = getlib(name)()
    if v == nil then v = true end
    libs[name] = v
  end
  return v
end
-- The rotation that turns a part's front (its south side, +z, as authored) to face `dir`.
function ctx.facing(dir)
  local r = ({ S = 0, W = 1, N = 2, E = 3 })[dir]
  if r == nil then error("facing: dir must be N, E, S or W", 2) end
  return r
end
)lua";

} // namespace

std::optional<std::string> compileTownScript(std::string_view source, std::string_view chunkName)
{
    lua_State* L = luaL_newstate();
    const std::string name = "@" + std::string(chunkName);
    const int rc = luaL_loadbufferx(L, source.data(), source.size(), name.c_str(), "t");
    std::optional<std::string> err;
    if (rc != LUA_OK) err = lua_tostring(L, -1);
    lua_close(L);
    return err;
}

namespace
{
constexpr float kStreetStep = 2.0f;   // metres between profile points
constexpr int kStreetAverage = 8;     // profile points averaged either side (about 16 m)
constexpr float kStreetGrade = 0.15f; // steepest street (rise per metre)
constexpr float kStreetBand = 2.5f;   // metres beside a street over which the ground blends back

// Where a column centre falls along a street (t, 0..1) and how far it is from the centre line.
// Streets run between the centres of their end cells.
float streetDistance(const TownRoad& r, float px, float pz, float* t)
{
    const float ax = static_cast<float>(r.x1) + 0.5f, az = static_cast<float>(r.z1) + 0.5f;
    const float dx = static_cast<float>(r.x2 - r.x1), dz = static_cast<float>(r.z2 - r.z1);
    const float len2 = dx * dx + dz * dz;
    float u = len2 > 0.0f ? ((px - ax) * dx + (pz - az) * dz) / len2 : 0.0f;
    u = std::clamp(u, 0.0f, 1.0f);
    *t = u;
    const float ex = px - ax - u * dx, ez = pz - az - u * dz;
    return std::sqrt(ex * ex + ez * ez);
}
} // namespace

float TownRoad::heightAt(float t) const
{
    const auto& p = *profile;
    if (p.size() == 1) return p[0];
    const float f = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(p.size() - 1);
    const size_t k = std::min(static_cast<size_t>(f), p.size() - 2);
    return p[k] + (p[k + 1] - p[k]) * (f - static_cast<float>(k));
}

void TownPlanner::profileStreets(TownPlan& plan) const
{
    // The land the streets cross: natural, levelled by the town's parts, under its hills.
    auto shaped = [&](float x, float z)
    {
        const i32 ix = static_cast<i32>(std::floor(x)), iz = static_cast<i32>(std::floor(z));
        const float h = m_shaper.naturalHeight(static_cast<float>(ix), static_cast<float>(iz));
        return applyMounds(levelHeight(h, plan.parts, ix, iz), plan.mounds, ix, iz);
    };
    std::vector<size_t> done;
    for (size_t i = 0; i < plan.roads.size(); ++i)
    {
        TownRoad& r = plan.roads[i];
        if (r.rect) continue;
        const float ax = static_cast<float>(r.x1) + 0.5f, az = static_cast<float>(r.z1) + 0.5f;
        const float dx = static_cast<float>(r.x2 - r.x1), dz = static_cast<float>(r.z2 - r.z1);
        const size_t n = std::max<size_t>(1, static_cast<size_t>(std::ceil(std::sqrt(dx * dx + dz * dz) / kStreetStep)));
        const float step = std::sqrt(dx * dx + dz * dz) / static_cast<float>(n);
        std::vector<float> land(n + 1), y(n + 1);
        std::vector<u8> fixed(n + 1, 0);
        for (size_t k = 0; k <= n; ++k)
        {
            const float f = static_cast<float>(k) / static_cast<float>(n);
            const float px = ax + dx * f, pz = az + dz * f;
            land[k] = shaped(px, pz);
            // Through a levelled part (a gate, a plaza): its level.
            for (const auto& p : plan.parts)
                if (p.level && p.distanceToFootprint(px, pz) <= 0.0f)
                {
                    y[k] = static_cast<float>(p.groundY);
                    fixed[k] = 1;
                    break;
                }
            // Across a street already graded: its height there, so crossings are flat.
            for (size_t j : done)
            {
                if (fixed[k]) break;
                const TownRoad& o = plan.roads[j];
                float t = 0.0f;
                if (streetDistance(o, px, pz, &t) <= o.halfWidth + r.halfWidth)
                {
                    y[k] = o.heightAt(t);
                    fixed[k] = 1;
                }
            }
        }
        // Free ends meet the land as it is (the edge of town, a wall, a door).
        if (!fixed[0]) y[0] = land[0];
        if (!fixed[n]) y[n] = land[n];
        fixed[0] = fixed[n] = 1;
        // The rest: the land averaged over about 16 m, then held to kStreetGrade from what's fixed.
        for (size_t k = 1; k < n; ++k)
        {
            if (fixed[k]) continue;
            float sum = 0.0f;
            int used = 0;
            for (size_t q = k >= static_cast<size_t>(kStreetAverage) ? k - kStreetAverage : 0; q <= std::min(n, k + kStreetAverage); ++q)
            {
                sum += land[q];
                ++used;
            }
            y[k] = sum / static_cast<float>(used);
        }
        // Between two fixed points too far apart in height for that grade, the street takes the
        // even slope it needs (a steep street rather than a step).
        std::vector<float> rise(n + 1, kStreetGrade * step);
        for (size_t a = 0; a < n;)
        {
            size_t b = a + 1;
            while (!fixed[b]) ++b;
            const float need = std::abs(y[b] - y[a]) / static_cast<float>(b - a) * 1.02f;
            for (size_t k = a; k <= b; ++k) rise[k] = std::max(rise[k], need);
            a = b;
        }
        for (int pass = 0; pass < 2; ++pass)
        {
            for (size_t k = 1; k <= n; ++k)
                if (!fixed[k]) y[k] = std::clamp(y[k], y[k - 1] - rise[k], y[k - 1] + rise[k]);
            for (size_t k = n; k-- > 0;)
                if (!fixed[k]) y[k] = std::clamp(y[k], y[k + 1] - rise[k], y[k + 1] + rise[k]);
        }
        r.profile = std::make_shared<const std::vector<float>>(std::move(y));
        done.push_back(i);
    }
}

float gradeTownRoads(float h, const std::vector<TownRoad>& roads, const std::vector<PlacedStamp>& placements, i32 x, i32 z, float* weight)
{
    if (weight) *weight = 0.0f;
    if (roads.empty()) return h;
    const float px = static_cast<float>(x) + 0.5f, pz = static_cast<float>(z) + 0.5f;
    float bestW = 0.0f, bestY = 0.0f;
    for (const auto& r : roads)
    {
        if (r.rect || !r.profile) continue;
        const float reach = r.halfWidth + kStreetBand;
        if (px < static_cast<float>(std::min(r.x1, r.x2)) + 0.5f - reach || px > static_cast<float>(std::max(r.x1, r.x2)) + 0.5f + reach ||
            pz < static_cast<float>(std::min(r.z1, r.z2)) + 0.5f - reach || pz > static_cast<float>(std::max(r.z1, r.z2)) + 0.5f + reach)
            continue;
        float t = 0.0f;
        const float d = streetDistance(r, px, pz, &t);
        if (d >= reach) continue;
        float w = 1.0f;
        if (d > r.halfWidth)
        {
            const float s = 1.0f - (d - r.halfWidth) / kStreetBand;
            w = s * s * (3.0f - 2.0f * s);
        }
        if (w > bestW)
        {
            bestW = w;
            bestY = r.heightAt(t);
        }
    }
    if (bestW <= 0.0f) return h;
    for (const auto& p : placements)
        if (p.level && p.distanceToFootprint(px, pz) <= 0.0f) return h; // a building's own level wins
    if (weight) *weight = bestW;
    return h + (bestY - h) * bestW;
}

bool TownRoad::covers(i32 x, i32 z) const
{
    if (rect) return x >= std::min(x1, x2) && x <= std::max(x1, x2) && z >= std::min(z1, z2) && z <= std::max(z1, z2);
    // Distance from the cell centre to the segment between the two cell centres (squared, exact
    // enough: + - * / only).
    const float px = static_cast<float>(x - x1), pz = static_cast<float>(z - z1);
    const float dx = static_cast<float>(x2 - x1), dz = static_cast<float>(z2 - z1);
    const float len2 = dx * dx + dz * dz;
    float t = len2 > 0.0f ? (px * dx + pz * dz) / len2 : 0.0f;
    t = std::clamp(t, 0.0f, 1.0f);
    const float ex = px - t * dx, ez = pz - t * dz;
    return ex * ex + ez * ez <= halfWidth * halfWidth;
}

int TownPlan::count(std::string_view district) const
{
    int n = 0;
    for (const auto& p : parts)
        if (p.stamp->meta.town && p.stamp->meta.town->district == district) ++n;
    return n;
}

TownPlanner::TownPlanner(u64 seed, const TerrainShaper& shaper, const StampLibrary& library, const TownDatabase& towns, const TownParams& params,
    i32 poiRegion)
    : m_seed(gen::subSeed(seed, 0x70A5)), m_shaper(shaper), m_library(library), m_towns(towns), m_params(params), m_poiRegion(poiRegion), m_enabled(params.enabled && !towns.empty() && params.density > 0.0f)
{
}

TownPlanner::~TownPlanner() = default;

std::optional<TownSite> TownPlanner::siteInRegion(i32 trx, i32 trz) const
{
    if (!m_enabled) return std::nullopt;
    const u64 key = (static_cast<u64>(static_cast<u32>(trx)) << 32) | static_cast<u32>(trz);
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_sites.find(key); it != m_sites.end()) return it->second;
    }
    auto site = computeSite(trx, trz); // identical if two threads race
    std::lock_guard lock(m_mutex);
    if (m_sites.size() > 16384) m_sites.clear();
    m_sites.emplace(key, site);
    return site;
}

std::optional<TownSite> TownPlanner::computeSite(i32 trx, i32 trz) const
{
    const i32 R = m_params.region;
    const i32 ox = trx * R, oz = trz * R;
    const auto& biomes = m_shaper.data().biomes;
    const u64 h = gen::hashCoords(m_seed, trx, trz);
    const int centreBiome = m_shaper.biomeAt(static_cast<float>(ox + R / 2), static_cast<float>(oz + R / 2));
    const BiomeDef& cb = biomes[static_cast<size_t>(centreBiome)];
    if (gen::hashToUnit(h) >= m_params.density * cb.townDensity) return std::nullopt;

    auto allowedIn = [&](const TownDef& d, int biome)
    {
        if (d.biomes.empty()) return true;
        return std::find(d.biomes.begin(), d.biomes.end(), biomes[static_cast<size_t>(biome)].name) != d.biomes.end();
    };
    // The type is picked from the biome at each candidate centre (not the region centre), so a
    // small biome such as snow still gets its own towns.
    auto choose = [&](int biome, u64 hash) -> const TownDef*
    {
        const BiomeDef& b = biomes[static_cast<size_t>(biome)];
        auto weightOf = [&](const TownDef& d)
        {
            float w = d.weight;
            for (const auto& [name, mul] : b.townWeights)
                if (name == d.id) w *= mul;
            return w;
        };
        float total = 0.0f;
        for (const auto& d : m_towns.towns())
            if (allowedIn(d, biome)) total += std::max(weightOf(d), 0.0f);
        if (total <= 0.0f) return nullptr;
        float pick = gen::hashToUnit(hash) * total;
        const TownDef* chosen = nullptr;
        for (const auto& d : m_towns.towns())
        {
            const float w = weightOf(d);
            if (!allowedIn(d, biome) || w <= 0.0f) continue;
            chosen = &d;
            pick -= w;
            if (pick < 0.0f) break;
        }
        return chosen;
    };
    i32 maxRadius = 0;
    for (const auto& d : m_towns.towns())
        maxRadius = std::max(maxRadius, d.radius);

    // The square (and 16 m around it) stays inside the region: towns never meet.
    const i32 margin = maxRadius + 16;
    const i32 span = R - 2 * margin;
    if (span <= 0) return std::nullopt;

    // Minimum centre-to-centre spacing across nearby regions, ordered by a deterministic per-region
    // priority so the result never depends on which region or chunk is queried first.
    const double minDist = static_cast<double>(m_params.minDistance);
    const double minDist2 = minDist * minDist;
    const i32 neighborReach = minDist > static_cast<double>(2 * margin) ? 1 + static_cast<i32>(std::floor((minDist - static_cast<double>(2 * margin)) / static_cast<double>(R))) : 0;
    struct Neighbor
    {
        u64 prio;
        i32 rx, rz;
        i32 boxMinX, boxMaxX, boxMinZ, boxMaxZ;
        bool queried = false;
        std::optional<TownSite> site;
    };
    std::vector<Neighbor> neighbors;
    bool neighborsBuilt = false;
    auto tooCloseToNeighbor = [&](i32 cx, i32 cz) -> bool
    {
        if (neighborReach <= 0) return false;
        if (!neighborsBuilt)
        {
            neighborsBuilt = true;
            const u64 prioSeed = gen::subSeed(m_seed, 0xD157ull);
            const u64 myPrio = gen::hashCoords(prioSeed, trx, trz);
            for (i32 dz = -neighborReach; dz <= neighborReach; ++dz)
                for (i32 dx = -neighborReach; dx <= neighborReach; ++dx)
                {
                    if (dx == 0 && dz == 0) continue;
                    const i32 nx = trx + dx, nz = trz + dz;
                    const u64 np = gen::hashCoords(prioSeed, nx, nz);
                    if (!(std::tie(np, nz, nx) > std::tie(myPrio, trz, trx))) continue;
                    neighbors.push_back(
                        {np, nx, nz, nx * R + margin, nx * R + margin + span - 1, nz * R + margin, nz * R + margin + span - 1, false, std::nullopt});
                }
            std::sort(neighbors.begin(), neighbors.end(), [](const Neighbor& a, const Neighbor& b)
            { return std::tie(a.prio, a.rz, a.rx) > std::tie(b.prio, b.rz, b.rx); });
        }
        for (auto& n : neighbors)
        {
            const double bdx = static_cast<double>(cx - std::clamp(cx, n.boxMinX, n.boxMaxX));
            const double bdz = static_cast<double>(cz - std::clamp(cz, n.boxMinZ, n.boxMaxZ));
            if (bdx * bdx + bdz * bdz >= minDist2) continue;
            if (!n.queried)
            {
                n.site = siteInRegion(n.rx, n.rz);
                n.queried = true;
            }
            if (n.site)
            {
                const double sdx = static_cast<double>(cx - n.site->centerX);
                const double sdz = static_cast<double>(cz - n.site->centerZ);
                if (sdx * sdx + sdz * sdz < minDist2) return true;
            }
        }
        return false;
    };

    for (u64 attempt = 0; attempt < 8; ++attempt)
    {
        const u64 hc = gen::mix64(h ^ (32u + attempt));
        TownSite s;
        s.regionX = trx;
        s.regionZ = trz;
        s.centerX = ox + margin + static_cast<i32>(hc % static_cast<u64>(span));
        s.centerZ = oz + margin + static_cast<i32>((hc >> 32) % static_cast<u64>(span));
        s.biome = m_shaper.biomeAt(static_cast<float>(s.centerX), static_cast<float>(s.centerZ));
        const TownDef* chosen = choose(s.biome, gen::mix64(hc ^ 1u));
        if (!chosen) continue;
        s.def = chosen;
        s.radius = chosen->radius;
        if (m_params.spawnClearance > 0.0f)
        {
            const float dx = static_cast<float>(std::max({s.minX(), 0, -s.maxX()}));
            const float dz = static_cast<float>(std::max({s.minZ(), 0, -s.maxZ()}));
            if (dx * dx + dz * dz < m_params.spawnClearance * m_params.spawnClearance) continue;
        }
        // Relief: the natural height range over a 9 x 9 grid across the square.
        float lo = 1e30f, hi = -1e30f;
        for (i32 gz = 0; gz <= 8; ++gz)
            for (i32 gx = 0; gx <= 8; ++gx)
            {
                const float v = m_shaper.naturalHeight(static_cast<float>(s.minX() + gx * s.radius / 4), static_cast<float>(s.minZ() + gz * s.radius / 4));
                lo = std::min(lo, v);
                hi = std::max(hi, v);
            }
        const float relief = hi - lo;
        if (relief < chosen->minRelief || relief > chosen->maxRelief) continue;
        if (lo < static_cast<float>(kWorldMinY + 24) || hi > static_cast<float>(kWorldMaxY - 40)) continue;
        if (tooCloseToNeighbor(s.centerX, s.centerZ)) continue;
        s.seed = gen::mix64(hc ^ 0x5EEDull);
        s.theme = m_towns.themeFor(*chosen, biomes[static_cast<size_t>(s.biome)].name);
        s.name = m_towns.townName(*chosen, s.seed);
        return s;
    }
    return std::nullopt;
}

bool TownPlanner::coversPoiRegion(i32 rx, i32 rz) const
{
    if (!m_enabled) return false;
    const i32 x0 = rx * m_poiRegion, z0 = rz * m_poiRegion, x1 = x0 + m_poiRegion - 1, z1 = z0 + m_poiRegion - 1;
    for (i32 tz = regionOf(z0); tz <= regionOf(z1); ++tz)
        for (i32 tx = regionOf(x0); tx <= regionOf(x1); ++tx)
            if (auto s = siteInRegion(tx, tz))
                if (s->minX() - 4 <= x1 && s->maxX() + 4 >= x0 && s->minZ() - 4 <= z1 && s->maxZ() + 4 >= z0) return true;
    return false;
}

std::vector<std::shared_ptr<const TownPlan>> TownPlanner::plansTouching(i32 minX, i32 minZ, i32 maxX, i32 maxZ) const
{
    std::vector<std::shared_ptr<const TownPlan>> out;
    if (!m_enabled) return out;
    for (i32 tz = regionOf(minZ); tz <= regionOf(maxZ); ++tz)
        for (i32 tx = regionOf(minX); tx <= regionOf(maxX); ++tx)
        {
            auto s = siteInRegion(tx, tz);
            // The layout stays inside the square, bands included: no Lua for chunks far from it.
            if (!s || s->minX() > maxX || s->maxX() < minX || s->minZ() > maxZ || s->maxZ() < minZ) continue;
            auto plan = planInRegion(tx, tz);
            if (plan && plan->ok() && plan->minX <= maxX && plan->maxX >= minX && plan->minZ <= maxZ && plan->maxZ >= minZ) out.push_back(std::move(plan));
        }
    return out;
}

std::shared_ptr<const TownPlan> TownPlanner::planInRegion(i32 trx, i32 trz) const
{
    auto site = siteInRegion(trx, trz);
    if (!site) return nullptr;
    const u64 key = (static_cast<u64>(static_cast<u32>(trx)) << 32) | static_cast<u32>(trz);
    std::shared_future<std::shared_ptr<const TownPlan>> future;
    std::promise<std::shared_ptr<const TownPlan>> promise;
    bool mine = false;
    {
        std::lock_guard lock(m_mutex);
        if (auto it = m_plans.find(key); it != m_plans.end()) future = it->second;
        else
        {
            if (m_plans.size() > 64) m_plans.clear(); // holders keep their plans alive
            future = promise.get_future().share();
            m_plans.emplace(key, future);
            mine = true;
        }
    }
    // One thread lays a town out; others asking at the same time wait for that result.
    if (mine) promise.set_value(layout(*site));
    return future.get();
}

std::shared_ptr<const TownPlan> TownPlanner::planAt(const TownDef& def, i32 centerX, i32 centerZ, u64 seed) const
{
    TownSite s;
    s.def = &def;
    s.centerX = centerX;
    s.centerZ = centerZ;
    s.radius = def.radius;
    s.regionX = regionOf(centerX);
    s.regionZ = regionOf(centerZ);
    s.biome = m_shaper.biomeAt(static_cast<float>(centerX), static_cast<float>(centerZ));
    s.seed = seed;
    s.theme = m_towns.themeFor(def, m_shaper.data().biomes[static_cast<size_t>(s.biome)].name);
    s.name = m_towns.townName(def, seed);
    return layout(s);
}

const CookedStamp* TownPlanner::themed(const CookedStamp& part, const TownTheme* theme) const
{
    if (!theme || theme->ids.empty()) return &part;
    std::lock_guard lock(m_stampMutex);
    auto& slot = m_themed[{&part, theme}];
    if (!slot)
    {
        auto c = std::make_unique<CookedStamp>(part);
        for (auto& v : c->body.voxels) v = theme->apply(v);
        if (c->foundationId != 0) c->foundationId = theme->map(c->foundationId);
        slot = std::move(c);
    }
    return slot.get();
}

const CookedStamp* TownPlanner::plazaStamp(i32 sizeX, i32 sizeZ, i32 leveling) const
{
    std::lock_guard lock(m_stampMutex);
    auto& slot = m_plazas[{sizeX, sizeZ, leveling}];
    if (!slot)
    {
        auto c = std::make_unique<CookedStamp>();
        c->meta.id = "town_plaza";
        c->meta.type = "town_part";
        c->meta.size = {sizeX, 1, sizeZ};
        c->meta.anchor = {0, 0, 0};
        c->meta.blend.foundationDepth = 0;
        c->meta.blend.levelingRadius = leveling;
        c->meta.town = TownPartInfo{"plaza", {}, {}, false};
        c->body.size = c->meta.size;
        c->body.voxels.assign(static_cast<size_t>(sizeX * sizeZ), kStampKeepVoxel);
        slot = std::move(c);
    }
    return slot.get();
}

std::shared_ptr<const TownPlan> TownPlanner::layout(const TownSite& site) const
{
    auto plan = std::make_shared<TownPlan>();
    plan->site = site;
    const TownDef& def = *site.def;
    Builder b(site, *plan);
    b.rng = site.seed;

    const u64 keyBase = gen::hashCoords(0x70E7ull, site.regionX, site.regionZ, site.centerX ^ site.centerZ);
    const BiomeDef& siteBiome = m_shaper.data().biomes[static_cast<size_t>(site.biome)];

    // Try to place a part; the PlacedStamp, or why it can't go there.
    auto tryPlace = [&](const sol::table& a, Builder::Taken* takenOut) -> std::variant<PlacedStamp, std::string>
    {
        const std::string id = str(a, "part", "");
        const CookedStamp* part = m_library.find(id);
        if (!part || !part->meta.isTownPart()) return "unknown town part '" + id + "'";
        const int rot = static_cast<int>(num(a, "rot", 0.0)) & 3;
        const bool underground = str(a, "mode", part->meta.town->underground ? "underground" : "surface") == "underground";
        const i32 gap = floorToI32(num(a, "gap", 1.0));
        PlacedStamp p;
        p.rotation = rot;
        p.sizeX = (rot % 2 == 0) ? part->meta.size.x : part->meta.size.z;
        p.sizeZ = (rot % 2 == 0) ? part->meta.size.z : part->meta.size.x;
        p.minX = floorToI32(num(a, "x", static_cast<double>(site.centerX))) - p.sizeX / 2;
        p.minZ = floorToI32(num(a, "z", static_cast<double>(site.centerZ))) - p.sizeZ / 2;
        p.level = !underground;
        p.regionX = site.regionX;
        p.regionZ = site.regionZ;
        const i32 band = underground ? 0 : part->meta.blend.levelingRadius + 1;
        if (p.minX - band < site.minX() || p.minZ - band < site.minZ() || p.minX + p.sizeX - 1 + band > site.maxX() ||
            p.minZ + p.sizeZ - 1 + band > site.maxZ())
            return std::string("outside the town square");
        sol::optional<double> y = a.get<sol::optional<double>>("y");
        const bool onPlaza = !underground && flag(a, "on_plaza", false);
        if (onPlaza && !y)
        {
            // Stand on the plaza that holds the whole footprint, at its height.
            for (const auto& o : b.taken)
                if (o.plaza && p.minX >= o.minX && p.minZ >= o.minZ && p.minX + p.sizeX - 1 <= o.maxX && p.minZ + p.sizeZ - 1 <= o.maxZ)
                {
                    y = static_cast<double>(o.groundY);
                    break;
                }
            if (!y) return std::string("not on a plaza");
        }
        if (underground)
        {
            if (!y) return std::string("an underground part needs y (the world y of its anchor layer)");
            p.groundY = floorToI32(*y);
        }
        else
        {
            const GroundStats g = groundOver(m_shaper, p.minX, p.minZ, p.sizeX, p.sizeZ);
            const double maxSlope = num(a, "max_slope", static_cast<double>(part->meta.placement.maxSlope));
            if (!onPlaza && static_cast<double>(g.hi - g.lo) > maxSlope) return std::string("too steep");
            p.groundY = y ? floorToI32(*y) : floorToI32(static_cast<double>(g.avg) + 0.5);
            if (!y && !onPlaza && id == "town_sign")
            {
                // Keep the signpost fully above ground: sit at least as high as the terrain (and
                // any town mound) across its footprint and immediate neighbours.
                float hi = static_cast<float>(p.groundY);
                for (i32 gz = p.minZ - 1; gz <= p.minZ + p.sizeZ; ++gz)
                    for (i32 gx = p.minX - 1; gx <= p.minX + p.sizeX; ++gx)
                    {
                        const float h = applyMounds(m_shaper.naturalHeight(static_cast<float>(gx), static_cast<float>(gz)), b.plan.mounds, gx, gz);
                        hi = std::max(hi, h);
                    }
                p.groundY = static_cast<i32>(std::ceil(hi));
            }
        }
        p.stamp = part;
        const i32 bottom = p.baseY() - (underground ? 0 : part->meta.blend.foundationDepth);
        const i32 top = p.baseY() + part->meta.size.y - 1;
        if (bottom < kWorldMinY + 2 || top >= kWorldMaxY - 1) return std::string("outside the world's height");
        Builder::Taken t{p.minX, p.minZ, p.minX + p.sizeX - 1, p.minZ + p.sizeZ - 1, bottom, top, false, 0, false};
        if (!underground) t.maxY = std::max(top, p.groundY + 8); // keep the sky over surface parts clear
        if (b.overlaps(t, gap, onPlaza)) return std::string("overlaps another part");
        // Themes: the town's, unless the call names one ("" = none).
        const TownTheme* theme = site.theme;
        if (const sol::optional<std::string> th = a.get<sol::optional<std::string>>("theme"))
            theme = th->empty() ? nullptr : m_towns.theme(*th);
        p.stamp = themed(*part, theme);
        if (takenOut) *takenOut = t;
        return p;
    };

    sol::state lua(sol::default_at_panic, &luaAlloc, &b);
    *static_cast<Builder**>(lua_getextraspace(lua.lua_state())) = &b;
    lua.open_libraries(sol::lib::base, sol::lib::string, sol::lib::table, sol::lib::math, sol::lib::utf8);
    // Sandbox: no files, no bytecode, and nothing that differs between machines (math.random and
    // the transcendental functions; use ctx.rng and + - * / // % sqrt).
    for (const char* name : {"dofile", "loadfile", "load", "collectgarbage"}) lua[name] = sol::lua_nil;
    sol::table math = lua["math"];
    for (const char* name : {"random", "randomseed", "sin", "cos", "tan", "asin", "acos", "atan", "exp", "log"}) math[name] = sol::lua_nil;
    lua_sethook(lua.lua_state(), &countHook, LUA_MASKCOUNT, 1000);

    sol::table ctx = lua.create_table();
    ctx["id"] = def.id;
    ctx["name"] = def.name;
    ctx["tier"] = def.tier;
    ctx["town_name"] = site.name;
    ctx["x"] = site.centerX;
    ctx["z"] = site.centerZ;
    ctx["radius"] = site.radius;
    ctx["x1"] = site.minX();
    ctx["z1"] = site.minZ();
    ctx["x2"] = site.maxX();
    ctx["z2"] = site.maxZ();
    ctx["biome"] = siteBiome.name;
    ctx["theme"] = site.theme ? site.theme->id : std::string();
    ctx["seed"] = static_cast<long long>(site.seed & 0x1FFFFFFFFFFFFFull);
    ctx["districts"] = toLua(lua, nlohmann::json(def.districts));
    {
        auto pj = nlohmann::json::parse(def.paramsJson, nullptr, false);
        ctx["params"] = toLua(lua, pj.is_discarded() ? nlohmann::json::object() : pj);
    }
    ctx.set_function("_random", [&b]()
    { return b.unit(); });
    ctx.set_function("_random_int", [&b](long long lo, long long hi) -> long long
    {
        if (hi < lo) throw sol::error("rng.int: empty range");
        return lo + static_cast<long long>(b.next() % static_cast<u64>(hi - lo + 1));
    });
    ctx.set_function("log", [&plan](sol::variadic_args va)
    {
        std::string line;
        for (auto v : va)
        {
            if (!line.empty()) line += ' ';
            if (v.get_type() == sol::type::string) line += v.as<std::string>();
            else if (v.get_type() == sol::type::number) line += std::to_string(v.as<double>());
            else if (v.get_type() == sol::type::boolean) line += v.as<bool>() ? "true" : "false";
            else line += "nil";
        }
        if (plan->log.size() < 200) plan->log.push_back(line);
    });
    ctx.set_function("height", [this](double x, double z)
    { return static_cast<double>(m_shaper.naturalHeight(static_cast<float>(floorToI32(x)), static_cast<float>(floorToI32(z)))); });
    ctx.set_function("ground", [this](double x1, double z1, double x2, double z2)
    {
        const i32 ax = floorToI32(std::min(x1, x2)), az = floorToI32(std::min(z1, z2));
        const i32 w = floorToI32(std::max(x1, x2)) - ax + 1, d = floorToI32(std::max(z1, z2)) - az + 1;
        const GroundStats g = groundOver(m_shaper, ax, az, w, d);
        return std::make_tuple(static_cast<double>(g.avg), static_cast<double>(g.lo), static_cast<double>(g.hi));
    });
    ctx.set_function("biome_at", [this](double x, double z)
    {
        const int bi = m_shaper.biomeAt(static_cast<float>(floorToI32(x)), static_cast<float>(floorToI32(z)));
        return m_shaper.data().biomes[static_cast<size_t>(bi)].name;
    });
    auto partInfo = [](sol::state_view L, const CookedStamp& s)
    {
        sol::table t = L.create_table();
        t["id"] = s.meta.id;
        t["district"] = s.meta.town->district;
        t["tags"] = sol::as_table(s.meta.town->tags);
        t["biomes"] = sol::as_table(s.meta.town->biomes);
        t["underground"] = s.meta.town->underground;
        t["sx"] = s.meta.size.x;
        t["sy"] = s.meta.size.y;
        t["sz"] = s.meta.size.z;
        t["anchor_y"] = s.meta.anchor.y;
        t["leveling"] = s.meta.blend.levelingRadius;
        return t;
    };
    ctx.set_function("parts", [this, &siteBiome, partInfo](sol::this_state L, sol::optional<sol::table> filter)
    {
        std::string district, tag, biome = siteBiome.name;
        if (filter)
        {
            district = str(*filter, "district", "");
            tag = str(*filter, "tag", "");
            const sol::object bo = (*filter)["biome"];
            if (bo.get_type() == sol::type::string) biome = bo.as<std::string>();
            else if (bo.get_type() == sol::type::boolean && !bo.as<bool>()) biome.clear(); // biome = false: any
        }
        std::vector<const CookedStamp*> found;
        for (const auto& s : m_library.stamps())
        {
            if (!s.meta.isTownPart() || !s.meta.town) continue;
            const auto& t = *s.meta.town;
            if (!district.empty() && t.district != district) continue;
            if (!tag.empty() && std::find(t.tags.begin(), t.tags.end(), tag) == t.tags.end()) continue;
            if (!biome.empty() && !t.biomes.empty() && std::find(t.biomes.begin(), t.biomes.end(), biome) == t.biomes.end()) continue;
            found.push_back(&s);
        }
        std::sort(found.begin(), found.end(), [](const CookedStamp* a, const CookedStamp* c)
        { return a->meta.id < c->meta.id; });
        sol::state_view view(L);
        sol::table out = view.create_table();
        int i = 1;
        for (const auto* s : found) out[i++] = partInfo(view, *s);
        return out;
    });
    ctx.set_function("part", [this, partInfo](sol::this_state L, const std::string& id) -> sol::object
    {
        const CookedStamp* s = m_library.find(id);
        if (!s || !s->meta.isTownPart()) return sol::make_object(L, sol::lua_nil);
        return partInfo(sol::state_view(L), *s);
    });
    ctx.set_function("size", [this](const std::string& id, sol::optional<int> rot)
    {
        const CookedStamp* s = m_library.find(id);
        if (!s) throw sol::error("size: unknown part '" + id + "'");
        const bool turned = (rot.value_or(0) & 1) != 0;
        return std::make_tuple(turned ? s->meta.size.z : s->meta.size.x, turned ? s->meta.size.x : s->meta.size.z);
    });
    ctx.set_function("fits", [&tryPlace](const sol::table& a) -> std::tuple<bool, sol::optional<std::string>>
    {
        auto r = tryPlace(a, nullptr);
        if (auto* why = std::get_if<std::string>(&r)) return {false, *why};
        return {true, sol::nullopt};
    });
    ctx.set_function("place", [&](sol::this_state L, const sol::table& a) -> std::tuple<sol::object, sol::optional<std::string>>
    {
        Builder::Taken t{};
        auto r = tryPlace(a, &t);
        if (auto* why = std::get_if<std::string>(&r)) return {sol::make_object(L, sol::lua_nil), *why};
        PlacedStamp p = std::get<PlacedStamp>(r);
        p.key = (gen::mix64(keyBase + plan->parts.size() + 1) | (1ull << 63));
        plan->parts.push_back(p);
        b.taken.push_back(t);
        sol::state_view view(L);
        sol::table out = view.create_table();
        out["x1"] = p.minX;
        out["z1"] = p.minZ;
        out["x2"] = p.minX + p.sizeX - 1;
        out["z2"] = p.minZ + p.sizeZ - 1;
        out["w"] = p.sizeX;
        out["d"] = p.sizeZ;
        out["y"] = p.groundY;
        out["top"] = p.baseY() + p.stamp->meta.size.y; // one above its highest layer
        out["index"] = static_cast<int>(plan->parts.size());
        return {sol::make_object(L, out), sol::nullopt};
    });
    ctx.set_function("free", [&b](double x1, double z1, double x2, double z2)
    {
        Builder::Taken t{floorToI32(std::min(x1, x2)), floorToI32(std::min(z1, z2)), floorToI32(std::max(x1, x2)), floorToI32(std::max(z1, z2)), -100000, 100000, false, 0, false};
        return !b.overlaps(t, 0);
    });
    ctx.set_function("count", [&plan](const std::string& district)
    { return plan->count(district); });
    plan->spawnX = site.centerX;
    plan->spawnZ = site.centerZ;
    ctx.set_function("spawn_point", [&plan](double x, double z)
    {
        plan->spawnX = floorToI32(x);
        plan->spawnZ = floorToI32(z);
    });
    auto roadBlock = [this](const sol::table& a, const char* fallback) -> MaterialId
    {
        const std::string name = str(a, "block", fallback);
        auto id = m_towns.block(name);
        if (!id) throw sol::error("unknown block '" + name + "'");
        return *id;
    };
    ctx.set_function("road", [&, roadBlock](const sol::table& a)
    {
        TownRoad r;
        r.x1 = floorToI32(num(a, "x1", 0.0));
        r.z1 = floorToI32(num(a, "z1", 0.0));
        r.x2 = floorToI32(num(a, "x2", 0.0));
        r.z2 = floorToI32(num(a, "z2", 0.0));
        r.halfWidth = static_cast<float>(num(a, "width", 3.0)) * 0.5f;
        r.block = roadBlock(a, "gravel");
        auto clampTo = [](i32 v, i32 lo, i32 hi)
        { return std::clamp(v, lo, hi); };
        r.x1 = clampTo(r.x1, site.minX(), site.maxX());
        r.x2 = clampTo(r.x2, site.minX(), site.maxX());
        r.z1 = clampTo(r.z1, site.minZ(), site.maxZ());
        r.z2 = clampTo(r.z2, site.minZ(), site.maxZ());
        plan->roads.push_back(r);
        // A straight road along x or z keeps later parts off it (keep_clear = false: it doesn't).
        if ((r.x1 == r.x2 || r.z1 == r.z2) && flag(a, "keep_clear", true))
        {
            // The cells it covers beside its centre line; lengthwise it ends where it ends.
            const i32 w = static_cast<i32>(r.halfWidth);
            const i32 wx = r.z1 == r.z2 ? 0 : w, wz = r.z1 == r.z2 ? w : 0;
            Builder::Taken t{std::min(r.x1, r.x2) - wx, std::min(r.z1, r.z2) - wz, std::max(r.x1, r.x2) + wx, std::max(r.z1, r.z2) + wz, -100000, 100000, false, 0, false};
            t.road = true;
            b.taken.push_back(t);
        }
    });
    ctx.set_function("plaza", [&, roadBlock](const sol::table& a) -> std::tuple<bool, sol::optional<std::string>>
    {
        i32 x1 = floorToI32(num(a, "x1", 0.0)), z1 = floorToI32(num(a, "z1", 0.0));
        i32 x2 = floorToI32(num(a, "x2", 0.0)), z2 = floorToI32(num(a, "z2", 0.0));
        if (x2 < x1) std::swap(x1, x2);
        if (z2 < z1) std::swap(z1, z2);
        const i32 leveling = std::clamp(floorToI32(num(a, "leveling", 3.0)), 0, 16);
        if (x1 - leveling - 1 < site.minX() || z1 - leveling - 1 < site.minZ() || x2 + leveling + 1 > site.maxX() || z2 + leveling + 1 > site.maxZ())
            return {false, std::string("outside the town square")};
        if (flag(a, "level", true))
        {
            const GroundStats g = groundOver(m_shaper, x1, z1, x2 - x1 + 1, z2 - z1 + 1);
            PlacedStamp p;
            p.stamp = plazaStamp(x2 - x1 + 1, z2 - z1 + 1, leveling);
            p.regionX = site.regionX;
            p.regionZ = site.regionZ;
            p.minX = x1;
            p.minZ = z1;
            p.sizeX = x2 - x1 + 1;
            p.sizeZ = z2 - z1 + 1;
            const sol::optional<double> y = a.get<sol::optional<double>>("y");
            p.groundY = y ? floorToI32(*y) : floorToI32(static_cast<double>(g.avg) + 0.5);
            Builder::Taken t{x1, z1, x2, z2, p.groundY - 4, p.groundY + 8, true, p.groundY, false};
            if (b.overlaps(t, 0)) return {false, std::string("overlaps another part")};
            p.key = (gen::mix64(keyBase + plan->parts.size() + 1) | (1ull << 63));
            plan->parts.push_back(p);
            b.taken.push_back(t);
        }
        if (a.get<sol::optional<std::string>>("block"))
        {
            TownRoad r;
            r.rect = true;
            r.x1 = x1;
            r.z1 = z1;
            r.x2 = x2;
            r.z2 = z2;
            r.block = roadBlock(a, "gravel");
            plan->roads.push_back(r);
        }
        return {true, sol::nullopt};
    });
    ctx.set_function("mound", [&](const sol::table& a) -> std::tuple<bool, sol::optional<std::string>>
    {
        TownMound m;
        i32 x1 = floorToI32(num(a, "x1", 0.0)), z1 = floorToI32(num(a, "z1", 0.0));
        i32 x2 = floorToI32(num(a, "x2", 0.0)), z2 = floorToI32(num(a, "z2", 0.0));
        if (x2 < x1) std::swap(x1, x2);
        if (z2 < z1) std::swap(z1, z2);
        m.x1 = x1;
        m.z1 = z1;
        m.x2 = x2;
        m.z2 = z2;
        const sol::optional<double> top = a.get<sol::optional<double>>("top");
        if (!top) throw sol::error("mound: needs top (the ground height over the rectangle)");
        m.top = static_cast<float>(*top);
        m.slope = static_cast<float>(std::clamp(num(a, "slope", 0.8), 0.3, 3.0));
        const std::string open = str(a, "open", "");
        if (open == "N") m.open = 0;
        else if (open == "E") m.open = 1;
        else if (open == "S") m.open = 2;
        else if (open == "W") m.open = 3;
        else if (!open.empty()) throw sol::error("mound: open must be N, E, S or W");
        if (const sol::optional<double> fl = a.get<sol::optional<double>>("floor")) m.floor = static_cast<float>(*fl);
        m.seed = gen::mix64(keyBase ^ (0x4D0u + plan->mounds.size()));
        const i32 r = m.reach();
        if (x1 - r < site.minX() || z1 - r < site.minZ() || x2 + r > site.maxX() || z2 + r > site.maxZ())
            return {false, std::string("the hill's slopes would leave the town square")};
        plan->mounds.push_back(m);
        return {true, sol::nullopt};
    });
    // require("name") loads assets:/data/towns/lib/<name>.lua once per layout (cached by the prelude).
    lua.set_function("_town_lib", [this](sol::this_state L, const std::string& name) -> sol::object
    {
        const std::string* src = m_towns.library(name);
        if (!src) throw sol::error("require: no town library '" + name + "' (assets:/data/towns/lib/" + name + ".lua)");
        sol::state_view view(L);
        sol::load_result chunk = view.load(*src, "@assets:/data/towns/lib/" + name + ".lua", sol::load_mode::text);
        if (!chunk.valid())
        {
            sol::error e = chunk;
            throw e;
        }
        return chunk.get<sol::object>();
    });

    auto fail = [&](std::string msg)
    {
        plan->error = std::move(msg);
        plan->parts.clear();
        plan->roads.clear();
        plan->mounds.clear();
    };
    {
        sol::protected_function prelude = lua.load(kPrelude, "@town_prelude", sol::load_mode::text);
        auto pr = prelude(ctx);
        if (!pr.valid())
        {
            sol::error e = pr;
            fail(std::string("prelude: ") + e.what());
        }
    }
    if (plan->error.empty())
    {
        sol::load_result chunk = lua.load(def.source, "@" + def.scriptPath, sol::load_mode::text);
        if (!chunk.valid())
        {
            sol::error e = chunk;
            fail(e.what());
        }
        else
        {
            sol::protected_function fn = chunk;
            sol::protected_function_result r = fn();
            sol::protected_function layoutFn;
            if (!r.valid())
            {
                sol::error e = r;
                fail(e.what());
            }
            else
            {
                sol::object ret = r.get<sol::object>();
                if (ret.get_type() == sol::type::table) layoutFn = ret.as<sol::table>()["layout"];
                if (!layoutFn.valid()) layoutFn = lua["layout"];
                if (!layoutFn.valid()) fail(def.scriptPath + ": the script must return { layout = function(ctx) ... end }");
                else
                {
                    auto lr = layoutFn(ctx);
                    if (!lr.valid())
                    {
                        sol::error e = lr;
                        fail(e.what());
                    }
                }
            }
        }
    }
    plan->instructions = static_cast<u64>(kInstructionBudget - b.budgetLeft);
    if (plan->error.empty() && static_cast<i32>(plan->parts.size()) < def.minParts)
        fail("placed " + std::to_string(plan->parts.size()) + " parts, needs min_parts " + std::to_string(def.minParts));
    if (!plan->error.empty())
    {
        BQ_LOG_WARN("towns", "{} at {}, {}: {}", def.id, site.centerX, site.centerZ, plan->error);
        return plan;
    }

    // Bounds of everything the town touches (parts with their bands, roads).
    plan->minX = plan->minZ = std::numeric_limits<i32>::max();
    plan->maxX = plan->maxZ = std::numeric_limits<i32>::min();
    for (const auto& p : plan->parts)
    {
        const i32 r = p.levelingRadius() + 1;
        plan->minX = std::min(plan->minX, p.minX - r);
        plan->minZ = std::min(plan->minZ, p.minZ - r);
        plan->maxX = std::max(plan->maxX, p.minX + p.sizeX + r);
        plan->maxZ = std::max(plan->maxZ, p.minZ + p.sizeZ + r);
    }
    for (const auto& r : plan->roads)
    {
        const i32 w = static_cast<i32>(std::ceil(r.halfWidth + kStreetBand)) + 1; // with the grading band
        plan->minX = std::min(plan->minX, std::min(r.x1, r.x2) - w);
        plan->minZ = std::min(plan->minZ, std::min(r.z1, r.z2) - w);
        plan->maxX = std::max(plan->maxX, std::max(r.x1, r.x2) + w);
        plan->maxZ = std::max(plan->maxZ, std::max(r.z1, r.z2) + w);
    }
    for (const auto& m : plan->mounds)
    {
        const i32 r = m.reach();
        plan->minX = std::min(plan->minX, m.x1 - r);
        plan->minZ = std::min(plan->minZ, m.z1 - r);
        plan->maxX = std::max(plan->maxX, m.x2 + r);
        plan->maxZ = std::max(plan->maxZ, m.z2 + r);
    }
    profileStreets(*plan);
    return plan;
}

} // namespace bq
