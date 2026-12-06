// Configurable per-biome world generation rules (docs/WORLDGEN.md "Biome rules"): neighbour rules
// with buffer biomes, foliage / resource / per-feature density, stream size and stamp density.
#include <doctest.h>

#include "TestWorld.h"

#include "bq/worldgen/StampPlacer.h"
#include "bq/worldgen/TerrainShaper.h"
#include "bq/worldgen/WorldGenerator.h"

#include <algorithm>
#include <string>

using namespace bq;

namespace
{

// Four biomes around the climate centre: warm, cold, wet and dry. Warm and cold meet along t = 0;
// wet (nearest their midpoint) is the buffer between them; dry is a third biome the buffer must not
// take ground from (except a little where all three meet, so the strip can end).
void fourBiomes(test::TestWorld& w, bool warmColdMayTouch)
{
    auto make = [&](const char* name, float t, float m)
    {
        BiomeDef b = w.data.biomes[0];
        b.name = name;
        b.temperature = t;
        b.moisture = m;
        return b;
    };
    w.data.biomes = {make("warm", 0.6f, 0.0f), make("cold", -0.6f, 0.0f), make("wet", 0.0f, 0.7f), make("dry", 0.1f, -0.8f)};
    if (!warmColdMayTouch) w.data.biomes[0].neighbors = {"wet", "dry"};
    w.data.params.climateScale = 150.0f; // many borders in a small area
    std::string err;
    REQUIRE_MESSAGE(w.data.resolve(w.blocks, &err), err);
}

// Counts cells of `id` in the columns of a square of chunks.
size_t countBlock(const WorldGenerator& g, MaterialId id, i32 n)
{
    size_t count = 0;
    for (i32 cz = 0; cz < n; ++cz)
        for (i32 cx = 0; cx < n; ++cx)
            for (const auto& c : g.generateColumn({cx, cz}))
                for (const Voxel v : c.toVector())
                    if (!v.isEmpty() && v.material() == id) ++count;
    return count;
}

} // namespace

TEST_CASE("Biome rules parse, and bad values are refused")
{
    const char* json = R"({"biomes":[
      {"name":"a","climate":[0,0],"neighbors":["b"],"stream_width":2,"stream_depth":3,"stream_max_length":100,
       "foliage_density":0.5,"resource_density":2,"stamp_density":0,
       "feature_density":{"flower":3},"stamp_weights":{"camp":0.5}},
      {"name":"b","climate":[1,1]}]})";
    std::string err;
    auto biomes = parseBiomes(json, &err);
    REQUIRE_MESSAGE(biomes, err);
    const BiomeDef& a = (*biomes)[0];
    CHECK(a.neighbors == std::vector<std::string>{"b"});
    CHECK(a.streamWidth == 2.0f);
    CHECK(a.streamDepth == 3);
    CHECK(a.streamMaxLength == 100);
    CHECK(a.foliageDensity == 0.5f);
    CHECK(a.resourceDensity == 2.0f);
    CHECK(a.stampDensity == 0.0f);
    REQUIRE(a.featureDensity.size() == 1);
    CHECK(a.featureDensity[0].first == "flower");
    CHECK(a.featureDensity[0].second == 3.0f);
    REQUIRE(a.stampWeights.size() == 1);
    CHECK(a.stampWeights[0].second == 0.5f);
    // Defaults leave generation as it was.
    const BiomeDef& b = (*biomes)[1];
    CHECK(b.neighbors.empty());
    CHECK(b.streamDepth == 1);
    CHECK(b.foliageDensity == 1.0f);

    for (const char* bad : {R"({"biomes":[{"name":"a","climate":[0,0],"stream_depth":5}]})",
             R"({"biomes":[{"name":"a","climate":[0,0],"stream_width":0.2}]})",
             R"({"biomes":[{"name":"a","climate":[0,0],"stream_max_length":4}]})",
             R"({"biomes":[{"name":"a","climate":[0,0],"foliage_density":-1}]})",
             R"({"biomes":[{"name":"a","climate":[0,0],"feature_density":{"x":-2}}]})",
             R"({"biomes":[{"name":"a","climate":[0,0],"stamp_weights":[1]}]})"})
        CHECK_FALSE(parseBiomes(bad));
}

TEST_CASE("Neighbour rules: unknown names and impossible buffers are refused")
{
    test::TestWorld w(false);
    std::string err;
    w.data.biomes[0].neighbors = {"nowhere"};
    CHECK_FALSE(w.data.resolve(w.blocks, &err));
    CHECK(err.find("nowhere") != std::string::npos);

    // Two biomes that may not touch, and nothing to put between them.
    w.data.biomes[0].neighbors = {};
    w.data.biomes[1].neighbors = {"desert"};
    w.data.biomes.push_back(w.data.biomes[0]);
    w.data.biomes[2].name = "desert";
    w.data.biomes[2].neighbors = {"hills"};
    CHECK_FALSE(w.data.resolve(w.blocks, &err)); // plains and hills: desert may not touch plains
    CHECK(err.find("may not touch") != std::string::npos);

    w.data.biomes[2].neighbors = {};
    REQUIRE(w.data.resolve(w.blocks, &err));
    REQUIRE(w.data.biomeBuffers.size() == 1); // plains - hills, buffered by desert
    CHECK(w.data.biomes[w.data.biomeBuffers[0].buffer].name == "desert");
    CHECK_FALSE(w.data.biomesMayTouch(0, 1));
    CHECK(w.data.biomesMayTouch(1, 2));
}

