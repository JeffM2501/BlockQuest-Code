#pragma once
// Towns and cities (docs/TOWNS.md). The world is split into town regions; each holds at most one
// town. Where it goes and which type it is come from hash(seed, region) and the natural terrain
// (cheap, C++). Its layout comes from the type's Lua script, run in a fresh sandboxed Lua state with
// a seeded RNG, on the client and the server alike: the script places town-part stamps (overlaps
// are refused), paints roads and levels plazas. The result is cached per region, and its parts are
// handed out by StampPlacer::placementsTouching like any POI, so leveling, foundations, markers,
// cave and tree clearance all work unchanged.
#include "bq/worldgen/StampPlacer.h"
#include "bq/worldgen/TownData.h"

#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace bq
{

class TerrainShaper;

// Compile a town script or library without running it. nullopt = fine, else the error.
std::optional<std::string> compileTownScript(std::string_view source, std::string_view chunkName);

struct TownSite
{
    const TownDef* def = nullptr;
    const TownTheme* theme = nullptr;
    i32 regionX = 0, regionZ = 0; // town region
    i32 centerX = 0, centerZ = 0;
    i32 radius = 0;
    int biome = 0;                // at the centre
    u64 seed = 0;
    std::string name;             // its own name, from the type's name style (names.json)
    // The square the layout must stay inside (inclusive): centre +- radius.
    i32 minX() const { return centerX - radius; }
    i32 minZ() const { return centerZ - radius; }
    i32 maxX() const { return centerX + radius; }
    i32 maxZ() const { return centerZ + radius; }
};

// A painted path or paved square. Segments are capsules of `halfWidth`; rectangles are inclusive.
// A segment (a street) also has a height profile, set when the town is laid out: the ground is
// graded to it so streets run smooth and gently sloped (gradeTownRoads).
struct TownRoad
{
    i32 x1 = 0, z1 = 0, x2 = 0, z2 = 0;
    float halfWidth = 1.0f;
    bool rect = false;
    MaterialId block = 0;
    // The street's surface height at even steps from (x1, z1) to (x2, z2), both ends included.
    std::shared_ptr<const std::vector<float>> profile;
    bool covers(i32 x, i32 z) const;
    // The profile at t (0..1 along the segment); needs a profile.
    float heightAt(float t) const;
};

// Grade a column to the town streets: on a street the ground takes its profile, blending back to
// `h` across 2.5 m beside it. Columns inside a levelled part's footprint keep `h` (their level).
// *weight (optional) gets how much a street decided the height (0..1; overworld roads keep off it).
float gradeTownRoads(float h, const std::vector<TownRoad>& roads, const std::vector<PlacedStamp>& placements, i32 x, i32 z,
    float* weight = nullptr);

struct TownPlan
{
    TownSite site;
    std::vector<PlacedStamp> parts; // in placement order
    std::vector<TownRoad> roads;
    std::vector<TownMound> mounds;  // hills raised over parts (ctx.mound)
    std::string error;              // the script failed or placed too few parts: the town is empty
    std::vector<std::string> log;   // ctx.log lines (Editor)
    i32 minX = 0, minZ = 0, maxX = -1, maxZ = -1; // bounds of every part (with its band) and road
    u64 instructions = 0;           // Lua instructions the layout used (about; Editor, tests)
    i32 spawnX = 0, spawnZ = 0;     // where a visitor arrives (ctx.spawn_point; default: the centre)
    bool ok() const { return error.empty() && !parts.empty(); }
    int count(std::string_view district) const;
};

class TownPlanner
{
public:
    // `poiRegion` is the placer's region size: town squares never share one with an ordinary POI.
    TownPlanner(u64 seed, const TerrainShaper& shaper, const StampLibrary& library, const TownDatabase& towns, const TownParams& params,
        i32 poiRegion);
    ~TownPlanner();

    bool enabled() const { return m_enabled; }
    i32 regionSize() const { return m_params.region; }
    i32 regionOf(i32 w) const { return floorDiv(w, m_params.region); }

    // The town site in a town region, if any (no Lua). Cached and thread-safe.
    std::optional<TownSite> siteInRegion(i32 trx, i32 trz) const;
    // The laid-out town in a town region (nullptr: no town there). Computed once, thread-safe.
    std::shared_ptr<const TownPlan> planInRegion(i32 trx, i32 trz) const;
    // Does a town's square cover any of this ordinary POI region? (Then the region holds no POI.)
    bool coversPoiRegion(i32 rx, i32 rz) const;
    // Every town plan whose bounds touch the world rectangle (inclusive), by region (z, then x).
    std::vector<std::shared_ptr<const TownPlan>> plansTouching(i32 minX, i32 minZ, i32 maxX, i32 maxZ) const;

    // Lay out a town of `def` at a chosen centre (the Editor's Town tab, tests): no hash, no cache.
    std::shared_ptr<const TownPlan> planAt(const TownDef& def, i32 centerX, i32 centerZ, u64 seed) const;

    // A themed copy of a part (cached for the planner's lifetime; the pointer stays valid).
    const CookedStamp* themed(const CookedStamp& part, const TownTheme* theme) const;
    // An all-"keep" stamp that only levels the ground (plazas).
    const CookedStamp* plazaStamp(i32 sizeX, i32 sizeZ, i32 leveling) const;

    const TownDatabase& towns() const { return m_towns; }
    const StampLibrary& library() const { return m_library; }
    const TerrainShaper& shaper() const { return m_shaper; }

private:
    std::optional<TownSite> computeSite(i32 trx, i32 trz) const;
    std::shared_ptr<const TownPlan> layout(const TownSite& site) const;
    // Give every street of a laid-out plan its height profile (TownRoad::profile).
    void profileStreets(TownPlan& plan) const;

    u64 m_seed;
    const TerrainShaper& m_shaper;
    const StampLibrary& m_library;
    const TownDatabase& m_towns;
    TownParams m_params;
    i32 m_poiRegion;
    bool m_enabled;

    mutable std::mutex m_mutex;
    mutable std::unordered_map<u64, std::optional<TownSite>> m_sites;
    mutable std::unordered_map<u64, std::shared_future<std::shared_ptr<const TownPlan>>> m_plans;
    mutable std::mutex m_stampMutex;
    mutable std::map<std::pair<const CookedStamp*, const TownTheme*>, std::unique_ptr<CookedStamp>> m_themed;
    mutable std::map<std::tuple<i32, i32, i32>, std::unique_ptr<CookedStamp>> m_plazas;
};

} // namespace bq
