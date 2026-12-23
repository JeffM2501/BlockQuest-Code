// Voxel-aware navigation (Stage 5): floors, edges (steps, ramps, jumps, drops, head room),
// corner cutting, A* results and smoothing. See docs/AI_AND_NAVIGATION.md.
#include <doctest.h>

#include "TestWorld.h"

#include "bq/nav/NavGrid.h"
#include "bq/worldgen/WorldGenerator.h"

#include <glm/geometric.hpp>

using namespace bq;
using namespace bq::nav;

namespace
{

struct GridSource : NavSource
{
    test::GridSampler grid;
    bool columnReady(ColumnCoord) const override { return true; }
    u32 columnVersion(ColumnCoord) const override { return version; }
    Voxel voxelAt(i32 x, i32 y, i32 z) const override { return grid.voxelAt(x, y, z); }
    u32 version = 0;
};

struct NavFixture
{
    test::TestWorld tw{false};
    GridSource src;
    NavGrid nav{src, tw.blocks};

    static Voxel stone() { return Voxel::make(1); }
    static Voxel slab(HeightLevel h) { return Voxel::make(1, VoxelShape::Partial, h); }
    static Voxel ramp(Orientation o) { return Voxel::make(1, VoxelShape::Ramp, HeightLevel::Full, o); }

    // Stone floor (top at y = 1) over [x0, x1] x [z0, z1].
    void plane(i32 x0, i32 z0, i32 x1, i32 z1)
    {
        for (i32 z = z0; z <= z1; ++z)
            for (i32 x = x0; x <= x1; ++x) src.grid.set(x, 0, z, stone());
    }
    void column(i32 x, i32 z, i32 y0, i32 y1)
    {
        for (i32 y = y0; y <= y1; ++y) src.grid.set(x, y, z, stone());
    }
    static glm::vec3 at(float x, float y, float z) { return {x + 0.5f, y, z + 0.5f}; }
};

// Same source, but jumping isn't allowed: a path found with it climbs by steps and ramps only.
NavConfig noJumps()
{
    NavConfig c;
    c.jumpHeight = c.stepHeight;
    return c;
}

} // namespace

TEST_CASE_FIXTURE(NavFixture, "nav: floors are solid tops with head room, partials and ramps included")
{
    plane(0, 0, 3, 3);
    src.grid.set(1, 1, 1, slab(HeightLevel::Half));
    src.grid.set(2, 1, 2, ramp(Orientation::East));
    column(3, 3, 1, 1);
    column(3, 3, 3, 3); // 1 m gap above the block at y = 1: no floor there, but one on top
    CHECK(nav.floors(0, 0) == std::vector<float>{1.0f});
    CHECK(nav.floors(1, 1) == std::vector<float>{1.5f});
    CHECK(nav.floors(2, 2) == std::vector<float>{1.5f}); // ramp: height at the cell centre
    CHECK(nav.floors(3, 3) == std::vector<float>{4.0f});
    CHECK(nav.floors(9, 9).empty());
    CHECK(nav.floorNear({0.5f, 1.2f, 0.5f}).value() == doctest::Approx(1.0f));
    CHECK_FALSE(nav.floorNear({0.5f, 5.0f, 0.5f}).has_value());
}

TEST_CASE_FIXTURE(NavFixture, "nav: open ground gives a straight, smoothed path")
{
    plane(0, 0, 20, 20);
    const auto p = nav.findPath(at(1, 1, 1), at(15, 1, 15));
    REQUIRE(p.found);
    REQUIRE(p.points.size() == 1);
    CHECK(p.points.back().x == doctest::Approx(15.5f));
    CHECK(p.points.back().z == doctest::Approx(15.5f));
    // Same query, same answer.
    const auto again = nav.findPath(at(1, 1, 1), at(15, 1, 15));
    CHECK(again.points == p.points);
}

