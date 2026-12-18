// Climbing and movement stamina (docs/CLIMBING.md): grabbing climbable walls, moving on them,
// pulling up over the top, letting go; prediction of climbs; sprint / climb stamina costs and
// exhaustion; the content that changes them; the v11 network bits; the climb animation role.
#include <doctest.h>

#include "TestWorld.h"

#include "bq/combat/Combat.h"
#include "bq/game/GameContent.h"
#include "bq/model/AvatarAnim.h"
#include "bq/net/GameMessages.h"
#include "bq/net/Protocol.h"
#include "bq/physics/CharacterController.h"
#include "bq/physics/VoxelCollision.h"
#include "bq/sim/PlayerSim.h"
#include "bq/sim/Prediction.h"
#include "bq/vfs/AssetSystem.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <deque>
#include <utility>

using namespace bq;

namespace
{

constexpr float kDt = 1.0f / 60.0f;

const char* kClimbBlocks = R"({"blocks":[
  {"id":0,"name":"air","solid":false,"render":"none"},
  {"id":1,"name":"stone","climbable":true},
  {"id":2,"name":"planks"}]})";

// A floor (top at y = 0), a 3-block stone wall north of the origin (cells z = -3, x = -3..3,
// y = 0..2: its face at z = -2, its top at y = 3) and a 4-block planks wall to the east (cells
// x = 6, z = -3..3: its face at x = 6).
struct Cliff
{
    BlockRegistry blocks{parseBlockDefs(kClimbBlocks).items};
    test::GridSampler grid;
    Cliff()
    {
        for (i32 x = -10; x <= 10; ++x)
            for (i32 z = -10; z <= 10; ++z) grid.set(x, -1, z, Voxel::make(1));
        for (i32 x = -3; x <= 3; ++x)
            for (i32 y = 0; y <= 2; ++y) grid.set(x, y, -3, Voxel::make(1));
        for (i32 z = -3; z <= 3; ++z)
            for (i32 y = 0; y <= 3; ++y) grid.set(6, y, z, Voxel::make(2));
    }
    VoxelCollision world() const { return VoxelCollision(grid, &blocks); }
};

CharacterState atStoneWall()
{
    CharacterState s;
    s.position = {0.5f, 0.0f, -1.7f}; // body front at z = -2.0: touching the stone face
    s.onGround = true;
    return s;
}

CharacterInput climbInput(float fwd = 0.0f, float side = 0.0f)
{
    CharacterInput in;
    in.yaw = 0.0f; // facing north (-Z), at the stone wall
    in.move = {side, fwd};
    in.jump = true;
    in.canClimb = true;
    return in;
}

CharacterState run(const VoxelCollision& world, CharacterState s, const CharacterInput& in, float seconds)
{
    for (int i = 0; i < static_cast<int>(seconds / kDt + 0.5f); ++i) stepCharacter(s, in, kDt, world);
    return s;
}

} // namespace

TEST_CASE("Holding jump at a climbable wall grabs it; planks, no stamina or flying just jump")
{
    Cliff cliff;
    const auto world = cliff.world();
    CHECK(cliff.blocks.climbable(1));
    CHECK_FALSE(cliff.blocks.climbable(2));
    CHECK_FALSE(cliff.blocks.climbable(0));

    CharacterState s = run(world, atStoneWall(), climbInput(), kDt);
    CHECK(s.climbing);
    CHECK(s.climbDir == 3); // -Z
    CHECK(s.position.y == doctest::Approx(0.0f));

    // Looking away from the wall (more than 60 degrees off) doesn't grab it.
    CharacterInput away = climbInput();
    away.yaw = 1.3f;
    CHECK_FALSE(run(world, atStoneWall(), away, kDt).climbing);

    CharacterState tired = atStoneWall();
    CharacterInput noStamina = climbInput();
    noStamina.canClimb = false;
    tired = run(world, tired, noStamina, kDt);
    CHECK_FALSE(tired.climbing);
    CHECK(tired.velocity.y > 0.0f); // an ordinary jump

    CharacterState planks;
    planks.position = {5.7f, 0.0f, 0.5f};
    planks.onGround = true;
    CharacterInput east = climbInput();
    east.yaw = 1.5707963f;
    planks = run(world, planks, east, kDt);
    CHECK_FALSE(planks.climbing);
    CHECK(planks.velocity.y > 0.0f);

    CharacterState flying = atStoneWall();
    flying.flying = true;
    CHECK_FALSE(run(world, flying, climbInput(), kDt).climbing);
}

