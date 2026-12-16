#include <doctest.h>

#include "bq/physics/CharacterController.h"
#include "bq/physics/DecorationCollision.h"
#include "bq/physics/VoxelCollision.h"
#include "bq/schema/Definitions.h"
#include "bq/world/BlockRegistry.h"

#include <unordered_map>

using namespace bq;

namespace
{

struct GridSampler : VoxelSampler
{
    std::unordered_map<ChunkCoord, Voxel, ChunkCoordHash> cells;
    Voxel voxelAt(i32 x, i32 y, i32 z) const override
    {
        auto it = cells.find(ChunkCoord{x, y, z});
        return it == cells.end() ? Voxel::air() : it->second;
    }
    void set(i32 x, i32 y, i32 z, Voxel v) { cells[ChunkCoord{x, y, z}] = v; }
    // Flat floor: top surface at y = 0 over [-r, r].
    void floor(i32 r)
    {
        for (i32 x = -r; x <= r; ++x)
            for (i32 z = -r; z <= r; ++z) set(x, -1, z, Voxel::make(1));
    }
};

Voxel partial(HeightLevel h) { return Voxel::make(1, VoxelShape::Partial, h); }

// Walk east for `seconds` at 60 Hz. Returns the final state.
CharacterState walkEast(const VoxelCollision& world, glm::vec3 start, float seconds, bool jump = false)
{
    CharacterState s;
    s.position = start;
    CharacterInput in;
    in.yaw = 1.5707963f; // facing east
    in.move = {0.0f, 1.0f};
    const float dt = 1.0f / 60.0f;
    // settle
    for (int i = 0; i < 10; ++i) stepCharacter(s, CharacterInput{}, dt, world);
    for (int i = 0; i < static_cast<int>(seconds * 60.0f); ++i)
    {
        in.jump = jump;
        stepCharacter(s, in, dt, world);
    }
    return s;
}

} // namespace

TEST_CASE("AABB overlap respects partial and ramp height fields")
{
    GridSampler g;
    g.set(0, 0, 0, partial(HeightLevel::Half));
    VoxelCollision c(g, nullptr);
    CHECK(c.overlapsSolid({{0.2f, 0.4f, 0.2f}, {0.8f, 1.0f, 0.8f}}));
    CHECK_FALSE(c.overlapsSolid({{0.2f, 0.5f, 0.2f}, {0.8f, 1.5f, 0.8f}})); // resting exactly on top
    CHECK_FALSE(c.overlapsSolid({{1.0f, 0.0f, 0.0f}, {2.0f, 1.0f, 1.0f}}));  // touching side only

    g.set(5, 0, 0, Voxel::make(1, VoxelShape::Ramp, HeightLevel::Full, Orientation::East)); // h = fx
    CHECK_FALSE(c.overlapsSolid({{5.0f, 0.3f, 0.0f}, {5.25f, 1.0f, 1.0f}}));  // low end, above surface
    CHECK(c.overlapsSolid({{5.6f, 0.5f, 0.0f}, {5.9f, 1.0f, 1.0f}}));         // high end, below surface

    auto top = c.highestSurface(5.0f, 5.5f, 0.0f, 1.0f, 0.0f, 2.0f);
    REQUIRE(top);
    CHECK(*top == doctest::Approx(0.5f));
}

TEST_CASE("Character stands on flat ground")
{
    GridSampler g;
    g.floor(8);
    VoxelCollision c(g, nullptr);
    CharacterState s;
    s.position = {0.5f, 2.0f, 0.5f};
    for (int i = 0; i < 120; ++i) stepCharacter(s, CharacterInput{}, 1.0f / 60.0f, c);
    CHECK(s.onGround);
    CHECK(s.position.y == doctest::Approx(0.0f).epsilon(0.001));
}

TEST_CASE("Character auto-steps 0.25 m and 0.5 m partials but not 0.75 m")
{
    for (auto [level, climbs] : {std::pair{HeightLevel::Quarter, true}, std::pair{HeightLevel::Half, true},
             std::pair{HeightLevel::ThreeQuarter, false}})
    {
        GridSampler g;
        g.floor(16);
        for (i32 x = 3; x <= 10; ++x)
            for (i32 z = -3; z <= 3; ++z) g.set(x, 0, z, partial(level));
        VoxelCollision c(g, nullptr);
        const CharacterState s = walkEast(c, {0.5f, 0.0f, 0.5f}, 1.5f);
        if (climbs)
        {
            CHECK(s.position.x > 4.0f);
            CHECK(s.position.y == doctest::Approx(0.25f * (static_cast<float>(level) + 1.0f)).epsilon(0.01));
        }
        else
        {
            CHECK(s.position.x < 3.0f);
            CHECK(s.position.y == doctest::Approx(0.0f).epsilon(0.01));
        }
    }
}