TEST_CASE_FIXTURE(NavFixture, "nav: walls force a detour through the gap; no gap means a partial path")
{
    plane(0, 0, 20, 20);
    for (i32 z = 0; z <= 20; ++z)
        if (z != 15) column(10, z, 1, 3);
    auto p = nav.findPath(at(5, 1, 5), at(15, 1, 5));
    REQUIRE(p.found);
    // Where the (smoothed) path crosses the wall's line, it's at the gap.
    glm::vec3 prev = at(5, 1, 5);
    int crossings = 0;
    for (const auto& q : p.points)
    {
        if ((prev.x - 10.5f) * (q.x - 10.5f) <= 0.0f && prev.x != q.x)
        {
            const float z = prev.z + (q.z - prev.z) * (10.5f - prev.x) / (q.x - prev.x);
            CHECK(z == doctest::Approx(15.5f).epsilon(0.04));
            ++crossings;
        }
        prev = q;
    }
    CHECK(crossings == 1);

    column(10, 15, 1, 3); // close it
    nav.clear();
    p = nav.findPath(at(5, 1, 5), at(15, 1, 5));
    CHECK_FALSE(p.found);
    CHECK(p.partial);
    CHECK(p.points.back().x < 10.0f); // got as close as it could on this side
}

TEST_CASE_FIXTURE(NavFixture, "nav: quarter and half steps and ramps climb without jumping; a sheer 2 m wall doesn't")
{
    plane(0, 0, 20, 4);
    // Half-slab staircase up to a 2 m platform at x >= 10: 1.5, 2.0, 2.5, 3.0.
    src.grid.set(6, 1, 2, slab(HeightLevel::Half));
    column(7, 2, 1, 1);
    src.grid.set(8, 2, 2, slab(HeightLevel::Half));
    for (i32 x = 9; x <= 20; ++x)
        for (i32 z = 0; z <= 4; ++z) column(x, z, 1, 2);
    // Walls either side of the staircase so it's the only way up.
    for (i32 x = 6; x <= 8; ++x)
    {
        column(x, 0, 1, 4);
        column(x, 1, 1, 4);
        column(x, 3, 1, 4);
        column(x, 4, 1, 4);
    }
    const glm::vec3 start = at(2, 1, 2);
    auto p = nav.findPath(start, at(15, 3, 2));
    REQUIRE(p.found);
    CHECK(p.points.back().y == doctest::Approx(3.0f));
    CHECK(NavGrid(src, tw.blocks, noJumps()).findPath(start, at(15, 3, 2)).found);

    // Remove the stairs: a 2 m wall can't be climbed.
    src.grid.set(6, 1, 2, Voxel::air());
    src.grid.set(7, 1, 2, Voxel::air());
    src.grid.set(7, 2, 2, Voxel::air());
    src.grid.set(8, 2, 2, Voxel::air());
    nav.clear();
    p = nav.findPath(start, at(15, 3, 2));
    CHECK_FALSE(p.found);

    // A ramp up to a 1 m step, then a ramp up to the platform.
    nav.clear();
    src.grid.set(7, 1, 2, ramp(Orientation::East));
    column(8, 2, 1, 1);
    src.grid.set(8, 2, 2, ramp(Orientation::East));
    p = nav.findPath(start, at(15, 3, 2));
    REQUIRE(p.found);
    CHECK(NavGrid(src, tw.blocks, noJumps()).findPath(start, at(15, 3, 2)).found);
}

TEST_CASE_FIXTURE(NavFixture, "nav: single blocks are jumped (with head room), drops up to 3 m are taken")
{
    plane(0, 0, 12, 2);
    for (i32 x = 6; x <= 12; ++x)
        for (i32 z = 0; z <= 2; ++z) column(x, z, 1, 1); // 1 m step at x = 6
    auto p = nav.findPath(at(1, 1, 1), at(10, 2, 1));
    REQUIRE(p.found);
    CHECK(p.points.back().y == doctest::Approx(2.0f));

    // A ceiling right above the lower floor next to the step: no room to jump.
    for (i32 z = 0; z <= 2; ++z) column(5, z, 3, 3); // 2 m clear at x = 5, needs 2.8 to jump onto y = 2
    nav.clear();
    p = nav.findPath(at(1, 1, 1), at(10, 2, 1));
    CHECK_FALSE(p.found);

    // Drops: 3 m is fine, 5 m isn't.
    NavFixture f2;
    f2.plane(0, 0, 3, 2);
    for (i32 x = 0; x <= 3; ++x)
        for (i32 z = 0; z <= 2; ++z) f2.column(x, z, 1, 3); // platform top at 4
    f2.plane(4, 0, 8, 2);                                   // ground top at 1: a 3 m drop
    CHECK(f2.nav.findPath(at(1, 4, 1), at(7, 1, 1)).found);
    for (i32 x = 0; x <= 3; ++x)
        for (i32 z = 0; z <= 2; ++z) f2.column(x, z, 4, 5); // now a 5 m drop
    f2.nav.clear();
    CHECK_FALSE(f2.nav.findPath(at(1, 6, 1), at(7, 1, 1)).found);
}

