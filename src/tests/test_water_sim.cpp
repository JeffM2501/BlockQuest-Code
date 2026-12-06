// Water in the simulation: swimming and wading (docs/WATER.md).
#include <doctest.h>

#include "TestWorld.h"

#include "bq/physics/CharacterController.h"
#include "bq/physics/VoxelCollision.h"
#include "bq/world/Water.h"

using namespace bq;

namespace
{

constexpr float kDt = 1.0f / 60.0f;

struct Pool
{
    test::TestWorld w{false};
    test::GridSampler grid;
    MaterialId stone = *w.blocks.find("stone");
    MaterialId waterId = *w.blocks.find("water");
    // A 20 x 20 pool of sources `depth` deep: floor top at y = 0, water cells 0 .. depth-1,
    // ringed by stone to y = depth (a bank whose top is depth, just above the surface).
    explicit Pool(int depth)
    {
        for (i32 x = -12; x <= 12; ++x)
            for (i32 z = -12; z <= 12; ++z)
            {
                grid.set(x, -1, z, Voxel::make(stone));
                const bool inside = x > -10 && x < 10 && z > -10 && z < 10;
                for (i32 y = 0; y < depth; ++y) grid.set(x, y, z, inside ? water::make(waterId, 0) : Voxel::make(stone));
            }
    }
    VoxelCollision world() const { return VoxelCollision(grid, &w.blocks); }
};

CharacterState run(const VoxelCollision& world, CharacterState s, CharacterInput in, float seconds)
{
    for (int i = 0; i < static_cast<int>(seconds / kDt); ++i) stepCharacter(s, in, kDt, world);
    return s;
}

} // namespace

TEST_CASE("Swimmers float with their head above the surface; Space rises, the dive key sinks")
{
    Pool pool(4); // surface at 3.875
    const auto world = pool.world();
    CharacterState s;
    s.position = {0.5f, 0.0f, 0.5f}; // standing on the bottom
    CHECK(submersion(s.position, world) == doctest::Approx(1.0f));
    s = run(world, s, {}, 4.0f);
    const CharacterParams p;
    CHECK(s.swimming());
    CHECK(s.position.y + p.eyeHeight > 3.875f);       // eyes out of the water
    CHECK(s.position.y + p.eyeHeight < 3.875f + 0.8f); // but floating in it, not standing on anything
    CHECK(std::abs(s.velocity.y) < 0.6f);

    CharacterInput dive;
    dive.flyDown = true;
    const auto down = run(world, s, dive, 1.0f);
    CHECK(down.position.y < s.position.y - 1.0f);

    CharacterInput up;
    up.jump = true;
    const auto rose = run(world, down, up, 0.7f);
    CHECK(rose.position.y > down.position.y + 0.8f);
}

TEST_CASE("Swimming is slower than walking, and a bank just above the surface can be climbed")
{
    Pool pool(4);
    const auto world = pool.world();
    CharacterState s;
    s.position = {0.5f, 2.6f, 0.5f};
    s = run(world, s, {}, 2.0f);
    REQUIRE(s.swimming());
    CharacterInput fwd;
    fwd.move = {0.0f, 1.0f}; // yaw 0: north (-Z)
    const auto moved = run(world, s, fwd, 1.0f);
    const float dist = s.position.z - moved.position.z;
    CHECK(dist > 1.6f);
    CHECK(dist < 2.6f); // swim speed 2.5 m/s, after a little acceleration

    // Keep swimming north into the stone bank at z = -10 (top at y = 4, surface at 3.875).
    fwd.jump = true;
    CharacterState out = s;
    for (int i = 0; i < 8 * 60 && out.position.z > -10.6f; ++i) stepCharacter(out, fwd, kDt, world);
    CHECK(out.position.z < -10.5f);
    CHECK(out.position.y >= 4.0f);
    CHECK_FALSE(out.swimming());
}

TEST_CASE("Wading through shallow water is slower than walking on land")
{
    Pool pool(1); // 0.875 m of water: wading, not swimming
    const auto world = pool.world();
    CharacterState s;
    s.position = {0.5f, 0.0f, 0.5f};
    s = run(world, s, {}, 0.2f);
    CHECK_FALSE(s.swimming());
    CHECK(s.submerged > 0.4f);
    CharacterInput fwd;
    fwd.move = {0.0f, 1.0f};
    const auto moved = run(world, s, fwd, 1.0f);
    const float wade = s.position.z - moved.position.z;
    const CharacterParams p;
    CHECK(wade < p.walkSpeed * 0.75f);
    CHECK(wade > p.walkSpeed * 0.5f);
}
