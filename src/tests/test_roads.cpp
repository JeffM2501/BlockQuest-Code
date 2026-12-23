// Roads between towns and to POIs (docs/WORLDGEN.md#roads): the settings are checked, roads are the
// same however the world is asked for, they keep to their grade and off POIs, they are paved in
// generated chunks, and wide streams are bridged with a deck clear of the water.
#include <doctest.h>

#include "TestWorld.h"

#include "bq/game/GameContent.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/worldgen/RoadPlanner.h"
#include "bq/worldgen/TownPlanner.h"
#include "bq/worldgen/WorldGenerator.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

using namespace bq;

namespace
{

const GameContent& content()
{
    static std::optional<GameContent> c;
    static vfs::AssetSystem assets;
    if (!c)
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        c = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(c, err);
    }
    return *c;
}

constexpr u64 kSeed = 1337; // the dev world

Voxel voxelAt(const std::vector<Chunk>& col, i32 x, i32 y, i32 z)
{
    const i32 ry = y - kWorldMinY;
    return col[static_cast<size_t>(ry / kChunkSize)].get(x - floorDiv(x, kChunkSize) * kChunkSize, ry % kChunkSize, z - floorDiv(z, kChunkSize) * kChunkSize);
}

std::vector<Chunk> columnAt(const WorldGenerator& g, i32 x, i32 z) { return g.generateColumn({floorDiv(x, kChunkSize), floorDiv(z, kChunkSize)}); }

i32 topSolid(const WorldGenerator& g, const std::vector<Chunk>& col, i32 x, i32 z)
{
    for (i32 y = kWorldMaxY - 1; y > kWorldMinY; --y)
    {
        const Voxel v = voxelAt(col, x, y, z);
        if (!v.isEmpty() && g.blocks().solid(v.material())) return y;
    }
    return kWorldMinY;
}

} // namespace

TEST_CASE("roads: settings parse, and bad ones are rejected")
{
    auto p = parseGenParams(R"({"roads":{"half_width":2,"band":5,"max_grade":0.2,"town_links":3,"poi_types":["shrine"],"biome_blocks":{"desert":"sandstone"}}})");
    REQUIRE(p);
    CHECK(p->roads.halfWidth == 2.0f);
    CHECK(p->roads.townLinks == 3);
    REQUIRE(p->roads.poiTypes.size() == 1);
    REQUIRE(p->roads.biomeBlocks.size() == 1);
    CHECK(p->roads.biomeBlocks[0].first == "desert");
    for (const char* bad : {R"({"roads":{"half_width":0.2}})", R"({"roads":{"max_grade":2}})", R"({"roads":{"town_links":9}})",
             R"({"roads":{"max_bridge":2}})", R"({"roads":{"clearance":-1}})", R"({"roads":{"poi_reach":5000}})"})
        CHECK_FALSE(parseGenParams(bad));

    WorldGenData data = content().worldgen;
    data.params.roads.biomeBlocks = {{"nowhere", "gravel"}};
    std::string err;
    CHECK_FALSE(data.resolve(content().blockRegistry, &err));
    CHECK(err.find("nowhere") != std::string::npos);
    data.params.roads.biomeBlocks = {{"desert", "no_such_block"}};
    CHECK_FALSE(data.resolve(content().blockRegistry, &err));

    // The test world (no towns, no road blocks) has them off: its golden values stay put.
    test::TestWorld w;
    const WorldGenerator g(1, w.data, w.blocks, w.stamps);
    CHECK_FALSE(g.roads().enabled());
    CHECK(g.roads().roadsTouching(-4096, -4096, 4096, 4096).empty());
}