TEST_CASE_FIXTURE(NavFixture, "nav: canJumpTo allows single blocks with head room only, like a jump edge")
{
    plane(0, 0, 10, 10);
    column(5, 4, 1, 1);                                   // a 1 m block east of (4, 4)
    src.grid.set(4, 1, 5, slab(HeightLevel::Half));       // a half slab north: a step, not a jump
    column(3, 4, 1, 2);                                   // a 2 m wall west
    column(4, 3, 1, 1);                                   // a 1 m block south ...
    const glm::vec3 feet = at(4, 1, 4);
    CHECK(nav.canJumpTo(feet, at(5, 1, 4)));
    CHECK(nav.canJumpTo(feet, at(4, 1, 3)));
    CHECK_FALSE(nav.canJumpTo(feet, at(4, 1, 5)));        // step: walk it
    CHECK_FALSE(nav.canJumpTo(feet, at(3, 1, 4)));        // too high to clear
    CHECK_FALSE(nav.canJumpTo(feet, at(5, 1, 5)));        // diagonal
    CHECK_FALSE(nav.canJumpTo(feet, at(6, 1, 4)));        // not a neighbour
    CHECK_FALSE(nav.canJumpTo(feet, feet));
    CHECK_FALSE(nav.canJumpTo(at(7, 1, 7), at(8, 1, 7))); // flat ground: nothing to jump

    // ... and a ceiling over the take-off cell leaves no room to jump onto it.
    column(4, 4, 3, 3);                                   // 2 m clear above (4, 4); a jump to 2 m needs 2.8
    nav.clear();
    CHECK_FALSE(nav.canJumpTo(feet, at(5, 1, 4)));
    CHECK_FALSE(nav.canJumpTo(feet, at(4, 1, 3)));
}

TEST_CASE_FIXTURE(NavFixture, "nav: tunnels need 1.8 m of head room")
{
    plane(0, 0, 12, 2);
    for (i32 x = 4; x <= 8; ++x)
    {
        column(x, 0, 1, 3);
        column(x, 2, 1, 3);
        src.grid.set(x, 3, 1, stone()); // roof: 2 m of clearance in the tunnel (y 1..3)
    }
    CHECK(nav.findPath(at(1, 1, 1), at(11, 1, 1)).found);
    for (i32 x = 4; x <= 8; ++x) src.grid.set(x, 1, 1, slab(HeightLevel::Half)); // raise the floor to 1.5: 1.5 m left
    nav.clear();
    CHECK_FALSE(nav.findPath(at(1, 1, 1), at(11, 1, 1)).found);
}

TEST_CASE_FIXTURE(NavFixture, "nav: diagonal moves never cut corners")
{
    // A diagonal wall of single blocks touching only at their corners.
    plane(0, 0, 10, 10);
    for (i32 i = 0; i <= 10; ++i) column(i, 10 - i, 1, 3);
    const auto p = nav.findPath(at(2, 1, 2), at(8, 1, 8));
    CHECK_FALSE(p.found);
}