TEST_CASE("On the wall: W climbs at climbUpSpeed, still hangs, A/D slide along it, S climbs down to the ground")
{
    Cliff cliff;
    const auto world = cliff.world();
    const CharacterParams p;

    CharacterState s = run(world, atStoneWall(), climbInput(), kDt);
    REQUIRE(s.climbing);
    s = run(world, s, climbInput(0.5f), 1.0f); // half speed up for 1 s
    CHECK(s.climbing);
    CHECK(s.climbMoving);
    CHECK(s.position.y == doctest::Approx(p.climbUpSpeed * 0.5f).epsilon(0.05));
    CHECK(s.position.z == doctest::Approx(-1.7f).epsilon(0.01)); // still against the face

    const float hangY = s.position.y;
    s = run(world, s, climbInput(), 2.0f);
    CHECK(s.climbing);
    CHECK_FALSE(s.climbMoving);
    CHECK(s.position.y == doctest::Approx(hangY));

    const float x0 = s.position.x;
    s = run(world, s, climbInput(0.0f, 1.0f), 1.0f); // right, toward +X when facing north
    CHECK(s.climbing);
    CHECK(s.position.x - x0 == doctest::Approx(p.climbSideSpeed).epsilon(0.05));
    CHECK(s.position.y == doctest::Approx(hangY));

    s = run(world, s, climbInput(-1.0f), 1.0f);
    CHECK_FALSE(s.climbing); // and doesn't grab again while jump stays held
    CHECK(s.onGround);
    CHECK(s.position.y == doctest::Approx(0.0f));
}

TEST_CASE("Climbing past the top pulls the player up onto the ledge")
{
    Cliff cliff;
    const auto world = cliff.world();
    CharacterState s = run(world, atStoneWall(), climbInput(), kDt);
    REQUIRE(s.climbing);
    int steps = 0;
    for (; s.climbing && steps < 180; ++steps) stepCharacter(s, climbInput(1.0f), kDt, world);
    CHECK(steps / 60.0f == doctest::Approx(1.95f / CharacterParams{}.climbUpSpeed).epsilon(0.1)); // pulled up at 1.9 m
    CHECK_FALSE(s.climbing);
    CHECK(s.onGround);
    CHECK(s.position.y == doctest::Approx(3.0f)); // standing on the wall top
    CHECK(s.position.z < -2.0f);                   // over the wall, not beside it
    CHECK(s.jumpLock);
    // Still holding jump: no hop off the top until it's released.
    s = run(world, s, climbInput(), 0.5f);
    CHECK(s.onGround);
    CHECK(s.position.y == doctest::Approx(3.0f));
    CharacterInput hop;
    s = run(world, s, hop, kDt);
    CHECK_FALSE(s.jumpLock);
    hop.jump = true;
    s = run(world, s, hop, kDt);
    CHECK(s.velocity.y > 0.0f);
}

TEST_CASE("Letting go: releasing jump, the drop key, losing stamina or moving off the wall's edge all fall")
{
    Cliff cliff;
    const auto world = cliff.world();
    auto upHigh = [&]
    {
        CharacterState s = run(world, atStoneWall(), climbInput(), kDt);
        return run(world, s, climbInput(1.0f), 0.6f); // about 1.2 m up
    };

    CharacterInput release = climbInput();
    release.jump = false;
    CharacterState a = run(world, upHigh(), release, kDt);
    CHECK_FALSE(a.climbing);
    a = run(world, a, release, 1.0f);
    CHECK(a.onGround);
    CHECK(a.position.y == doctest::Approx(0.0f));

    CharacterInput drop = climbInput();
    drop.flyDown = true;
    CHECK_FALSE(run(world, upHigh(), drop, kDt).climbing);

    CharacterInput spent = climbInput(1.0f);
    spent.canClimb = false;
    CharacterState c = upHigh();
    const float y = c.position.y;
    c = run(world, c, spent, 3 * kDt);
    CHECK_FALSE(c.climbing);
    CHECK(c.position.y < y); // falling, not climbing on
    CHECK(c.climbCooldown > 0);

    // Sliding onto a non-climbable planks continuation of the wall lets go and falls.
    Cliff planksEdge;
    for (i32 py = 0; py <= 2; ++py) planksEdge.grid.set(4, py, -3, Voxel::make(2));
    const auto planksWorld = planksEdge.world();
    CharacterState d = run(planksWorld, upHigh(), climbInput(0.0f, 1.0f), 3.0f);
    CHECK_FALSE(d.climbing);
}