TEST_CASE("Character jumps onto a 0.75 m step")
{
    GridSampler g;
    g.floor(16);
    for (i32 x = 3; x <= 10; ++x)
        for (i32 z = -3; z <= 3; ++z) g.set(x, 0, z, partial(HeightLevel::ThreeQuarter));
    VoxelCollision c(g, nullptr);
    const CharacterState s = walkEast(c, {0.5f, 0.0f, 0.5f}, 1.5f, true);
    CHECK(s.position.x > 4.0f);
}

TEST_CASE("Character walks up a ramp staircase without jumping and back down")
{
    // A line of east-facing ramps, each one block higher than the last, with solid fill below.
    GridSampler g;
    g.floor(32);
    for (i32 i = 0; i < 6; ++i)
    {
        const i32 x = 3 + i;
        for (i32 z = -2; z <= 2; ++z)
        {
            for (i32 y = 0; y < i; ++y) g.set(x, y, z, Voxel::make(1));
            g.set(x, i, z, Voxel::make(1, VoxelShape::Ramp, HeightLevel::Full, Orientation::East));
        }
    }
    // Plateau after the ramps at height 6.
    for (i32 x = 9; x <= 14; ++x)
        for (i32 z = -2; z <= 2; ++z)
            for (i32 y = 0; y < 6; ++y) g.set(x, y, z, Voxel::make(1));

    VoxelCollision c(g, nullptr);
    const CharacterState up = walkEast(c, {0.5f, 0.0f, 0.5f}, 3.0f);
    CHECK(up.position.x > 9.5f);
    CHECK(up.position.y == doctest::Approx(6.0f).epsilon(0.01));
    CHECK(up.onGround);

    // Walk back down (west) and stay glued to the ramp surface.
    CharacterState s = up;
    CharacterInput in;
    in.yaw = -1.5707963f;
    in.move = {0.0f, 1.0f};
    bool alwaysGrounded = true;
    for (int i = 0; i < 200; ++i)
    {
        stepCharacter(s, in, 1.0f / 60.0f, c);
        if (s.position.x > 3.5f && s.position.x < 8.5f && !s.onGround) alwaysGrounded = false;
    }
    CHECK(alwaysGrounded);
    CHECK(s.position.x < 3.0f);
    CHECK(s.position.y == doctest::Approx(0.0f).epsilon(0.01));
}

TEST_CASE("Character is blocked by a full-block wall")
{
    GridSampler g;
    g.floor(16);
    for (i32 z = -3; z <= 3; ++z) g.set(4, 0, z, Voxel::make(1));
    VoxelCollision c(g, nullptr);
    const CharacterState s = walkEast(c, {0.5f, 0.0f, 0.5f}, 1.5f);
    CHECK(s.position.x <= 3.7f + 1e-3f);
    CHECK(s.position.x > 3.5f); // walked right up to it
}

TEST_CASE("Character crosses chunk borders on negative coordinates")
{
    GridSampler g;
    for (i32 x = -40; x <= 0; ++x)
        for (i32 z = -2; z <= 2; ++z) g.set(x, -1, z, Voxel::make(1));
    VoxelCollision c(g, nullptr);
    CharacterState s;
    s.position = {-0.5f, 0.0f, 0.5f};
    CharacterInput in;
    in.yaw = -1.5707963f; // west
    in.move = {0.0f, 1.0f};
    for (int i = 0; i < 480; ++i) stepCharacter(s, in, 1.0f / 60.0f, c);
    CHECK(s.position.x < -32.0f);
    CHECK(s.onGround);
    CHECK(s.position.y == doctest::Approx(0.0f).epsilon(0.01));
}