TEST_CASE("Biomes that may not touch never do; a buffer biome sits between them")
{
    constexpr i32 kN = 768 / 2;
    auto touching = [](const test::TestWorld& w, size_t& bufferCells, std::vector<int>& grid)
    {
        const TerrainShaper shaper(1337, w.data);
        constexpr i32 kSize = 768, kStep = 2;
        grid.assign(static_cast<size_t>(kSize / kStep) * (kSize / kStep), 0);
        const i32 n = kSize / kStep;
        for (i32 z = 0; z < n; ++z)
            for (i32 x = 0; x < n; ++x)
            {
                const float wx = static_cast<float>(x * kStep - kSize / 2), wz = static_cast<float>(z * kStep - kSize / 2);
                const int b = shaper.biomeAt(wx, wz);
                REQUIRE(shaper.sample(wx, wz).biome == b);
                grid[static_cast<size_t>(z * n + x)] = b;
            }
        size_t pairs = 0;
        bufferCells = 0;
        for (i32 z = 0; z + 1 < n; ++z)
            for (i32 x = 0; x + 1 < n; ++x)
            {
                const int b = grid[static_cast<size_t>(z * n + x)];
                if (b == 2) ++bufferCells;
                for (const int o : {grid[static_cast<size_t>(z * n + x + 1)], grid[static_cast<size_t>((z + 1) * n + x)]})
                    if ((b == 0 && o == 1) || (b == 1 && o == 0)) ++pairs;
            }
        return pairs;
    };

    test::TestWorld free(false);
    fourBiomes(free, true);
    size_t wetFree = 0;
    std::vector<int> freeGrid, ruledGrid;
    REQUIRE(touching(free, wetFree, freeGrid) > 0); // the test area does have warm/cold borders

    test::TestWorld ruled(false);
    fourBiomes(ruled, false);
    REQUIRE(ruled.data.biomeBuffers.size() == 1);
    CHECK(ruled.data.biomeBuffers[0].buffer == 2);
    size_t wetRuled = 0;
    CHECK(touching(ruled, wetRuled, ruledGrid) == 0);
    CHECK(wetRuled > wetFree); // the borders became wet buffer strips
    // The buffer takes ground from the pair that may not touch; from a third biome only a little,
    // where the strip ends against it.
    size_t stolen = 0, fromOther = 0;
    for (size_t i = 0; i < static_cast<size_t>(kN * kN); ++i)
        if (ruledGrid[i] != freeGrid[i])
        {
            ++stolen;
            CHECK(ruledGrid[i] == 2);
            if (freeGrid[i] != 0 && freeGrid[i] != 1) ++fromOther;
        }
    CHECK(stolen > 0);
    MESSAGE(stolen, " cells became buffer, ", fromOther, " of them from a third biome");
    CHECK(fromOther * 10 < stolen);

    // Terrain stays continuous across the buffers: no height jump between neighbouring metres.
    const TerrainShaper shaper(1337, ruled.data);
    float worst = 0.0f;
    for (i32 z = -256; z < 256; z += 3)
        for (i32 x = -256; x < 256; ++x)
            worst = std::max(worst, std::abs(shaper.naturalHeight(static_cast<float>(x + 1), static_cast<float>(z)) - shaper.naturalHeight(static_cast<float>(x), static_cast<float>(z))));
    CHECK(worst < 3.0f);
}