TEST_CASE("Sidestepping around outside corners wraps cleanly all the way around a climbable pillar")
{
    BlockRegistry blocks{parseBlockDefs(kClimbBlocks).items};
    test::GridSampler grid;
    for (i32 x = -6; x <= 6; ++x)
        for (i32 z = -6; z <= 6; ++z) grid.set(x, -1, z, Voxel::make(1));
    // 2x2 stone pillar at x = 0..1, z = -2..-1, height 5 (y = 0..4).
    for (i32 x = 0; x <= 1; ++x)
        for (i32 z = -2; z <= -1; ++z)
            for (i32 y = 0; y <= 4; ++y) grid.set(x, y, z, Voxel::make(1));
    const VoxelCollision world(grid, &blocks);

    // Sidestep right (+D) around all 4 faces: -Z (3) -> -X (1) -> +Z (2) -> +X (0) -> -Z (3).
    {
        CharacterState s;
        s.position = {1.0f, 1.5f, 0.3f}; // south face, facing -Z
        s = run(world, s, climbInput(), kDt);
        REQUIRE(s.climbing);
        REQUIRE(s.climbDir == 3);
        u8 seenMask = 0;
        const u8 expectedOrder[4] = {3, 1, 2, 0};
        int orderIdx = 0;
        for (int i = 0; i < 600; ++i)
        {
            stepCharacter(s, climbInput(0.0f, 1.0f), kDt, world);
            REQUIRE(s.climbing);
            seenMask |= static_cast<u8>(1u << s.climbDir);
            if (s.climbDir != expectedOrder[orderIdx])
            {
                orderIdx = (orderIdx + 1) % 4;
                CHECK(s.climbDir == expectedOrder[orderIdx]);
            }
        }
        CHECK(seenMask == 0x0Fu); // visited all 4 faces without falling
        CHECK(s.position.y == doctest::Approx(1.5f));
    }

    // Sidestep left (-A) around all 4 faces: -Z (3) -> +X (0) -> +Z (2) -> -X (1) -> -Z (3).
    {
        CharacterState s;
        s.position = {1.0f, 1.5f, 0.3f};
        s = run(world, s, climbInput(), kDt);
        REQUIRE(s.climbing);
        REQUIRE(s.climbDir == 3);
        u8 seenMask = 0;
        const u8 expectedOrder[4] = {3, 0, 2, 1};
        int orderIdx = 0;
        for (int i = 0; i < 600; ++i)
        {
            stepCharacter(s, climbInput(0.0f, -1.0f), kDt, world);
            REQUIRE(s.climbing);
            seenMask |= static_cast<u8>(1u << s.climbDir);
            if (s.climbDir != expectedOrder[orderIdx])
            {
                orderIdx = (orderIdx + 1) % 4;
                CHECK(s.climbDir == expectedOrder[orderIdx]);
            }
        }
        CHECK(seenMask == 0x0Fu);
        CHECK(s.position.y == doctest::Approx(1.5f));
    }
}

TEST_CASE("Sidestepping into inside corners turns onto an adjacent climbable wall, but not onto planks")
{
    BlockRegistry blocks{parseBlockDefs(kClimbBlocks).items};
    test::GridSampler grid;
    for (i32 x = -6; x <= 6; ++x)
        for (i32 z = -6; z <= 6; ++z) grid.set(x, -1, z, Voxel::make(1));
    // North stone wall at z = -3 (x = -3..3), east stone wall at x = 3 (z = -3..3),
    // and west planks wall at x = -3 (z = -3..3).
    for (i32 x = -3; x <= 3; ++x)
        for (i32 y = 0; y <= 4; ++y) grid.set(x, y, -3, Voxel::make(1));
    for (i32 z = -3; z <= 3; ++z)
        for (i32 y = 0; y <= 4; ++y)
        {
            grid.set(3, y, z, Voxel::make(1));  // east: climbable stone
            grid.set(-3, y, z, Voxel::make(2)); // west: non-climbable planks
        }
    const VoxelCollision world(grid, &blocks);

    // Sidestep right into the east stone inside corner: turns from -Z (3) to +X (0) and continues +Z.
    {
        CharacterState s;
        s.position = {1.5f, 1.5f, -1.7f};
        s = run(world, s, climbInput(), kDt);
        REQUIRE(s.climbing);
        REQUIRE(s.climbDir == 3);
        s = run(world, s, climbInput(0.0f, 1.0f), 2.5f);
        CHECK(s.climbing);
        CHECK(s.climbDir == 0); // now on the +X east wall
        CHECK(s.position.z > -0.5f); // continued sidestepping south along the east wall
    }

    // Sidestep left into the west planks inside corner: stays on -Z (3), does not grab planks.
    {
        CharacterState s;
        s.position = {-0.5f, 1.5f, -1.7f};
        s = run(world, s, climbInput(), kDt);
        REQUIRE(s.climbing);
        REQUIRE(s.climbDir == 3);
        s = run(world, s, climbInput(0.0f, -1.0f), 2.0f);
        CHECK(s.climbing);
        CHECK(s.climbDir == 3);
    }
}