TEST_CASE_FIXTURE(NavFixture, "nav: the node cap gives a partial path toward the goal")
{
    plane(0, 0, 60, 60);
    for (i32 z = 0; z <= 55; ++z) column(30, z, 1, 3); // long wall: the goal is far around it
    PathQuery q;
    q.maxNodes = 64;
    const auto p = nav.findPath(at(25, 1, 10), at(35, 1, 10), q);
    CHECK_FALSE(p.found);
    CHECK(p.partial);
    CHECK(p.expanded <= 64);
    q.maxNodes = 8000;
    q.maxRadius = 80.0f;
    CHECK(nav.findPath(at(25, 1, 10), at(35, 1, 10), q).found);
}

TEST_CASE_FIXTURE(NavFixture, "nav: columns rebuild when their version changes")
{
    plane(0, 0, 4, 4);
    CHECK(nav.floors(2, 2) == std::vector<float>{1.0f});
    src.grid.set(2, 1, 2, stone());
    CHECK(nav.floors(2, 2) == std::vector<float>{1.0f}); // cached
    ++src.version;
    CHECK(nav.floors(2, 2) == std::vector<float>{2.0f});
    CHECK(nav.stats().columnsBuilt == 2);
}

TEST_CASE_FIXTURE(NavFixture, "nav: deep water isn't a floor; shallow water is, at a cost")
{
    const Voxel water = Voxel::make(9);                    // a source: surface 0.875 m up its cell
    const Voxel shallow = Voxel::make(9, VoxelShape::Partial, HeightLevel::Quarter); // level 3: 0.125 m
    plane(0, 0, 20, 20);
    // A trench across the whole map at x = 8..10, its bed a block down, full of water.
    for (i32 z = 0; z <= 20; ++z)
        for (i32 x = 8; x <= 10; ++x)
        {
            src.grid.set(x, 0, z, water);
            src.grid.set(x, -1, z, stone());
        }
    CHECK(nav.floors(9, 5).empty());
    const auto blocked = nav.findPath(at(2, 1, 10), at(16, 1, 10));
    CHECK_FALSE(blocked.found);

    // Fill the trench back up, then lay a thin film of flowing water over the middle strip.
    for (i32 z = 0; z <= 20; ++z)
        for (i32 x = 8; x <= 10; ++x)
        {
            src.grid.set(x, 0, z, stone());
            src.grid.set(x, 1, z, shallow);
        }
    ++src.version;
    nav.clear();
    CHECK(nav.floors(9, 5) == std::vector<float>{1.0f});
    CHECK(nav.wetAt(at(9, 1, 5)));
    CHECK_FALSE(nav.wetAt(at(2, 1, 5)));
    const auto wade = nav.findPath(at(2, 1, 10), at(16, 1, 10));
    CHECK(wade.found);
}

TEST_CASE_FIXTURE(NavFixture, "nav: deep lava blocks paths; shallow lava is avoided when dry ground goes around")
{
    const MaterialId lavaId = *tw.blocks.find("lava");
    const Voxel deepLava = Voxel::make(lavaId);
    const Voxel shallowLava = Voxel::make(lavaId, VoxelShape::Partial, HeightLevel::Half); // level 2: 0.375 m
    plane(0, 0, 20, 20);

    // Deep lava trench: impassable.
    for (i32 z = 0; z <= 20; ++z)
    {
        src.grid.set(10, 0, z, deepLava);
        src.grid.set(10, -1, z, stone());
    }
    CHECK(nav.floors(10, 10).empty());
    CHECK_FALSE(nav.findPath(at(2, 1, 10), at(18, 1, 10)).found);

    // Restore flat floor, put a small 2x3 shallow lava puddle across the direct line at z = 9..11.
    for (i32 z = 0; z <= 20; ++z) src.grid.set(10, 0, z, stone());
    for (i32 z = 9; z <= 11; ++z)
        for (i32 x = 9; x <= 10; ++x) src.grid.set(x, 1, z, shallowLava);
    ++src.version;
    nav.clear();
    CHECK_FALSE(nav.walkableLine(at(5, 1, 10), at(15, 1, 10)));
    const auto detour = nav.findPath(at(5, 1, 10), at(15, 1, 10));
    REQUIRE(detour.found);
    // Detour goes around z < 9 or z > 11 instead of walking straight through z = 10.
    bool wentAround = false;
    for (const auto& pt : detour.points)
        if (pt.z < 9.0f || pt.z > 12.0f) wentAround = true;
    CHECK(wentAround);
}