TEST_CASE("Foliage, resource and per-feature density scale features per biome")
{
    auto build = [](float foliage, float resource, float flowerOverride)
    {
        auto w = std::make_unique<test::TestWorld>(false);
        FeatureDef flower;
        flower.name = "flower";
        flower.block = "planks";
        flower.placement = FeaturePlacement::Ground;
        flower.on = {"grass"};
        flower.density = 0.2f;
        flower.salt = 11;
        FeatureDef ore;
        ore.name = "ore";
        ore.block = "cobblestone";
        ore.placement = FeaturePlacement::Embedded;
        ore.on = {"stone"};
        ore.density = 0.5f;
        ore.depth = 64;
        ore.salt = 12;
        w->data.features = {flower, ore};
        for (auto& b : w->data.biomes)
        {
            b.foliageDensity = foliage;
            b.resourceDensity = resource;
            if (flowerOverride >= 0.0f) b.featureDensity = {{"flower", flowerOverride}};
        }
        std::string err;
        REQUIRE_MESSAGE(w->data.resolve(w->blocks, &err), err);
        return w;
    };
    auto counts = [](const test::TestWorld& w)
    {
        const WorldGenerator g(1337, w.data, w.blocks, w.stamps);
        return std::pair{countBlock(g, *w.blocks.find("planks"), 4), countBlock(g, *w.blocks.find("cobblestone"), 4)};
    };

    const auto base = counts(*build(1.0f, 1.0f, -1.0f));
    REQUIRE(base.first > 100);
    REQUIRE(base.second > 0);
    const auto none = counts(*build(0.0f, 0.0f, -1.0f));
    CHECK(none.first == 0);
    CHECK(none.second == 0);
    const auto doubled = counts(*build(2.0f, 1.0f, -1.0f));
    CHECK(doubled.first > base.first * 3 / 2);
    CHECK(doubled.second == base.second); // resources unaffected by foliage_density
    const auto overridden = counts(*build(0.0f, 1.0f, 1.0f)); // feature_density wins over foliage_density
    CHECK(overridden.first == base.first);

    test::TestWorld w(false);
    w.data.biomes[0].featureDensity = {{"nothing", 1.0f}};
    std::string err;
    CHECK_FALSE(w.data.resolve(w.blocks, &err));
}

TEST_CASE("Streams take their width, depth and length from the spring's biome")
{
    auto build = [](i32 depth, float width, i32 length)
    {
        auto w = std::make_unique<test::TestWorld>(true, true);
        auto& p = w->data.params.water;
        p.lakeChance = 0.0f; // streams only
        p.streamChance = 1.0f;
        p.springMinHeight = 2.0f;
        for (auto& b : w->data.biomes)
        {
            b.streamDepth = depth;
            b.streamWidth = width;
            b.streamMaxLength = length;
        }
        std::string err;
        REQUIRE_MESSAGE(w->data.resolve(w->blocks, &err), err);
        return w;
    };
    // The deepest water column over a 256 m square, and the streams found there.
    auto survey = [](const test::TestWorld& w, size_t& maxSegments, float& width)
    {
        const WorldGenerator g(1337, w.data, w.blocks, w.stamps);
        const MaterialId waterId = *w.blocks.find("water");
        const auto area = g.water().gather(-128, -128, 127, 127);
        REQUIRE(!area.streams.empty());
        maxSegments = 0;
        for (const Stream* s : area.streams)
        {
            maxSegments = std::max(maxSegments, s->segments.size());
            width = s->width;
        }
        i32 deepest = 0;
        for (i32 cz = -4; cz < 4; ++cz)
            for (i32 cx = -4; cx < 4; ++cx)
            {
                const auto col = g.generateColumn({cx, cz});
                for (i32 lz = 0; lz < kChunkSize; ++lz)
                    for (i32 lx = 0; lx < kChunkSize; ++lx)
                    {
                        i32 run = 0;
                        for (const auto& c : col)
                            for (i32 y = 0; y < kChunkSize; ++y)
                            {
                                const Voxel v = c.get(lx, y, lz);
                                run = (!v.isEmpty() && v.material() == waterId) ? run + 1 : 0;
                                deepest = std::max(deepest, run);
                            }
                    }
            }
        return deepest;
    };

    size_t segs = 0;
    float width = 0.0f;
    const i32 shallow = survey(*build(1, 0.0f, 0), segs, width);
    CHECK(width == doctest::Approx(1.2f)); // 0 = the world.json stream_width
    CHECK(shallow <= 3);                    // a block deep, two at a pond's middle (plus a fall)
    const i32 deep = survey(*build(4, 2.5f, 0), segs, width);
    CHECK(width == doctest::Approx(2.5f));
    CHECK(deep >= 4);
    CHECK(deep > shallow);
    survey(*build(1, 0.0f, 16), segs, width);
    CHECK(segs <= 8); // 16 m = four 4 m steps, two segments each
}

TEST_CASE("Stamp density and stamp weights per biome")
{
    auto placements = [](float density, std::vector<std::pair<std::string, float>> weights)
    {
        test::TestWorld w;
        for (auto& b : w.data.biomes)
        {
            b.stampDensity = density;
            b.stampWeights = weights;
        }
        const TerrainShaper shaper(1337, w.data);
        const StampPlacer placer(1337, shaper, w.stamps);
        int count = 0;
        for (i32 rz = -8; rz < 8; ++rz)
            for (i32 rx = -8; rx < 8; ++rx)
                if (placer.placementInRegion(rx, rz)) ++count;
        return count;
    };
    const int base = placements(1.0f, {});
    REQUIRE(base > 10);
    CHECK(placements(0.0f, {}) == 0);
    CHECK(placements(1.0f, {{"camp", 0.0f}}) == 0);     // by stamp type
    CHECK(placements(1.0f, {{"test_hut", 0.0f}}) == 0); // by stamp id
    CHECK(placements(1.0f, {{"test_hut", 3.0f}}) == base); // the only stamp: weight alone changes nothing
    CHECK(placements(0.5f, {}) < base);
}