TEST_CASE("Climbing animations: directional climb clips and corner transitions are selected from the humanoid set")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    model::ModelLibrary lib(assets.vfs);
    const model::Model* m = lib.model("humanoid");
    const model::ClipSet* cs = lib.clips("humanoid");
    REQUIRE(m);
    REQUIRE(cs);
    for (const char* name : {"climb_idle_loop", "climb_up_loop", "climb_down_loop", "climb_left_loop", "climb_right_loop",
             "climb_corner_in_l", "climb_corner_in_r", "climb_corner_out_l", "climb_corner_out_r"})
        CHECK_MESSAGE(cs->find(name), name);

    model::AvatarAnimator a;
    a.setModel(m, cs);

    model::AvatarInput in;
    in.climbing = true;
    a.update(0.016f, in);
    CHECK(a.animator().baseClip() == cs->find("climb_idle_loop"));

    in.climbUp = 2.0f;
    in.climbSpeed = 2.0f;
    a.update(0.016f, in);
    CHECK(a.animator().baseClip() == cs->find("climb_up_loop"));

    in.climbUp = -2.0f;
    a.update(0.016f, in);
    CHECK(a.animator().baseClip() == cs->find("climb_down_loop"));

    in.climbUp = 0.0f;
    in.climbSide = 1.5f;
    in.climbSpeed = 1.5f;
    a.update(0.016f, in);
    CHECK(a.animator().baseClip() == cs->find("climb_right_loop"));

    in.climbSide = -1.5f;
    a.update(0.016f, in);
    CHECK(a.animator().baseClip() == cs->find("climb_left_loop"));

    a.climbCorner(true, true);
    a.update(0.016f, in);
    CHECK(a.animator().baseClip() == cs->find("climb_corner_out_r"));

    // After the corner clip finishes, returns to the directional loop clip.
    for (int i = 0; i < 30; ++i) a.update(0.016f, in);
    CHECK(a.animator().baseClip() == cs->find("climb_left_loop"));

    a.climbCorner(false, false);
    a.update(0.016f, in);
    CHECK(a.animator().baseClip() == cs->find("climb_corner_in_l"));
}

TEST_CASE("Prediction replays climbs exactly, including a drop when exhaustion arrives mid-climb")
{
    Cliff cliff;
    const auto world = cliff.world();
    const CharacterParams params;
    sim::PlayerSimConfig cfg;

    CharacterState start = atStoneWall();
    sim::PlayerSim server;
    server.state = start;
    sim::Predictor client;
    client.reset(start);

    // Grab and climb for 0.8 s; the server exhausts the player at 0.6 s; keep holding up until 2 s.
    auto input = [](double t)
    {
        net::InputCommand c;
        c.yaw = net::quantizeYaw16(0.0f);
        if (t < 2.0)
        {
            c.buttons = net::kButtonJump;
            c.moveY = 127;
        }
        return c;
    };
    struct Snap
    {
        net::Snapshot s;
        bool exhausted;
    };
    std::deque<std::pair<double, net::InputBatch>> up;
    std::deque<std::pair<double, Snap>> down;
    constexpr double kLatency = 0.06;
    double now = 0.0, nextTick = 0.0, nextCmd = 0.0;
    bool sawClimb = false;
    while (now < 3.0)
    {
        if (now >= nextCmd)
        {
            nextCmd += sim::kInputStep;
            client.addCommand(input(now), world, params, false);
            up.push_back({now + kLatency, client.batch(6)});
        }
        while (!up.empty() && up.front().first <= now)
        {
            server.receive(up.front().second, now);
            up.pop_front();
        }
        if (now >= nextTick)
        {
            nextTick += 0.05;
            cfg.limits.canClimb = cfg.limits.canSprint = now < 0.6;
            server.tick(world, true, now, cfg);
            sawClimb |= server.state.climbing;
            Snap snap;
            snap.s.lastInputSeq = server.lastAppliedSeq();
            snap.s.selfPosition = server.state.position;
            snap.s.selfVelocity = server.state.velocity;
            u8 f = server.state.onGround ? net::kEntityOnGround : 0;
            if (server.state.climbing) f |= net::kEntityClimbing | static_cast<u8>(server.state.climbDir << net::kEntityClimbDirShift);
            if (server.state.jumpLock) f |= net::kEntityJumpLock;
            snap.s.selfFlags = f;
            snap.exhausted = !cfg.limits.canClimb;
            down.push_back({now + kLatency, snap});
        }
        while (!down.empty() && down.front().first <= now)
        {
            const Snap& snap = down.front().second;
            client.limits.canClimb = client.limits.canSprint = !snap.exhausted;
            client.reconcile(snap.s.selfPosition, snap.s.selfVelocity, snap.s.selfFlags, snap.s.lastInputSeq, world, params, false, &snap.s.self);
            down.pop_front();
        }
        client.decay(0.004f);
        now += 0.004;
    }
    CHECK(sawClimb);
    CHECK_FALSE(server.state.climbing);
    CHECK(server.state.onGround);
    CHECK(server.state.position.y == doctest::Approx(0.0f)); // dropped back down, didn't reach the top
    CHECK(glm::length(client.state().position - server.state.position) < 0.01f);
    CHECK(client.stats().snaps == 0);
}