TEST_CASE("nav: reading a column's chunks finds the floors a block by block scan does (Stage 16 milestone 13)")
{
    // Chunks are read with shortcuts (runs of one block, uniform chunks); voxelAt isn't.
    test::TestWorld tw(true, true);
    const WorldGenerator gen(1337, tw.data, tw.blocks, tw.stamps);
    struct Source : NavSource
    {
        std::unordered_map<ColumnCoord, std::vector<Chunk>, ColumnCoordHash> columns;
        bool asChunks = true;
        bool columnReady(ColumnCoord c) const override { return columns.contains(c); }
        u32 columnVersion(ColumnCoord) const override { return 0; }
        const std::vector<Chunk>* columnChunks(ColumnCoord c) const override { return asChunks ? &columns.at(c) : nullptr; }
        Voxel voxelAt(i32 x, i32 y, i32 z) const override
        {
            const i32 ry = y - kWorldMinY;
            return columns.at({floorDiv(x, kChunkSize), floorDiv(z, kChunkSize)})[static_cast<size_t>(ry / kChunkSize)].get(localOf(x), ry % kChunkSize, localOf(z));
        }
    } fast;
    for (i32 cz = -1; cz <= 1; ++cz)
        for (i32 cx = -1; cx <= 1; ++cx) fast.columns[{cx, cz}] = gen.generateColumn({cx, cz});
    // What the terrain may not have: stacked partials, ramps and floors, a chunk solid throughout
    // under one that isn't, and two solid chunks in a row with a gap dug into the lower.
    auto& dug = fast.columns[{0, 0}];
    dug[0].fill(Voxel::make(1));
    dug[1].fill(Voxel::make(1));
    dug[2].fill(Voxel::make(1));
    for (i32 x = 0; x < kChunkSize; ++x)
    {
        for (i32 y = 10; y < 10 + x % 6; ++y) dug[1].set(x, y, 3, Voxel::air());
        dug[1].set(x, 9, 3, Voxel::make(1, VoxelShape::Partial, x % 2 ? HeightLevel::Half : HeightLevel::Quarter));
        for (i32 y = 20; y < 24; ++y) dug[1].set(x, y, 5, Voxel::make(1, VoxelShape::Partial, HeightLevel::Half)); // the same partial, stacked
        dug[1].set(x, 20, 7, Voxel::make(1, VoxelShape::Ramp, HeightLevel::Full, Orientation::East));
        for (i32 y = 21; y < 25; ++y) dug[1].set(x, y, 7, Voxel::air());
    }
    Source slow = fast;
    slow.asChunks = false;
    NavGrid a(fast, tw.blocks), b(slow, tw.blocks);
    int different = 0, floors = 0, several = 0;
    for (i32 z = -kChunkSize; z < 2 * kChunkSize; ++z)
        for (i32 x = -kChunkSize; x < 2 * kChunkSize; ++x)
        {
            const auto fa = a.floors(x, z), fb = b.floors(x, z);
            different += fa != fb;
            floors += static_cast<int>(fb.size());
            several += fb.size() > 1;
            for (const float h : fb) different += a.wetAt({static_cast<float>(x) + 0.5f, h, static_cast<float>(z) + 0.5f}) != b.wetAt({static_cast<float>(x) + 0.5f, h, static_cast<float>(z) + 0.5f});
        }
    CHECK(different == 0);
    CHECK(floors > 9 * 1024);
    CHECK(several > 20);
    for (const float to : {-20.0f, 10.0f, 50.0f}) // and so the same paths
    {
        const float y = a.floors(5, 40).back();
        const auto pa = a.findPath({5.5f, y, 40.5f}, {to, y, -8.0f}), pb = b.findPath({5.5f, y, 40.5f}, {to, y, -8.0f});
        CHECK(pa.points == pb.points);
        CHECK(pa.expanded == pb.expanded);
    }
}