TEST_CASE("roads: towns are linked, and roads are the same whatever order the world is asked for")
{
    const auto& c = content();
    const WorldGenerator a(kSeed, c.worldgen, c.blockRegistry, c.stamps), b(kSeed, c.worldgen, c.blockRegistry, c.stamps);
    // b sees small corners first, far side first, then the whole square.
    for (i32 z = 1; z >= -2; --z)
        for (i32 x = 1; x >= -2; --x) (void)b.roads().roadsTouching(x * 1024 + 500, z * 1024 + 500, x * 1024 + 540, z * 1024 + 540);
    const auto ra = a.roads().roadsTouching(-2048, -2048, 2047, 2047), rb = b.roads().roadsTouching(-2048, -2048, 2047, 2047);
    REQUIRE(ra.size() == rb.size());
    // The town nearest spawn has a road to another town.
    std::string nearest;
    {
        const auto& towns = a.placer().towns();
        float best = 1e9f;
        for (i32 rz = -3; rz <= 2; ++rz)
            for (i32 rx = -3; rx <= 2; ++rx)
                if (const auto s = towns.siteInRegion(rx, rz))
                {
                    const float d = std::hypot(static_cast<float>(s->centerX), static_cast<float>(s->centerZ));
                    if (d < best && towns.planInRegion(rx, rz)->ok())
                    {
                        best = d;
                        nearest = s->name;
                    }
                }
    }
    REQUIRE_FALSE(nearest.empty());
    CAPTURE(nearest);
    size_t spurs = 0, bridges = 0;
    bool linked = false;
    for (size_t i = 0; i < ra.size(); ++i)
    {
        const Road& x = *ra[i];
        const Road& y = *rb[i];
        CHECK(x.from == y.from);
        CHECK(x.to == y.to);
        REQUIRE(x.points.size() == y.points.size());
        for (size_t k = 0; k < x.points.size(); ++k)
        {
            CHECK(x.points[k].x == y.points[k].x);
            CHECK(x.points[k].z == y.points[k].z);
            CHECK(x.points[k].y == y.points[k].y);
        }
        CHECK(x.bridges.size() == y.bridges.size());
        spurs += x.spur ? 1 : 0;
        bridges += x.bridges.size();
        linked = linked || (!x.spur && (x.from == nearest || x.to == nearest));
    }
    CHECK(ra.size() > 20);
    CHECK(spurs > 5);
    CHECK(bridges > 0);
    CHECK(linked);

    // Links go both ways and only between towns within reach.
    const auto& towns = a.placer().towns();
    for (i32 rz = -2; rz <= 1; ++rz)
        for (i32 rx = -2; rx <= 1; ++rx)
            for (const auto& [lx, lz] : a.roads().townLinks(rx, rz))
            {
                const auto s = towns.siteInRegion(rx, rz), t = towns.siteInRegion(lx, lz);
                REQUIRE(s);
                REQUIRE(t);
                const float d = std::hypot(static_cast<float>(s->centerX - t->centerX), static_cast<float>(s->centerZ - t->centerZ));
                CHECK(d <= c.worldgen.params.roads.townReach);
            }
}

TEST_CASE("roads: they keep to their grade and off POIs")
{
    const auto& c = content();
    const WorldGenerator g(kSeed, c.worldgen, c.blockRegistry, c.stamps);
    const float grade = c.worldgen.params.roads.maxGrade;
    size_t steps = 0, steep = 0, inside = 0, points = 0;
    for (const auto& r : g.roads().roadsTouching(-1536, -1536, 1535, 1535))
    {
        for (size_t k = 0; k + 1 < r->points.size(); ++k)
        {
            const auto& p = r->points[k];
            const auto& q = r->points[k + 1];
            const float ds = std::hypot(q.x - p.x, q.z - p.z);
            ++steps;
            if (std::abs(q.y - p.y) > grade * ds + 0.01f) ++steep;
        }
        for (const auto& p : r->points)
        {
            ++points;
            const i32 x = static_cast<i32>(std::floor(p.x)), z = static_cast<i32>(std::floor(p.z));
            for (const auto& s : g.placer().placementsTouching(x, z, x, z))
                if (s.level && x >= s.minX && x < s.minX + s.sizeX && z >= s.minZ && z < s.minZ + s.sizeZ)
                {
                    ++inside;
                    break;
                }
        }
    }
    REQUIRE(steps > 1000);
    INFO("steep steps " << steep << " of " << steps << ", points on a POI " << inside << " of " << points);
    CHECK(steep * 50 <= steps);  // pinned ends (a gate, a deck, a junction) may force a few
    CHECK(inside * 200 <= points); // smoothing may clip a corner, never run through a building
}