TEST_CASE("Movement stamina: sprint, climb and hang costs, the cost stats, exhaustion and recovery")
{
    const MoveStaminaRates rates; // 6 / 12 / 6 per second, recover at 20 %
    StatMap stats{{"stamina_regen", 12.0}, {"max_stamina", 100.0}};
    constexpr double dt = 0.05;
    auto spend = [&](MoveEffort e, double seconds, const StatMap& st, Vitals v = {}, bool exhausted = false)
    {
        for (int i = 0; i < static_cast<int>(seconds / dt + 0.5); ++i)
        {
            exhausted = payMoveStamina(v, exhausted, e, st, rates, dt);
            regenerate(v, st, dt, true);
        }
        return std::pair{v, exhausted};
    };
    CHECK(spend(MoveEffort::Sprint, 1.0, stats).first.stamina == doctest::Approx(94.0));
    CHECK(spend(MoveEffort::Climb, 1.0, stats).first.stamina == doctest::Approx(88.0));
    CHECK(spend(MoveEffort::Hang, 1.0, stats).first.stamina == doctest::Approx(94.0));
    CHECK(spend(MoveEffort::None, 1.0, stats).first.stamina == doctest::Approx(100.0));

    StatMap cheap = stats;
    cheap["climb_cost"] = 0.5;
    cheap["sprint_cost"] = 0.75;
    CHECK(spend(MoveEffort::Climb, 1.0, cheap).first.stamina == doctest::Approx(94.0));
    CHECK(spend(MoveEffort::Sprint, 2.0, cheap).first.stamina == doctest::Approx(91.0));

    // 5 stamina left: a climb runs out in well under a second and exhausts.
    Vitals low;
    low.stamina = 5.0;
    auto [after, exhausted] = spend(MoveEffort::Climb, 1.0, stats, low);
    CHECK(exhausted);
    // Resting regenerates 12 a second: still exhausted below 20, recovered from 20 on.
    auto [rested, still] = spend(MoveEffort::None, 1.0, stats, after, exhausted);
    CHECK(still);
    auto [recovered, done] = spend(MoveEffort::None, 1.0, stats, rested, still);
    CHECK(recovered.stamina >= 20.0);
    CHECK_FALSE(done);

    Vitals dead;
    dead.health = 0.0;
    CHECK_FALSE(payMoveStamina(dead, true, MoveEffort::Climb, stats, rates, dt));
}