TEST_CASE("Raycast hits full and partial blocks")
{
    GridSampler g;
    g.set(5, 0, 0, Voxel::make(1));
    g.set(2, 0, 3, partial(HeightLevel::Quarter));
    VoxelCollision c(g, nullptr);

    auto hit = c.raycast({0.5f, 0.5f, 0.5f}, {1.0f, 0.0f, 0.0f}, 20.0f);
    REQUIRE(hit);
    CHECK(hit->cell == glm::ivec3{5, 0, 0});
    CHECK(hit->normal == glm::ivec3{-1, 0, 0});
    CHECK(hit->distance == doctest::Approx(4.5f));

    // Above the quarter slab: misses at y=0.5, hits from above.
    CHECK_FALSE(c.raycast({0.5f, 0.5f, 3.5f}, {1.0f, 0.0f, 0.0f}, 4.0f));
    auto down = c.raycast({2.5f, 3.0f, 3.5f}, {0.0f, -1.0f, 0.0f}, 10.0f);
    REQUIRE(down);
    CHECK(down->cell == glm::ivec3{2, 0, 3});
    CHECK(down->distance == doctest::Approx(2.75f).epsilon(0.05));
}

TEST_CASE("Solid-only raycasts (the third-person camera) pass through flowers")
{
    const BlockRegistry blocks(parseBlockDefs(R"({"blocks":[
        {"id":0,"name":"air","solid":false,"render":"none"},
        {"id":1,"name":"stone"},
        {"id":2,"name":"wildflower","solid":false,"render":"cross"}]})")
            .items);
    GridSampler g;
    g.set(2, 0, 0, Voxel::make(2));
    g.set(5, 0, 0, Voxel::make(1));
    VoxelCollision c(g, &blocks);

    auto aim = c.raycast({0.5f, 0.5f, 0.5f}, {1.0f, 0.0f, 0.0f}, 20.0f); // aiming still finds the flower
    REQUIRE(aim);
    CHECK(aim->cell == glm::ivec3{2, 0, 0});
    auto camera = c.raycast({0.5f, 0.5f, 0.5f}, {1.0f, 0.0f, 0.0f}, 20.0f, true);
    REQUIRE(camera);
    CHECK(camera->cell == glm::ivec3{5, 0, 0});
}

TEST_CASE("Character climbs onto a ramp from its side but not up its back")
{
    // A north-rising ramp row at x = 3, entered from the west: its west face is a triangle (low at
    // the south end), so the character steps onto the slope.
    GridSampler g;
    g.floor(16);
    for (i32 z = -3; z <= 3; ++z) g.set(3, 0, z, Voxel::make(1, VoxelShape::Ramp, HeightLevel::Full, Orientation::North));
    VoxelCollision c(g, nullptr);
    const CharacterState side = walkEast(c, {0.5f, 0.0f, 0.5f}, 1.5f);
    CHECK(side.position.x > 4.0f);

    // An east-rising ramp entered from the east walks into its full-height back: blocked.
    GridSampler h;
    h.floor(16);
    for (i32 z = -3; z <= 3; ++z) h.set(-3, 0, z, Voxel::make(1, VoxelShape::Ramp, HeightLevel::Full, Orientation::East));
    VoxelCollision c2(h, nullptr);
    CharacterState s;
    s.position = {0.5f, 0.0f, 0.5f};
    CharacterInput in;
    in.yaw = -1.5707963f; // west
    in.move = {0.0f, 1.0f};
    for (int i = 0; i < 90; ++i) stepCharacter(s, in, 1.0f / 60.0f, c2);
    CHECK(s.position.x > -2.0f - 0.31f);
    CHECK(s.position.y == doctest::Approx(0.0f).epsilon(0.01));
}

