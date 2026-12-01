#include <doctest.h>

#include "TestWorld.h"

#include "bq/physics/VoxelCollision.h"
#include "bq/sim/PlayerSim.h"

using namespace bq;
using namespace bq::sim;

namespace {

struct FlatWorld {
    test::GridSampler grid;
    FlatWorld() {
        for (i32 x = -80; x <= 80; ++x)
            for (i32 z = -80; z <= 80; ++z) grid.set(x, -1, z, Voxel::make(1));
    }
};

net::InputCommand forward(u8 buttons = 0) {
    net::InputCommand c;
    c.moveY = 127;
    c.yaw = net::quantizeYaw16(1.5707963f); // east
    c.buttons = buttons;
    return c;
}

// Feed `perTick` commands per 50 ms tick for `seconds`, return the distance walked.
float run(PlayerSim& p, const VoxelCollision& world, int perTick, float seconds, const PlayerSimConfig& cfg) {
    const float x0 = p.state.position.x;
    u32 seq = p.lastAppliedSeq() + 1;
    double now = 0.0;
    for (int t = 0; t < static_cast<int>(seconds * 20.0f); ++t, now += 0.05) {
        net::InputBatch b;
        b.firstSeq = seq;
        for (int i = 0; i < perTick && i < 8; ++i) b.cmds.push_back(forward());
        seq += static_cast<u32>(b.cmds.size());
        p.receive(b, now);
        p.tick(world, true, now, cfg);
    }
    return p.state.position.x - x0;
}

} // namespace

TEST_CASE("Server applies input at real-time speed however fast it arrives") {
    FlatWorld w;
    VoxelCollision world(w.grid, nullptr);
    PlayerSimConfig cfg;

    PlayerSim honest;
    honest.state.position = {0.5f, 0.0f, 0.5f};
    const float h = run(honest, world, 3, 4.0f, cfg); // 60 Hz client
    CHECK(h == doctest::Approx(4.0f * cfg.params.walkSpeed).epsilon(0.05));

    PlayerSim cheater;
    cheater.state.position = {0.5f, 0.0f, 0.5f};
    const float c = run(cheater, world, 8, 4.0f, cfg); // floods 160 commands/s
    CHECK(c <= h * 1.05f + 0.2f);                       // no faster than real time
    CHECK(cheater.stats().dropped > 0);
}

TEST_CASE("Redundant input copies are applied once, gaps are counted") {
    FlatWorld w;
    VoxelCollision world(w.grid, nullptr);
    PlayerSim p;
    p.state.position = {0.5f, 0.0f, 0.5f};
    net::InputBatch a{1, {forward(), forward(), forward()}};
    net::InputBatch b{2, {forward(), forward(), forward(), forward()}}; // 2,3 repeat; 4,5 new
    p.receive(a, 0.0);
    p.receive(b, 0.01);
    CHECK(p.stats().duplicates == 2);
    CHECK(p.queued() == 5);
    net::InputBatch c{9, {forward()}}; // 6..8 lost
    p.receive(c, 0.02);
    CHECK(p.stats().gaps == 3);
    PlayerSimConfig cfg;
    for (int i = 0; i < 4; ++i) p.tick(world, true, 0.05 * i, cfg);
    CHECK(p.lastAppliedSeq() == 9);
}

TEST_CASE("Fly is only honoured when the server allows it") {
    FlatWorld w;
    VoxelCollision world(w.grid, nullptr);
    for (bool allow : {false, true}) {
        PlayerSim p;
        p.state.position = {0.5f, 0.0f, 0.5f};
        PlayerSimConfig cfg;
        cfg.allowFly = allow;
        net::InputBatch b{1, {forward(net::kButtonFly | net::kButtonFlyUp), forward(net::kButtonFly | net::kButtonFlyUp),
                              forward(net::kButtonFly | net::kButtonFlyUp)}};
        p.receive(b, 0.0);
        p.tick(world, true, 0.0, cfg);
        CHECK(p.state.flying == allow);
        if (allow) CHECK(p.state.position.y > 0.5f);
        else CHECK(p.state.position.y == doctest::Approx(0.0f).epsilon(0.01));
    }
}

TEST_CASE("Players are held while the server has no terrain for them") {
    FlatWorld w;
    VoxelCollision world(w.grid, nullptr);
    PlayerSim p;
    p.state.position = {0.5f, 10.0f, 0.5f};
    PlayerSimConfig cfg;
    p.receive({1, {forward(), forward(), forward()}}, 0.0);
    for (int i = 0; i < 10; ++i) p.tick(world, false, 0.05 * i, cfg);
    CHECK(p.state.position == glm::vec3(0.5f, 10.0f, 0.5f));
    p.tick(world, true, 0.6, cfg);
    CHECK(p.state.position.y < 10.0f); // falls once terrain is there
}

TEST_CASE("A silent client still falls (no hovering)") {
    FlatWorld w;
    VoxelCollision world(w.grid, nullptr);
    PlayerSim p;
    p.state.position = {0.5f, 8.0f, 0.5f};
    PlayerSimConfig cfg;
    p.receive({1, {net::InputCommand{}}}, 0.0);
    for (int i = 0; i < 40; ++i) p.tick(world, true, 0.05 * i, cfg);
    CHECK(p.state.position.y == doctest::Approx(0.0f).epsilon(0.01));
    CHECK(p.stats().idleSteps > 0);
}
