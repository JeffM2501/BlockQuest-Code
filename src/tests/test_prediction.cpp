#include <doctest.h>

#include "TestWorld.h"

#include "bq/sim/Interpolation.h"
#include "bq/sim/PlayerSim.h"
#include "bq/sim/Prediction.h"

#include <glm/geometric.hpp>

#include <deque>
#include <random>

using namespace bq;
using namespace bq::sim;

namespace {

// Hilly test terrain: flat floor plus a ramp staircase and a partial step, so prediction is
// exercised on the shapes that matter.
struct Terrain {
    test::GridSampler grid;
    Terrain() {
        for (i32 x = -40; x <= 80; ++x)
            for (i32 z = -40; z <= 40; ++z) grid.set(x, -1, z, Voxel::make(1));
        for (i32 i = 0; i < 4; ++i)
            for (i32 z = -40; z <= 40; ++z) {
                for (i32 y = 0; y < i; ++y) grid.set(10 + i, y, z, Voxel::make(1));
                grid.set(10 + i, i, z, Voxel::make(1, VoxelShape::Ramp, HeightLevel::Full, Orientation::East));
            }
        for (i32 x = 14; x <= 80; ++x)
            for (i32 z = -40; z <= 40; ++z)
                for (i32 y = 0; y < 4; ++y) grid.set(x, y, z, Voxel::make(1));
        for (i32 z = -40; z <= 40; ++z) grid.set(30, 4, z, Voxel::make(1, VoxelShape::Partial, HeightLevel::Half));
    }
};

template <class T>
struct Link { // one-way network link with latency, jitter and loss
    std::deque<std::pair<double, T>> inFlight;
    std::mt19937 rng{42};
    double latency = 0.05, jitter = 0.015, loss = 0.1;
    void send(const T& v, double now) {
        std::uniform_real_distribution<double> u(0.0, 1.0);
        if (u(rng) < loss) return;
        inFlight.push_back({now + latency + u(rng) * jitter, v});
    }
    template <class Fn> void deliver(double now, Fn&& fn, bool inOrder) {
        std::stable_sort(inFlight.begin(), inFlight.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        double newest = -1e9;
        while (!inFlight.empty() && inFlight.front().first <= now) {
            auto v = inFlight.front();
            inFlight.pop_front();
            if (inOrder && v.first < newest) continue;
            newest = v.first;
            fn(v.second);
        }
    }
};

net::InputCommand inputAt(double t) {
    net::InputCommand c;
    c.moveY = 127;
    // Mostly east, with some weaving and a jump now and then.
    c.yaw = net::quantizeYaw16(1.5707963f + 0.5f * static_cast<float>(std::sin(t * 0.7)));
    if (std::fmod(t, 3.0) < 0.05) c.buttons |= net::kButtonJump;
    if (t > 4.0) c.buttons |= net::kButtonSprint;
    return c;
}

} // namespace

TEST_CASE("Prediction matches the authoritative server under latency, jitter and loss") {
    Terrain terrain;
    VoxelCollision world(terrain.grid, nullptr);
    const CharacterParams params;
    PlayerSimConfig cfg;

    CharacterState start;
    start.position = {0.5f, 0.0f, 0.5f};
    PlayerSim server;
    server.state = start;
    Predictor client;
    client.reset(start);

    Link<net::InputBatch> up;
    Link<net::Snapshot> down;
    double now = 0.0, nextTick = 0.0, nextCmd = 0.0;
    u32 tick = 0, sinceSend = 0;
    float maxSeen = 0.0f;
    const double inputSeconds = 8.0;
    while (now < inputSeconds + 1.0) {
        if (now >= nextCmd) {
            nextCmd += kInputStep;
            if (now < inputSeconds) {
                client.addCommand(inputAt(now), world, params, false);
                if (++sinceSend >= 2) {
                    up.send(client.batch(6), now);
                    sinceSend = 0;
                }
            } else if (client.pending() > 0) {
                up.send(client.batch(6), now); // keep re-sending the tail until acknowledged
            }
        }
        up.deliver(now, [&](const net::InputBatch& b) { server.receive(b, now); }, false);
        if (now >= nextTick) {
            nextTick += 0.05;
            server.tick(world, true, now, cfg);
            net::Snapshot s;
            s.serverTick = tick++;
            s.lastInputSeq = server.lastAppliedSeq();
            s.selfPosition = server.state.position;
            s.selfVelocity = server.state.velocity;
            s.selfFlags = static_cast<u8>((server.state.onGround ? net::kEntityOnGround : 0) | (server.state.flying ? net::kEntityFlying : 0));
            down.send(s, now);
        }
        down.deliver(now, [&](const net::Snapshot& s) {
            client.reconcile(s.selfPosition, s.selfVelocity, s.selfFlags, s.lastInputSeq, world, params, false);
            maxSeen = std::max(maxSeen, client.stats().lastError);
        }, true);
        client.decay(0.004f);
        now += 0.004;
    }
    MESSAGE("reconciliations ", client.stats().reconciliations, ", corrections ", client.stats().corrections, ", max error ", maxSeen,
            " m, server gaps ", server.stats().gaps, ", walked to x = ", server.state.position.x);
    CHECK(server.state.position.x > 30.0f);                // really climbed the ramps and the partial step
    CHECK(server.stats().gaps == 0);                       // redundancy covered 10% loss
    CHECK(client.pending() == 0);                          // everything acknowledged
    CHECK(glm::length(client.state().position - server.state.position) < 0.01f);
    CHECK(client.stats().snaps == 0);
    CHECK(client.stats().corrections <= client.stats().reconciliations / 20); // rare
}

TEST_CASE("A server correction converges and smoothing hides small errors") {
    Terrain terrain;
    VoxelCollision world(terrain.grid, nullptr);
    Predictor p;
    CharacterState s;
    s.position = {0.5f, 0.0f, 0.5f};
    p.reset(s);
    for (int i = 0; i < 10; ++i) p.addCommand(inputAt(0.0), world, {}, false);
    // Server says we're 0.3 m elsewhere after command 5: rendered position stays continuous.
    const glm::vec3 before = p.renderPosition();
    p.reconcile({1.0f, 0.0f, 0.8f}, glm::vec3(0.0f), net::kEntityOnGround, 5, world, {}, false);
    CHECK(glm::length(p.renderPosition() - before) < 1e-4f);
    for (int i = 0; i < 60; ++i) p.decay(1.0f / 60.0f);
    CHECK(glm::length(p.renderPosition() - p.state().position) < 0.001f);
    // Large error snaps.
    p.reconcile({20.0f, 0.0f, 0.5f}, glm::vec3(0.0f), net::kEntityOnGround, 10, world, {}, false);
    CHECK(p.stats().snaps == 1);
    CHECK(p.renderPosition() == p.state().position);
}

TEST_CASE("Remote entities interpolate between snapshots and hold through gaps") {
    EntityInterpolator in;
    in.setTickRate(20);
    in.spawn({7, net::EntityKind::Player, "bob", 0xFF0000FF, {0, 0, 0}, 0.0f}, 0.0);
    for (u32 tick = 0; tick <= 20; ++tick) {
        net::Snapshot s;
        s.serverTick = tick;
        s.entities.push_back({7, {static_cast<float>(tick), 0.0f, 0.0f}, 0.0f, 0});
        in.applySnapshot(s, tick * 0.05);
    }
    // Render time = server time - 100 ms: at local 1.0 s we should see x ~= 18 (tick 18).
    in.update(1.0);
    CHECK(in.entities().at(7).current.position.x == doctest::Approx(18.0f).epsilon(0.05));
    in.update(1.025);
    CHECK(in.entities().at(7).current.position.x == doctest::Approx(18.5f).epsilon(0.05)); // between samples

    // No updates for 2 s (stood still), then it moves: it must start moving at the new time.
    net::Snapshot late;
    late.serverTick = 60;
    late.entities.push_back({7, {30.0f, 0.0f, 0.0f}, 0.0f, 0});
    in.applySnapshot(late, 3.0);
    in.update(2.9 + 0.1 - 0.06); // render time 2.94 s: just before the movement resumed
    CHECK(in.entities().at(7).current.position.x == doctest::Approx(20.0f).epsilon(0.05));
}