TEST_CASE("Decoration colliders: Box, OBB, Sphere, Cylinder, Capsule, and compound volumes")
{
    GridSampler g;
    g.floor(16);

    // Build a compound decoration at (4, 0, 0) consisting of:
    //   1) A low step-able crate box on the west side (height 0.4 m -> character can step onto it)
    //   2) A tall pillar cylinder behind it at x = 6 (height 2.0 m, radius 0.5 m -> blocks character)
    //   3) A rotated OBB (45° yaw) at (0, 0, 5)
    //   4) A sphere at (-4, 1, 0) and a capsule at (-4, 1, 4)
    ColliderList list;
    {
        StampDecoration dec;
        dec.pos = {4.0f, 0.0f, 0.0f};
        DecorationCollider crate;
        crate.type = CollisionShapeType::Box;
        crate.offset = {-1.0f, 0.2f, 0.0f};
        crate.size = {1.0f, 0.4f, 2.0f};

        DecorationCollider pillar;
        pillar.type = CollisionShapeType::Cylinder;
        pillar.offset = {1.5f, 1.0f, 0.0f};
        pillar.radius = 0.5f;
        pillar.height = 2.0f;

        const glm::mat4 m = decorationLocalMatrix(dec);
        list.colliders.push_back(buildWorldCollider(m, crate));
        list.colliders.push_back(buildWorldCollider(m, pillar));
    }
    {
        StampDecoration obbDec;
        obbDec.pos = {0.0f, 0.5f, 5.0f};
        obbDec.yaw = 45.0f;
        DecorationCollider box;
        box.type = CollisionShapeType::Box;
        box.size = {2.0f, 1.0f, 0.4f};
        list.colliders.push_back(buildWorldCollider(decorationLocalMatrix(obbDec), box));
    }
    {
        StampDecoration sphDec;
        sphDec.pos = {-4.0f, 1.0f, 0.0f};
        DecorationCollider sph;
        sph.type = CollisionShapeType::Sphere;
        sph.radius = 0.75f;
        list.colliders.push_back(buildWorldCollider(decorationLocalMatrix(sphDec), sph));
    }
    {
        StampDecoration capDec;
        capDec.pos = {-4.0f, 1.0f, 4.0f};
        DecorationCollider cap;
        cap.type = CollisionShapeType::Capsule;
        cap.radius = 0.4f;
        cap.height = 2.0f;
        list.colliders.push_back(buildWorldCollider(decorationLocalMatrix(capDec), cap));
    }

    VoxelCollision world(g, nullptr, &list);

    // Character walks east from x=0.5: steps onto the 0.4 m crate at x=2.5..3.5, then is stopped by the pillar at x=5.0.
    const CharacterState walked = walkEast(world, {0.5f, 0.0f, 0.0f}, 2.0f);
    CHECK(walked.position.x > 3.5f);
    CHECK(walked.position.x < 5.0f); // stopped before pillar centre (5.5 - 0.5 = 5.0)
    CHECK(walked.onGround);

    // Standing directly on the crate reports surface at y = 0.4.
    const auto crateH = world.groundHeightAt(3.0f, 0.0f, 2.0f, 3.0f);
    REQUIRE(crateH);
    CHECK(*crateH == doctest::Approx(0.4f).epsilon(0.01));

    // Rotated OBB (45° CW yaw: long axis runs (-X,-Z) to (+X,+Z)): perpendicular corner inside AABB but outside OBB does NOT overlap.
    CHECK(world.overlapsSolid({{-0.1f, 0.1f, 4.9f}, {0.1f, 0.9f, 5.1f}}));
    CHECK_FALSE(world.overlapsSolid({{0.55f, 0.1f, 4.25f}, {0.75f, 0.9f, 4.45f}}));

    // Sphere overlap & raycast (solidOnly = true).
    CHECK(world.overlapsSolid({{-4.1f, 0.9f, -0.1f}, {-3.9f, 1.1f, 0.1f}}));
    CHECK_FALSE(world.overlapsSolid({{-4.9f, 1.7f, 0.7f}, {-4.7f, 1.9f, 0.9f}})); // outside corner of sphere AABB
    const auto sphHit = world.raycast({-1.0f, 1.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}, 10.0f, true);
    REQUIRE(sphHit);
    CHECK(sphHit->distance == doctest::Approx(2.25f).epsilon(0.02));

    // Capsule overlap & raycast.
    CHECK(world.overlapsSolid({{-4.1f, 1.85f, 3.9f}, {-3.9f, 1.95f, 4.1f}})); // inside top dome (y up to 2.0)
    CHECK_FALSE(world.overlapsSolid({{-3.65f, 1.85f, 4.35f}, {-3.55f, 1.95f, 4.45f}})); // corner outside dome
    const auto capHit = world.raycast({-1.0f, 1.0f, 4.0f}, {-1.0f, 0.0f, 0.0f}, 10.0f, true);
    REQUIRE(capHit);
    CHECK(capHit->distance == doctest::Approx(2.6f).epsilon(0.02));

    // Cylinder raycast from the side.
    const auto cylHit = world.raycast({1.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 10.0f, true);
    REQUIRE(cylHit);
    CHECK(cylHit->distance == doctest::Approx(4.0f).epsilon(0.02));
}