TEST_CASE("Climbing data: block flags, game.json stamina, and the gear, spells and classes that change it")
{
    CHECK_FALSE(parseBlockDefs(R"({"blocks":[{"id":0,"name":"air","solid":false,"render":"none"},
        {"id":1,"name":"vine","solid":false,"render":"cross","climbable":true}]})")
            .ok());
    auto cfg = parseGameConfig(R"({"stamina":{"sprint_per_second":4,"climb_per_second":10,"hang_per_second":3,"recover_fraction":0.3}})");
    REQUIRE(cfg);
    CHECK(cfg->stamina.sprintPerSecond == doctest::Approx(4.0));
    CHECK(cfg->stamina.climbPerSecond == doctest::Approx(10.0));
    CHECK(cfg->stamina.hangPerSecond == doctest::Approx(3.0));
    CHECK(cfg->stamina.recoverFraction == doctest::Approx(0.3));
    CHECK_FALSE(parseGameConfig(R"({"stamina":{"climb_per_second":-1}})"));
    CHECK_FALSE(parseGameConfig(R"({"stamina":{"recover_fraction":1.5}})"));
    CHECK(GameConfig{}.playerStats.at("climb_cost") == 1.0);
    CHECK(GameConfig{}.playerStats.at("sprint_cost") == 1.0);

    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    const auto& reg = content->blockRegistry;
    for (const char* name : {"stone", "dirt", "cobblestone", "log", "slate", "sandstone"}) CHECK_MESSAGE(reg.climbable(*reg.find(name)), name);
    for (const char* name : {"wood_planks", "stone_bricks", "sand", "leaves", "water"}) CHECK_FALSE_MESSAGE(reg.climbable(*reg.find(name)), name);
    CHECK(content->config.stamina.climbPerSecond == doctest::Approx(12.0));

    const auto& items = content->items;
    for (const char* a : {"enduring", "tireless", "climbers", "fleet"}) CHECK_MESSAGE(items.affix(a), a);

    const auto& db = content->combat;
    auto has = [&](const char* starter, const char* spec, int level, const char* id)
    {
        for (const AbilityDef* a : db.knownAbilities(starter, spec, level))
            if (a->id == id) return true;
        return false;
    };
    CHECK(has("healer", "", 6, "second_wind"));
    CHECK(has("healer", "healer_nature", 16, "sure_grip"));
    CHECK(has("fighter", "", 8, "endurance"));
    CHECK(db.classStats("fighter", "fighter_discipline", 10).at("sprint_cost") == doctest::Approx(-0.2));
    CHECK(db.classStats("healer", "healer_nature", 10).at("climb_cost") == doctest::Approx(-0.25));

    // Sure Grip halves climb_cost; Endurance raises max_stamina and cuts sprint_cost.
    StatMap s{{"climb_cost", 1.0}, {"sprint_cost", 1.0}, {"max_stamina", 100.0}};
    StatusSet st;
    REQUIRE(st.apply(*db.status("sure_grip"), 0, 0.0, 1));
    REQUIRE(st.apply(*db.status("endurance"), 0, 0.0, 1));
    st.modify(s);
    CHECK(s.at("climb_cost") == doctest::Approx(0.5));
    CHECK(s.at("sprint_cost") == doctest::Approx(0.7));
    CHECK(s.at("max_stamina") == doctest::Approx(130.0));
}

TEST_CASE("Protocol v11: the climbing and exhausted bits ride in the snapshot; the climb clip is chosen")
{
    CHECK(net::kProtocolVersion >= 11);
    net::Snapshot s;
    s.selfFlags = net::kEntityOnGround | net::kEntityClimbing | static_cast<u8>(2 << net::kEntityClimbDirShift);
    s.self.state = net::kStateExhausted;
    net::EntityUpdate e;
    e.id = 7;
    e.flags = net::kEntityClimbing | static_cast<u8>(3 << net::kEntityClimbDirShift);
    s.entities.push_back(e);
    auto back = net::decodeSnapshot(net::encode(s));
    REQUIRE(back);
    CHECK(back->selfFlags == s.selfFlags);
    CHECK(((back->selfFlags & net::kEntityClimbDirMask) >> net::kEntityClimbDirShift) == 2);
    CHECK(back->self.state == net::kStateExhausted);
    REQUIRE(back->entities.size() == 1);
    CHECK(back->entities[0].flags == e.flags);

    for (u8 d = 0; d < 4; ++d)
    {
        const glm::vec3 f = yawForward(climbDirYaw(d)), n = climbDirVector(d);
        CHECK(glm::length(f - n) < 1e-4f);
    }

    model::AvatarInput in;
    in.climbing = true;
    in.speed = 3.0f;
    in.airborne = true;
    CHECK(model::chooseBase(in).role == model::ClipRole::Climb);
    CHECK(model::chooseBase(in).speed == doctest::Approx(0.0f)); // hanging still holds the pose
    in.climbSpeed = 2.0f;
    CHECK(model::chooseBase(in).speed == doctest::Approx(1.0f));
    in.state = net::kStateDead;
    CHECK(model::chooseBase(in).role == model::ClipRole::Death);
    CHECK(model::clipRoleName(model::ClipRole::Climb) == "climb");
}

namespace
{

// A floor (top at y = 0) and, north of the origin, a deep block of `height` cells of `material`
// (cells x = -3..3, z = -10..-3: its face at z = -2), optionally with a ceiling cell over the
// start at y = `ceiling`.
struct LowWall
{
    BlockRegistry blocks{parseBlockDefs(kClimbBlocks).items};
    test::GridSampler grid;
    LowWall(int height, u16 material = 1, int ceiling = -100)
    {
        for (i32 x = -10; x <= 10; ++x)
            for (i32 z = -10; z <= 10; ++z) grid.set(x, -1, z, Voxel::make(1));
        for (i32 x = -3; x <= 3; ++x)
            for (i32 z = -10; z <= -3; ++z)
                for (i32 y = 0; y < height; ++y) grid.set(x, y, z, Voxel::make(material));
        if (ceiling > -100)
            for (i32 x = -1; x <= 1; ++x)
                for (i32 z = -2; z <= 0; ++z) grid.set(x, ceiling, z, Voxel::make(1));
    }
    VoxelCollision world() const { return VoxelCollision(grid, &blocks); }
};

CharacterState nearLowWall()
{
    CharacterState s;
    s.position = {0.5f, 0.0f, -1.2f}; // half a metre short of the face
    s.onGround = true;
    return s;
}

CharacterInput walkNorth(bool canClimb = true)
{
    CharacterInput in;
    in.yaw = 0.0f;
    in.move = {0.0f, 1.0f};
    in.canClimb = canClimb;
    return in;
}

} // namespace