TEST_CASE("roads: they are paved in generated chunks, and wide streams are bridged clear of the water")
{
    const auto& c = content();
    const WorldGenerator g(kSeed, c.worldgen, c.blockRegistry, c.stamps);
    const auto& rp = c.worldgen.params.roads;

    // Paving: points along the roads, away from water, bridges and POIs, are mostly the road's block.
    size_t tried = 0, paved = 0;
    for (const auto& r : g.roads().roadsTouching(-1024, -1024, 1023, 1023))
        for (size_t k = 5; k + 5 < r->points.size() && tried < 60; k += 37)
        {
            const i32 x = static_cast<i32>(std::floor(r->points[k].x)), z = static_cast<i32>(std::floor(r->points[k].z));
            if (g.wetAt(x, z) || !g.placer().placementsTouching(x - 6, z - 6, x + 6, z + 6).empty()) continue;
            const auto area = g.roads().gather(x, z, x, z);
            if (RoadPlanner::bridgeAt(area, x, z)) continue;
            const auto col = columnAt(g, x, z);
            const Voxel top = voxelAt(col, x, topSolid(g, col, x, z), z);
            ++tried;
            if (top.material() == g.roads().blockFor(g.biomeAt(x, z))) ++paved;
        }
    REQUIRE(tried > 20);
    INFO(paved << " of " << tried << " paved");
    CHECK(paved * 10 >= tried * 7);

    // A bridge: deck over its middle, rails either side, air under the deck and water under that.
    const Bridge* found = nullptr;
    std::shared_ptr<const Road> keep;
    for (const auto& r : g.roads().roadsTouching(-2048, -2048, 2047, 2047))
        if (!r->bridges.empty())
        {
            keep = r;
            found = &r->bridges.front();
            break;
        }
    REQUIRE(found);
    const Bridge& b = *found;
    const Bridge::Cells cells = b.cells();
    const i32 mid = (cells.along0 + cells.along1) / 2, across = (cells.across0 + cells.across1) / 2;
    const i32 x = b.alongX() ? mid : across, z = b.alongX() ? across : mid;
    const auto col = columnAt(g, x, z);
    CHECK(voxelAt(col, x, b.deckY, z).material() == rp.deckId);
    CHECK(voxelAt(col, x, b.deckY + 1, z).isEmpty());
    const i32 level = g.waterLevelAt(x, z);
    REQUIRE(level != kNoWater);
    CHECK(level <= b.waterLevel);
    for (i32 y = level + 1; y < b.deckY; ++y) CHECK(voxelAt(col, x, y, z).isEmpty());
    const i32 rx = b.alongX() ? mid : cells.across0 - 1, rz = b.alongX() ? cells.across0 - 1 : mid;
    const auto railCol = columnAt(g, rx, rz);
    CHECK(voxelAt(railCol, rx, b.deckY, rz).material() == rp.railId);
    CHECK(voxelAt(railCol, rx, b.deckY + 1, rz).material() == rp.railId);
    // The road meets the deck: its surface at the bridge ends is the deck's top.
    CHECK(std::abs(g.landHeight(static_cast<i32>(std::floor(b.ax)), static_cast<i32>(std::floor(b.az))) - static_cast<float>(b.deckY + 1)) < 0.75f);
}

TEST_CASE("roads: parallel roads near each other are combined")
{
    const auto& c = content();
    const WorldGenerator g(kSeed, c.worldgen, c.blockRegistry, c.stamps);
    const auto roads = g.roads().roadsTouching(-2048, -2048, 2047, 2047);
    REQUIRE(roads.size() > 20);

    size_t combinedPoints = 0;
    float maxParallelRun = 0.0f;
    // Two roads on a slope, one well above the other, can't be one road: only a stretch where a
    // road within the grade limit could cross from one to the other counts as side by side.
    const float maxGrade = c.worldgen.params.roads.maxGrade;
    std::string worstPair;

    for (size_t i = 0; i < roads.size(); ++i)
    {
        const Road& ra = *roads[i];
        if (ra.points.size() < 4) continue;
        const auto& sa = ra.points.front();
        const auto& ea = ra.points.back();
        for (size_t j = i + 1; j < roads.size(); ++j)
        {
            const Road& rb = *roads[j];
            if (rb.points.size() < 4) continue;
            float runLen = 0.0f;
            for (size_t k = 0; k < ra.points.size(); ++k)
            {
                const auto& p = ra.points[k];
                // Ignore the immediate town gate / junction approach where roads naturally fan out.
                if (std::hypot(p.x - sa.x, p.z - sa.z) < 24.0f || std::hypot(p.x - ea.x, p.z - ea.z) < 24.0f)
                {
                    runLen = 0.0f;
                    continue;
                }
                float bestD2 = 1e9f, bestY = p.y;
                for (const auto& sp : rb.spans)
                {
                    if (p.x < sp.minX - 34.0f || p.x > sp.maxX + 34.0f || p.z < sp.minZ - 34.0f || p.z > sp.maxZ + 34.0f) continue;
                    for (u32 q = sp.first; q <= sp.last; ++q)
                    {
                        const float dx = rb.points[q].x - p.x, dz = rb.points[q].z - p.z;
                        const float d2 = dx * dx + dz * dz;
                        if (d2 >= bestD2) continue;
                        bestD2 = d2;
                        bestY = rb.points[q].y;
                    }
                }
                const float d = std::sqrt(bestD2);
                if (d < 1.0f)
                {
                    ++combinedPoints;
                    runLen = 0.0f;
                }
                else if (d >= 8.0f && d <= 32.0f && std::abs(p.y - bestY) <= maxGrade * d)
                {
                    if (k > 0) runLen += std::hypot(p.x - ra.points[k - 1].x, p.z - ra.points[k - 1].z);
                    if (runLen > maxParallelRun)
                    {
                        maxParallelRun = runLen;
                        worstPair = ra.from + "->" + ra.to + " vs " + rb.from + "->" + rb.to;
                    }
                }
                else
                {
                    runLen = 0.0f;
                }
            }
        }
    }
    INFO("combinedPoints=" << combinedPoints << ", maxParallelRun=" << maxParallelRun << " (" << worstPair << ")");
    CHECK(combinedPoints > 10);
    CHECK(maxParallelRun < 60.0f);
}
