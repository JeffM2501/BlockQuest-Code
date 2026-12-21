#include <doctest.h>

#include "TestWorld.h"

#include "bq/game/GameContent.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/world/VoxelShapes.h"
#include "bq/worldgen/WorldGenerator.h"
#include "bq/worldgen/WorldPreview.h"

#include <algorithm>
#include <cmath>
#include <set>

using namespace bq;

TEST_CASE("Stamp layers cook into a body with palette shapes and keep cells")
{
    test::TestWorld w(false);
    auto res = loadStamp(test::kTestStampJson, w.blocks);
    REQUIRE_MESSAGE(res.stamp, res.error);
    const auto& s = *res.stamp;
    CHECK(s.body.size == glm::ivec3(7, 4, 5));
    CHECK(s.at(0, 0, 0) == Voxel::make(*w.blocks.find("cobblestone")));
    CHECK(s.at(1, 1, 1) == Voxel::air());
    CHECK(s.at(2, 1, 1).material() == *w.blocks.find("torch"));
    const Voxel roof = s.at(0, 3, 0);
    CHECK(roof.shape() == VoxelShape::Ramp);
    CHECK(roof.orientation() == Orientation::South);
    CHECK(s.at(3, 3, 2).shape() == VoxelShape::Partial);
    CHECK(s.at(3, 3, 2).height() == HeightLevel::Half);
}