TEST_CASE("Auto-climb: walking into a one or two block wall climbs it and pulls up on top, climbable or not")
{
    for (const auto& [height, material] : {std::pair{1, u16{1}}, std::pair{2, u16{1}}, std::pair{1, u16{2}}, std::pair{2, u16{2}}})
    {
        CAPTURE(height);
        CAPTURE(material); // 2 = planks: can't be grabbed with jump, but a low wall still auto-climbs
        LowWall wall(height, material);
        const auto world = wall.world();
        CharacterState s = nearLowWall();
        bool sawAuto = false, sawMoving = false;
        int steps = 0;
        for (; steps < 120 && s.position.y < static_cast<float>(height) - 1e-3f; ++steps)
        {
            stepCharacter(s, walkNorth(), kDt, world);
            sawAuto |= s.climbing && s.climbAuto;
            sawMoving |= s.climbMoving; // pays climbing stamina
        }
        CHECK(sawAuto);
        CHECK(sawMoving);
        CHECK(s.position.y == doctest::Approx(static_cast<float>(height)));
        CHECK_FALSE(s.climbing);
        CHECK_FALSE(s.climbAuto);
        // Quick: a two block wall takes about half a second from first touching it.
        CHECK(steps * kDt < 0.15f + static_cast<float>(height) * 0.35f);
        s = run(world, s, walkNorth(), 0.5f);
        CHECK(s.onGround);
        CHECK(s.position.y == doctest::Approx(static_cast<float>(height)));
        CHECK(s.position.z < -3.0f); // walked on along the top
    }
}

TEST_CASE("Auto-climb: not up three blocks, without stamina, under a low ceiling, or when jumping")
{
    auto blockedAt = [](const LowWall& wall, CharacterInput in)
    {
        const auto world = wall.world();
        CharacterState s = nearLowWall();
        bool climbed = false;
        for (int i = 0; i < 90; ++i)
        {
            stepCharacter(s, in, kDt, world);
            climbed |= s.climbAuto;
        }
        CHECK_FALSE(climbed);
        return s;
    };
    {
        const CharacterState s = blockedAt(LowWall(3), walkNorth());
        CHECK(s.position.y == doctest::Approx(0.0f));
        CHECK(s.position.z < -1.6f); // stopped at the face
    }
    CHECK(blockedAt(LowWall(3, 2), walkNorth()).position.y == doctest::Approx(0.0f));  // planks, three high
    CHECK(blockedAt(LowWall(2), walkNorth(false)).position.y == doctest::Approx(0.0f)); // exhausted / creatures
    CHECK(blockedAt(LowWall(1, 1, 2), walkNorth()).position.y == doctest::Approx(0.0f)); // no room to rise
    // Walking past it, more than 60 degrees off its face, doesn't climb it.
    CharacterInput along = walkNorth();
    along.move = {1.0f, 0.3f};
    blockedAt(LowWall(1), along);
    // Holding jump at the wall is the ordinary grab, not an auto-climb.
    CharacterInput jump = walkNorth();
    jump.jump = true;
    blockedAt(LowWall(2), jump);
}

TEST_CASE("Auto-climb: letting go of forward drops off; pressing jump turns it into an ordinary climb")
{
    LowWall wall(2);
    const auto world = wall.world();
    CharacterState s = nearLowWall();
    for (int i = 0; i < 60 && !(s.climbAuto && s.position.y > 0.3f); ++i) stepCharacter(s, walkNorth(), kDt, world);
    REQUIRE(s.climbAuto);
    const CharacterState mid = s;

    CharacterInput idle;
    idle.canClimb = true;
    s = run(world, s, idle, 0.5f);
    CHECK_FALSE(s.climbing);
    CHECK_FALSE(s.climbAuto);
    CHECK(s.onGround);
    CHECK(s.position.y == doctest::Approx(0.0f));

    CharacterInput hang = idle;
    hang.jump = true;
    s = run(world, mid, hang, 0.25f);
    CHECK(s.climbing);
    CHECK_FALSE(s.climbAuto);
    CHECK(s.position.y == doctest::Approx(mid.position.y)); // hanging: no auto rise any more
}

TEST_CASE("Protocol v13: prediction replays an auto-climb exactly from the kEntityAutoClimb bit")
{
    CHECK(net::kProtocolVersion >= 13);
    LowWall wall(2);
    const auto world = wall.world();
    const CharacterParams params;
    sim::PlayerSimConfig cfg;
    const CharacterState start = nearLowWall();
    sim::PlayerSim server;
    server.state = start;
    sim::Predictor client;
    client.reset(start);

    std::deque<std::pair<double, net::InputBatch>> up;
    std::deque<std::pair<double, net::Snapshot>> down;
    constexpr double kLatency = 0.06;
    double now = 0.0, nextTick = 0.0, nextCmd = 0.0;
    bool sawAuto = false;
    while (now < 2.0)
    {
        if (now >= nextCmd)
        {
            nextCmd += sim::kInputStep;
            net::InputCommand c;
            c.yaw = net::quantizeYaw16(0.0f);
            c.moveY = now < 1.2 ? 127 : 0;
            client.addCommand(c, world, params, false);
            up.push_back({now + kLatency, client.batch(6)});
        }
        while (!up.empty() && up.front().first <= now)
        {
            server.receive(up.front().second, now);
            up.pop_front();
        }
        if (now >= nextTick)
        {
            nextTick += 0.05;
            server.tick(world, true, now, cfg);
            sawAuto |= server.state.climbAuto;
            net::Snapshot snap;
            snap.lastInputSeq = server.lastAppliedSeq();
            snap.selfPosition = server.state.position;
            snap.selfVelocity = server.state.velocity;
            u8 f = server.state.onGround ? net::kEntityOnGround : 0;
            if (server.state.climbing) f |= net::kEntityClimbing | static_cast<u8>(server.state.climbDir << net::kEntityClimbDirShift);
            if (server.state.jumpLock) f |= net::kEntityJumpLock;
            if (server.state.climbAuto) f |= net::kEntityAutoClimb;
            snap.selfFlags = f;
            auto back = net::decodeSnapshot(net::encode(snap));
            REQUIRE(back);
            down.push_back({now + kLatency, *back});
        }
        while (!down.empty() && down.front().first <= now)
        {
            const net::Snapshot& snap = down.front().second;
            client.reconcile(snap.selfPosition, snap.selfVelocity, snap.selfFlags, snap.lastInputSeq, world, params, false, &snap.self);
            down.pop_front();
        }
        client.decay(0.004f);
        now += 0.004;
    }
    CHECK(sawAuto);
    CHECK(server.state.position.y == doctest::Approx(2.0f));
    CHECK(glm::length(client.state().position - server.state.position) < 0.01f);
    CHECK(client.stats().snaps == 0);
}

TEST_CASE("Auto-climb: running along a town rampart of non-climbable bricks climbs its one and two block steps")
{
    // A rampart like the town wall parts (assets/stamps/towns/wall_*): 3 cells wide (x = -1..1),
    // running north, solid bricks up to a walkway whose top rises 1 then 2 blocks, with merlons on
    // the outer rows every other cell. Bricks (planks here) aren't climbable.
    BlockRegistry blocks{parseBlockDefs(kClimbBlocks).items};
    test::GridSampler grid;
    auto walkwayTop = [](i32 z)
    { return z > -6 ? 7 : z > -12 ? 8 :
                                    10; };
    for (i32 z = -20; z <= 2; ++z)
    {
        const i32 top = walkwayTop(z);
        for (i32 x = -1; x <= 1; ++x)
            for (i32 y = 0; y < top; ++y) grid.set(x, y, z, Voxel::make(2));
        if (z % 2 == 0)
        {
            grid.set(-1, top, z, Voxel::make(2));
            grid.set(1, top, z, Voxel::make(2));
        }
    }
    const VoxelCollision world(grid, &blocks);
    CharacterState s;
    s.position = {0.5f, 7.0f, 0.5f};
    s.onGround = true;
    CharacterInput run = walkNorth();
    run.sprint = true;
    float highest = s.position.y;
    for (int i = 0; i < 240 && s.position.z > -18.0f; ++i)
    {
        stepCharacter(s, run, kDt, world);
        highest = std::max(highest, s.position.y);
    }
    CHECK(s.position.z <= -18.0f); // never stuck
    CHECK(s.onGround);
    CHECK(s.position.y == doctest::Approx(10.0f));
    CHECK(highest == doctest::Approx(10.0f));
}