TEST_CASE("Stamp cooking reports authoring mistakes clearly")
{
    test::TestWorld w(false);
    auto cook = [&](const char* json)
    { return loadStamp(json, w.blocks); };
    // Wrong number of layers.
    auto a = cook(R"({"id":"x","size":[2,2,1],"anchor":[0,0,0],"palette":{"#":"stone"},"layers":[["##"]]})");
    CHECK_FALSE(a.stamp);
    CHECK(a.error.find("layers") != std::string::npos);
    // Row too short.
    auto b = cook(R"({"id":"x","size":[3,1,1],"anchor":[0,0,0],"palette":{"#":"stone"},"layers":[["##"]]})");
    CHECK_FALSE(b.stamp);
    CHECK(b.error.find("chars") != std::string::npos);
    // Character not in palette.
    auto c = cook(R"({"id":"x","size":[2,1,1],"anchor":[0,0,0],"palette":{"#":"stone"},"layers":[["#?"]]})");
    CHECK_FALSE(c.stamp);
    CHECK(c.error.find("'?'") != std::string::npos);
    // Unknown block, bad shape, ramp on a block that forbids it.
    CHECK_FALSE(cook(R"({"id":"x","size":[1,1,1],"anchor":[0,0,0],"palette":{"#":"unobtainium"},"layers":[["#"]]})").stamp);
    CHECK_FALSE(cook(R"({"id":"x","size":[1,1,1],"anchor":[0,0,0],"palette":{"#":{"block":"stone","shape":"blob"}},"layers":[["#"]]})").stamp);
    CHECK_FALSE(cook(R"({"id":"x","size":[1,1,1],"anchor":[0,0,0],"palette":{"#":{"block":"log","shape":"ramp"}},"layers":[["#"]]})").stamp);
    // Marker outside the stamp.
    CHECK_FALSE(cook(R"({"id":"x","size":[1,1,1],"anchor":[0,0,0],"markers":[{"type":"mob_spawn","pos":[3,0,0]}],
                        "palette":{"#":"stone"},"layers":[["#"]]})")
            .stamp);
    // Spaces are always "keep".
    auto k = cook(R"({"id":"x","size":[2,1,1],"anchor":[0,0,0],"palette":{"#":"stone"},"layers":[["# "]]})");
    REQUIRE(k.stamp);
    CHECK(k.stamp->at(1, 0, 0) == kStampKeepVoxel);
}

TEST_CASE("Stamp placement is deterministic and independent of query order")
{
    test::TestWorld w;
    const WorldGenerator a(4242, w.data, w.blocks, w.stamps);
    const WorldGenerator b(4242, w.data, w.blocks, w.stamps);
    // a: forward scan; b: queried in reverse order after generating some chunks first.
    for (i32 i = 3; i >= -3; --i) (void)b.generateChunk({i, 1, -i});
    std::vector<std::string> fa, fb;
    for (i32 rz = -6; rz <= 6; ++rz)
        for (i32 rx = -6; rx <= 6; ++rx)
            if (auto p = a.placer().placementInRegion(rx, rz)) fa.push_back(describePlacement(*p));
    for (i32 rz = 6; rz >= -6; --rz)
        for (i32 rx = 6; rx >= -6; --rx)
            if (auto p = b.placer().placementInRegion(rx, rz)) fb.push_back(describePlacement(*p));
    std::reverse(fb.begin(), fb.end());
    CHECK(fa.size() > 50);
    CHECK(fa == fb);
    CHECK(placementDigest(placementsAround(a, 0, 0, 800)) == placementDigest(placementsAround(b, 0, 0, 800)));

    const WorldGenerator other(4243, w.data, w.blocks, w.stamps);
    CHECK(placementDigest(placementsAround(a, 0, 0, 800)) != placementDigest(placementsAround(other, 0, 0, 800)));
}

TEST_CASE("POIs never overlap and respect their slope limit over a 4 x 4 km area")
{
    test::TestWorld w;
    const WorldGenerator g(9001, w.data, w.blocks, w.stamps);
    const auto pois = placementsAround(g, 0, 0, 2048);
    REQUIRE(pois.size() > 300);
    for (size_t i = 0; i < pois.size(); ++i)
    {
        const auto& p = pois[i];
        // Footprint + leveling band stays inside the POI's own region.
        const i32 rs = g.placer().regionSize();
        const i32 r = p.levelingRadius();
        CHECK(p.minX - r >= p.regionX * rs);
        CHECK(p.minZ - r >= p.regionZ * rs);
        CHECK(p.minX + p.sizeX + r <= (p.regionX + 1) * rs);
        CHECK(p.minZ + p.sizeZ + r <= (p.regionZ + 1) * rs);
        // Natural slope across the footprint is within the stamp's limit.
        float lo = 1e9f, hi = -1e9f;
        for (i32 z = 0; z < p.sizeZ; z += 2)
            for (i32 x = 0; x < p.sizeX; x += 2)
            {
                const float h = g.shaper().naturalHeight(static_cast<float>(p.minX + x), static_cast<float>(p.minZ + z));
                lo = std::min(lo, h);
                hi = std::max(hi, h);
            }
        CHECK(hi - lo <= static_cast<float>(p.stamp->meta.placement.maxSlope) + 1e-3f);
        // Pairwise: expanded footprints are disjoint (cheap check against the next few in scan order).
        for (size_t j = i + 1; j < std::min(pois.size(), i + 40); ++j)
        {
            const auto& q = pois[j];
            const bool apart = p.minX + p.sizeX + r <= q.minX - q.levelingRadius() ||
                q.minX + q.sizeX + q.levelingRadius() <= p.minX - r ||
                p.minZ + p.sizeZ + r <= q.minZ - q.levelingRadius() ||
                q.minZ + q.sizeZ + q.levelingRadius() <= p.minZ - r;
            CHECK(apart);
        }
    }
}

TEST_CASE("Terrain is levelled under a POI and blends smoothly at its edge")
{
    test::TestWorld w;
    const WorldGenerator g(31337, w.data, w.blocks, w.stamps);
    const auto pois = placementsAround(g, 0, 0, 512);
    REQUIRE_FALSE(pois.empty());
    for (const auto& p : pois)
    {
        // Inside the footprint the surface is exactly the ground height.
        for (i32 z = p.minZ; z < p.minZ + p.sizeZ; ++z)
            for (i32 x = p.minX; x < p.minX + p.sizeX; ++x)
                CHECK(g.surfaceHeight(x, z) == doctest::Approx(static_cast<float>(p.groundY)));
        // Walking outward across the band, neighbouring columns never jump more than the natural
        // terrain does plus one metre (no cliffs created by the blend).
        const i32 z = p.minZ + p.sizeZ / 2;
        for (i32 x = p.minX + p.sizeX; x < p.minX + p.sizeX + p.levelingRadius() + 2; ++x)
        {
            const float step = std::abs(g.surfaceHeight(x + 1, z) - g.surfaceHeight(x, z));
            const float natural = std::abs(g.shaper().naturalHeight(static_cast<float>(x + 1), static_cast<float>(z)) -
                g.shaper().naturalHeight(static_cast<float>(x), static_cast<float>(z)));
            CHECK(step <= natural + 1.0f + std::abs(g.shaper().naturalHeight(static_cast<float>(x), static_cast<float>(z)) - static_cast<float>(p.groundY)) * 0.5f);
        }
    }
}

TEST_CASE("Stamp voxels appear in generated chunks with rotation and foundation")
{
    test::TestWorld w;
    const WorldGenerator g(2024, w.data, w.blocks, w.stamps);
    const auto pois = placementsAround(g, 0, 0, 1024);
    REQUIRE(pois.size() > 10);
    std::set<int> rotationsSeen;
    for (size_t i = 0; i < 12; ++i)
    {
        const auto& p = pois[i];
        rotationsSeen.insert(p.rotation);
        // Generate the chunks under the POI and compare every stamp voxel.
        for (i32 z = p.minZ; z < p.minZ + p.sizeZ; ++z)
            for (i32 x = p.minX; x < p.minX + p.sizeX; ++x)
            {
                const ChunkCoord cc = chunkOf(x, 0, z);
                const auto column = g.generateColumn({cc.x, cc.z});
                auto at = [&](i32 wy)
                {
                    const i32 ry = wy - kWorldMinY;
                    return column[static_cast<size_t>(ry / kChunkSize)].get(localOf(x), ry % kChunkSize, localOf(z));
                };
                for (i32 ly = 0; ly < p.stamp->meta.size.y; ++ly)
                {
                    const Voxel expected = p.voxelAt(x, p.baseY() + ly, z);
                    if (expected != kStampKeepVoxel) CHECK(at(p.baseY() + ly) == expected);
                }
                // Foundation skirt below the bottom layer.
                CHECK_FALSE(at(p.baseY() - 1).isEmpty());
                CHECK_FALSE(at(p.baseY() - p.stamp->meta.blend.foundationDepth).isEmpty());
                x += 2; // sample every third column to keep the test fast
            }
        // Markers land inside the rotated footprint at the right height.
        for (const auto& m : p.markers())
        {
            CHECK(m.pos.x >= p.minX);
            CHECK(m.pos.x < p.minX + p.sizeX);
            CHECK(m.pos.z >= p.minZ);
            CHECK(m.pos.z < p.minZ + p.sizeZ);
            CHECK(m.pos.y == p.baseY() + 1);
        }
    }
    CHECK(rotationsSeen.size() >= 2);
}

TEST_CASE("Rotating a stamp rotates ramps with it")
{
    test::TestWorld w;
    const WorldGenerator g(2024, w.data, w.blocks, w.stamps);
    for (const auto& p : placementsAround(g, 0, 0, 1024))
    {
        // The roof's first row (z = 0) is ramps rising south in the stamp's own frame.
        // Find that roof voxel in world space and check its orientation turned with the stamp.
        const i32 roofY = p.baseY() + 3;
        for (i32 z = p.minZ; z < p.minZ + p.sizeZ; ++z)
            for (i32 x = p.minX; x < p.minX + p.sizeX; ++x)
            {
                const Voxel v = p.voxelAt(x, roofY, z);
                if (v.shape() != VoxelShape::Ramp) continue;
                const Orientation o = v.orientation();
                // Every roof ramp is either the stamp's S or N ramp, rotated.
                CHECK((o == rotateCW(Orientation::South, p.rotation) || o == rotateCW(Orientation::North, p.rotation)));
            }
    }
}

TEST_CASE("Real assets: all stamps, biomes and blocks load and the world generates")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    CHECK(content->stamps.stamps().size() >= 4);
    for (const char* id : {"camp_small", "ruined_tower", "shrine", "outpost"}) CHECK(content->stamps.find(id) != nullptr);
    CHECK(content->worldgen.biomes.size() >= 4);
    // Every overworld stamp uses at least one non-full shape (the DoD asks for partial and ramp
    // blocks). Dungeon rooms (Stage 5) are checked in test_dungeon_layout.cpp, town parts in
    // test_towns.cpp.
    size_t overworld = 0;
    for (const auto& s : content->stamps.stamps())
    {
        if (!s.meta.isStandalonePoi()) continue;
        ++overworld;
        bool shaped = false;
        for (Voxel v : s.body.voxels)
            if (v != kStampKeepVoxel && (v.shape() == VoxelShape::Partial || v.shape() == VoxelShape::Ramp)) shaped = true;
        CHECK_MESSAGE(shaped, s.meta.id);
    }
    const WorldGenerator g(content->config.worldSeed, content->worldgen, content->blockRegistry, content->stamps);
    const auto pois = placementsAround(g, 0, 0, 1024);
    std::set<std::string> kinds;
    for (const auto& p : pois)
        if (p.stamp->meta.isStandalonePoi()) kinds.insert(p.stamp->meta.id);
    // Every overworld stamp appears near spawn, except the Frozen Barrow's entrance (Stage 15):
    // it stands only in snow and mountains, which in this world start further out (1.4 km).
    CHECK(kinds.size() == overworld - 1);
    CHECK_FALSE(kinds.contains("barrow_entrance"));
    bool barrow = false;
    for (const auto& p : placementsAround(g, 0, 0, 2048)) barrow |= p.stamp->meta.id == "barrow_entrance";
    CHECK(barrow);
    const auto column = g.generateColumn({0, 0});
    CHECK(column.size() == static_cast<size_t>(kChunkRows));
}

TEST_CASE("Stamp tags and placement rules parse and validate")
{
    test::TestWorld w(false);
    auto good = loadStamp(R"({
        "id": "citadel",
        "type": "outpost",
        "tags": ["ancient", "landmark"],
        "size": [3, 2, 3],
        "anchor": [1, 0, 1],
        "placement": {
            "weight": 1.0,
            "max_slope": 5,
            "unique": true,
            "min_distance": 300,
            "min_distance_from_tags": { "village": 500, "camp": 200 }
        },
        "palette": { "#": "stone" },
        "layers": [ ["###","###","###"], ["###","###","###"] ]
    })", w.blocks);
    REQUIRE_MESSAGE(good.stamp, good.error);
    CHECK(good.stamp->meta.tags.size() == 2);
    CHECK(good.stamp->meta.hasTag("ancient"));
    CHECK(good.stamp->meta.hasTag("landmark"));
    CHECK_FALSE(good.stamp->meta.hasTag("village"));
    CHECK(good.stamp->meta.placement.unique);
    CHECK(good.stamp->meta.placement.minDistance == doctest::Approx(300.0f));
    REQUIRE(good.stamp->meta.placement.minDistanceFromTags.contains("village"));
    CHECK(good.stamp->meta.placement.minDistanceFromTags.at("village") == doctest::Approx(500.0f));
    CHECK(good.stamp->meta.placement.minDistanceFromTags.at("camp") == doctest::Approx(200.0f));

    // Validation errors
    CHECK_FALSE(loadStamp(R"({"id":"x","tags":"nope","size":[1,1,1],"anchor":[0,0,0],"palette":{"#":"stone"},"layers":[["#"]]})", w.blocks).stamp);
    CHECK_FALSE(loadStamp(R"({"id":"x","tags":[1],"size":[1,1,1],"anchor":[0,0,0],"palette":{"#":"stone"},"layers":[["#"]]})", w.blocks).stamp);
    CHECK_FALSE(loadStamp(R"({"id":"x","size":[1,1,1],"anchor":[0,0,0],"placement":{"unique":"yes"},"palette":{"#":"stone"},"layers":[["#"]]})", w.blocks).stamp);
    CHECK_FALSE(loadStamp(R"({"id":"x","size":[1,1,1],"anchor":[0,0,0],"placement":{"min_distance":-10},"palette":{"#":"stone"},"layers":[["#"]]})", w.blocks).stamp);
    CHECK_FALSE(loadStamp(R"({"id":"x","size":[1,1,1],"anchor":[0,0,0],"placement":{"min_distance_from_tags":{"a":-1}},"palette":{"#":"stone"},"layers":[["#"]]})", w.blocks).stamp);
}

TEST_CASE("Unique stamps appear at most once and placement stays order-independent")
{
    test::TestWorld w;
    auto uniq = loadStamp(R"({
        "id": "world_monument",
        "type": "shrine",
        "tags": ["unique_poi", "landmark"],
        "size": [3, 2, 3],
        "anchor": [1, 0, 1],
        "placement": { "weight": 100.0, "max_slope": 20, "unique": true },
        "palette": { "#": "stone" },
        "layers": [ ["###","###","###"], ["###","###","###"] ]
    })", w.blocks);
    REQUIRE_MESSAGE(uniq.stamp, uniq.error);
    w.stamps.add(*uniq.stamp);

    const WorldGenerator a(777, w.data, w.blocks, w.stamps);
    const WorldGenerator b(777, w.data, w.blocks, w.stamps);
    REQUIRE(a.placer().uniquePlacements().size() == 1);

    int countA = 0, countB = 0;
    std::vector<std::string> fa, fb;
    for (i32 rz = -8; rz <= 8; ++rz)
        for (i32 rx = -8; rx <= 8; ++rx)
            if (auto p = a.placer().placementInRegion(rx, rz))
            {
                if (p->stamp->meta.id == "world_monument") ++countA;
                fa.push_back(describePlacement(*p));
            }
    for (i32 rz = 8; rz >= -8; --rz)
        for (i32 rx = 8; rx >= -8; --rx)
            if (auto p = b.placer().placementInRegion(rx, rz))
            {
                if (p->stamp->meta.id == "world_monument") ++countB;
                fb.push_back(describePlacement(*p));
            }
    std::reverse(fb.begin(), fb.end());
    CHECK(countA == 1);
    CHECK(countB == 1);
    CHECK(fa == fb);
}

TEST_CASE("min_distance and min_distance_from_tags are enforced deterministically")
{
    test::TestWorld w(false);
    auto makeStamp = [&](const char* json)
    {
        auto r = loadStamp(json, w.blocks);
        REQUIRE_MESSAGE(r.stamp, r.error);
        w.stamps.add(*r.stamp);
    };
    makeStamp(R"({
        "id": "watchtower",
        "type": "outpost",
        "tags": ["tower"],
        "size": [3, 2, 3],
        "anchor": [1, 0, 1],
        "placement": { "weight": 2.0, "max_slope": 20, "min_distance": 260 },
        "palette": { "#": "stone" },
        "layers": [ ["###","###","###"], ["###","###","###"] ]
    })");
    makeStamp(R"({
        "id": "camp_tagged",
        "type": "camp",
        "tags": ["camp"],
        "size": [3, 2, 3],
        "anchor": [1, 0, 1],
        "placement": { "weight": 2.0, "max_slope": 20, "min_distance_from_tags": { "camp": 420 } },
        "palette": { "#": "stone" },
        "layers": [ ["###","###","###"], ["###","###","###"] ]
    })");

    const WorldGenerator a(12345, w.data, w.blocks, w.stamps);
    const WorldGenerator b(12345, w.data, w.blocks, w.stamps);

    std::vector<PlacedStamp> placedA, placedB;
    for (i32 rz = -6; rz <= 6; ++rz)
        for (i32 rx = -6; rx <= 6; ++rx)
            if (auto p = a.placer().placementInRegion(rx, rz)) placedA.push_back(*p);
    for (i32 rz = 6; rz >= -6; --rz)
        for (i32 rx = 6; rx >= -6; --rx)
            if (auto p = b.placer().placementInRegion(rx, rz)) placedB.push_back(*p);
    std::reverse(placedB.begin(), placedB.end());

    REQUIRE(placedA.size() == placedB.size());
    for (size_t i = 0; i < placedA.size(); ++i)
        CHECK(describePlacement(placedA[i]) == describePlacement(placedB[i]));
    REQUIRE(placedA.size() >= 4);

    auto dist = [](const PlacedStamp& p, const PlacedStamp& q)
    {
        return std::hypot((p.minX + p.sizeX * 0.5f) - (q.minX + q.sizeX * 0.5f),
            (p.minZ + p.sizeZ * 0.5f) - (q.minZ + q.sizeZ * 0.5f));
    };
    for (size_t i = 0; i < placedA.size(); ++i)
        for (size_t j = i + 1; j < placedA.size(); ++j)
        {
            const auto& p = placedA[i];
            const auto& q = placedA[j];
            const float d = dist(p, q);
            if (p.stamp->meta.id == "watchtower" || q.stamp->meta.id == "watchtower")
                CHECK(d >= 260.0f - 1e-2f);
            if (p.stamp->meta.hasTag("camp") && q.stamp->meta.hasTag("camp"))
                CHECK(d >= 420.0f - 1e-2f);
        }
}
