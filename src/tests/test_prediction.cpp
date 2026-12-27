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

namespace
{

// Hilly test terrain: flat floor plus a ramp staircase and a partial step, so prediction is
// exercised on the shapes that matter.
struct Terrain
{
    test::GridSampler grid;
    Terrain()
    {
        for (i32 x = -40; x <= 80; ++x)
            for (i32 z = -40; z <= 40; ++z) grid.set(x, -1, z, Voxel::make(1));
        for (i32 i = 0; i < 4; ++i)
            for (i32 z = -40; z <= 40; ++z)
            {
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
struct Link
{ // one-way network link with latency, jitter and loss
    std::deque<std::pair<double, T>> inFlight;
    std::mt19937 rng{42};
    double latency = 0.05, jitter = 0.015, loss = 0.1;
    void send(const T& v, double now)
    {
        std::uniform_real_distribution<double> u(0.0, 1.0);
        if (u(rng) < loss) return;
        inFlight.push_back({now + latency + u(rng) * jitter, v});
    }
    template <class Fn>
    void deliver(double now, Fn&& fn, bool inOrder)
    {
        std::stable_sort(inFlight.begin(), inFlight.end(), [](const auto& a, const auto& b)
        {
            return a.first < b.first;
        });
        double newest = -1e9;
        while (!inFlight.empty() && inFlight.front().first <= now)
        {
            auto v = inFlight.front();
            inFlight.pop_front();
            if (inOrder && v.first < newest) continue;
            newest = v.first;
            fn(v.second);
        }
    }
};

net::InputCommand inputAt(double t)
{
    net::InputCommand c;
    c.moveY = 127;
    // Mostly east, with some weaving and a jump now and then.
    c.yaw = net::quantizeYaw16(1.5707963f + 0.5f * static_cast<float>(std::sin(t * 0.7)));
    if (std::fmod(t, 3.0) < 0.05) c.buttons |= net::kButtonJump;
    if (t > 4.0) c.buttons |= net::kButtonSprint;
    return c;
}

} // namespace

TEST_CASE("Prediction matches the authoritative server under latency, jitter and loss")
{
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
    while (now < inputSeconds + 1.0)
    {
        if (now >= nextCmd)
        {
            nextCmd += kInputStep;
            if (now < inputSeconds)
            {
                client.addCommand(inputAt(now), world, params, false);
                if (++sinceSend >= net::kInputsPerSend)
                {
                    up.send(client.batch(), now);
                    sinceSend = 0;
                }
            }
            else if (client.pending() > 0)
            {
                up.send(client.batch(), now); // keep re-sending the tail until acknowledged
            }
        }
        up.deliver(now, [&](const net::InputBatch& b)
        { server.receive(b, now); }, false);
        if (now >= nextTick)
        {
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
        down.deliver(now, [&](const net::Snapshot& s)
        {
            client.reconcile(s.selfPosition, s.selfVelocity, s.selfFlags, s.lastInputSeq, world, params, false);
            maxSeen = std::max(maxSeen, client.stats().lastError); }, true);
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

TEST_CASE("Dodge and block predict exactly like the server (Stage 4)")
{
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

    // East with weaving; a dodge every 2 s (one command, sideways or back), blocking from 5 to 6.5 s.
    auto input = [](double t, int i)
    {
        net::InputCommand c = inputAt(t);
        if (i % 120 == 60)
        {
            c.buttons |= net::kButtonDodge;
            if ((i / 120) % 2) c.moveY = 0; // no direction: backwards
            else c.moveX = 127;
        }
        if (t > 5.0 && t < 6.5) c.buttons |= net::kButtonBlock;
        return c;
    };

    Link<net::InputBatch> up;
    Link<net::Snapshot> down;
    double now = 0.0, nextTick = 0.0, nextCmd = 0.0;
    u32 tick = 0, sinceSend = 0;
    int cmdIndex = 0;
    const double inputSeconds = 8.0;
    while (now < inputSeconds + 1.0)
    {
        if (now >= nextCmd)
        {
            nextCmd += kInputStep;
            if (now < inputSeconds)
            {
                client.addCommand(input(now, cmdIndex++), world, params, false);
                if (++sinceSend >= net::kInputsPerSend)
                {
                    up.send(client.batch(), now);
                    sinceSend = 0;
                }
            }
            else if (client.pending() > 0)
            {
                up.send(client.batch(), now);
            }
        }
        up.deliver(now, [&](const net::InputBatch& b)
        { server.receive(b, now); }, false);
        if (now >= nextTick)
        {
            nextTick += 0.05;
            server.tick(world, true, now, cfg);
            net::Snapshot s;
            s.serverTick = tick++;
            s.lastInputSeq = server.lastAppliedSeq();
            s.selfPosition = server.state.position;
            s.selfVelocity = server.state.velocity;
            s.selfFlags = static_cast<u8>((server.state.onGround ? net::kEntityOnGround : 0) | (server.state.flying ? net::kEntityFlying : 0));
            s.self.dodgeSteps = server.state.dodgeSteps;
            s.self.dodgeCooldown = server.state.dodgeCooldown;
            s.self.dodgeDirX = static_cast<i8>(std::lround(server.state.dodgeDir.x * 127.0f));
            s.self.dodgeDirZ = static_cast<i8>(std::lround(server.state.dodgeDir.y * 127.0f));
            down.send(s, now);
        }
        down.deliver(now, [&](const net::Snapshot& s)
        { client.reconcile(s.selfPosition, s.selfVelocity, s.selfFlags, s.lastInputSeq, world, params, false, &s.self); }, true);
        client.decay(0.004f);
        now += 0.004;
    }
    MESSAGE("dodges ", server.dodgesStarted(), ", corrections ", client.stats().corrections, " of ", client.stats().reconciliations);
    CHECK(server.dodgesStarted() >= 3);
    CHECK(glm::length(client.state().position - server.state.position) < 0.01f);
    CHECK(client.stats().snaps == 0);
    CHECK(client.stats().corrections <= client.stats().reconciliations / 20);
}

TEST_CASE("Dodge moves 4.5 m, respects its cooldown and stamina; block halves speed; immobile stays put")
{
    Terrain terrain;
    VoxelCollision world(terrain.grid, nullptr);
    const CharacterParams params;
    CharacterState s;
    s.position = {0.5f, 0.0f, 0.5f};
    for (int i = 0; i < 10; ++i) applyCommand(s, {}, world, params, false); // settle
    REQUIRE(s.onGround);
    const glm::vec3 p0 = s.position;
    net::InputCommand dodge;
    dodge.yaw = net::quantizeYaw16(0.0f); // facing -z; no move key: dodge backwards (+z)
    dodge.buttons = net::kButtonDodge;
    applyCommand(s, dodge, world, params, false);
    for (int i = 0; i < kDodgeSteps + 5; ++i) applyCommand(s, {}, world, params, false);
    CHECK((s.position.z - p0.z) == doctest::Approx(kDodgeDistance).epsilon(0.02));
    CHECK(std::abs(s.position.x - p0.x) < 0.01f);
    // Cooldown: an immediate second dodge is ignored...
    const glm::vec3 p1 = s.position;
    applyCommand(s, dodge, world, params, false);
    applyCommand(s, {}, world, params, false);
    CHECK(glm::length(s.position - p1) < 0.01f);
    // ...and so is one without stamina.
    for (int i = 0; i < kDodgeCooldownSteps; ++i) applyCommand(s, {}, world, params, false);
    MoveLimits tired;
    tired.canDodge = false;
    applyCommand(s, dodge, world, params, false, tired);
    CHECK(s.dodgeSteps == 0);

    // Blocking walks at half speed.
    net::InputCommand walk;
    walk.moveY = 127;
    walk.yaw = net::quantizeYaw16(1.5707963f); // east
    CharacterState a = s, b = s;
    net::InputCommand blockWalk = walk;
    blockWalk.buttons = net::kButtonBlock | net::kButtonSprint;
    for (int i = 0; i < 60; ++i)
    {
        applyCommand(a, walk, world, params, false);
        applyCommand(b, blockWalk, world, params, false);
    }
    CHECK((b.position.x - s.position.x) == doctest::Approx((a.position.x - s.position.x) * kBlockSpeedFactor).epsilon(0.05));

    // Exhausted (no sprinting) still flies fast: flying costs no stamina. On foot it walks.
    MoveLimits exhausted;
    exhausted.canSprint = false;
    net::InputCommand sprintWalk = walk, sprintFly = walk;
    sprintWalk.buttons = net::kButtonSprint;
    sprintFly.buttons = net::kButtonSprint | net::kButtonFly;
    CharacterState fly = s, flyTired = s, foot = s, footTired = s;
    for (int i = 0; i < 30; ++i)
    {
        applyCommand(fly, sprintFly, world, params, true);
        applyCommand(flyTired, sprintFly, world, params, true, exhausted);
        applyCommand(foot, walk, world, params, false);
        applyCommand(footTired, sprintWalk, world, params, false, exhausted);
    }
    CHECK(flyTired.flying);
    CHECK(flyTired.position.x == doctest::Approx(fly.position.x));
    CHECK(flyTired.position.x - s.position.x > 2.0f * (foot.position.x - s.position.x));
    CHECK(footTired.position.x == doctest::Approx(foot.position.x));

    // Immobile (dead / stunned / rooted): no walking, jumping or dodging.
    MoveLimits stuck;
    stuck.immobile = true;
    CharacterState c = s;
    net::InputCommand all = walk;
    all.buttons = net::kButtonJump | net::kButtonDodge;
    for (int i = 0; i < 30; ++i) applyCommand(c, all, world, params, false, stuck);
    CHECK(glm::length(c.position - s.position) < 0.01f);
}

TEST_CASE("A server correction converges and smoothing hides small errors")
{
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

TEST_CASE("Remote entities interpolate between snapshots and hold through gaps")
{
    EntityInterpolator in;
    in.setTickRate(20);
    in.spawn({7, net::EntityKind::Player, "bob", 0xFF0000FF, {0, 0, 0}, 0.0f}, 0.0);
    for (u32 tick = 0; tick <= 20; ++tick)
    {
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

namespace
{

struct FeelResult
{
    u64 gaps = 0;
    u32 corrections = 0, snaps = 0;
    int ticks = 0, still = 0; // server ticks while walking, and those in which the player didn't move
    double inputAge = 0.0;    // seconds from a key to the server tick that used it, on average
};

// A player walking for 20 s over a line with 100 ms of delay each way, some jitter and 2% loss.
FeelResult walkOverLine(u32 perSend, size_t repeated, double phase, u32 seed)
{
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
    up.rng.seed(seed);
    down.rng.seed(seed + 1);
    up.latency = down.latency = 0.1;
    up.jitter = down.jitter = 0.01;
    up.loss = down.loss = 0.02;
    std::vector<double> madeAt{0.0}; // by sequence number
    double nextTick = 0.0, nextCmd = phase, ages = 0.0;
    u32 tick = 0, sinceSend = 0, applied = 0;
    FeelResult out;
    for (double now = 0.0; now < 20.0; now += 0.002)
    {
        if (now >= nextCmd)
        {
            nextCmd += kInputStep;
            net::InputCommand c;
            c.moveY = 127;
            c.yaw = net::quantizeYaw16(static_cast<float>(now)); // walks a circle, turning all the time
            client.addCommand(c, world, params, false);
            madeAt.push_back(now);
            if (++sinceSend >= perSend)
            {
                up.send(client.batch(repeated), now);
                sinceSend = 0;
            }
        }
        up.deliver(now, [&](const net::InputBatch& b)
        { server.receive(b, now); }, false);
        if (now >= nextTick)
        {
            nextTick += 0.05;
            const glm::vec3 before = server.state.position;
            server.tick(world, true, now, cfg);
            if (now > 1.0)
            {
                ++out.ticks;
                if (glm::length(server.state.position - before) < 1e-4f) ++out.still;
            }
            while (applied < server.lastAppliedSeq()) ages += now - madeAt[++applied];
            net::Snapshot s;
            s.serverTick = tick++;
            s.lastInputSeq = server.lastAppliedSeq();
            s.selfPosition = server.state.position;
            s.selfVelocity = server.state.velocity;
            s.selfFlags = static_cast<u8>(server.state.onGround ? net::kEntityOnGround : 0);
            down.send(s, now);
        }
        down.deliver(now, [&](const net::Snapshot& s)
        { client.reconcile(s.selfPosition, s.selfVelocity, s.selfFlags, s.lastInputSeq, world, params, false); }, true);
        client.decay(0.002f);
    }
    out.gaps = server.stats().gaps;
    out.corrections = static_cast<u32>(client.stats().corrections);
    out.snaps = static_cast<u32>(client.stats().snaps);
    out.inputAge = ages / std::max(1u, applied);
    return out;
}

} // namespace

TEST_CASE("Sending input 20 times a second feels like 30 at 100 ms of delay and 2% loss (Stage 17 milestone 8)")
{
    // Every phase between the client's sends and the server's ticks, since they never line up alike.
    FeelResult before, after;
    constexpr int kPhases = 8;
    auto add = [](FeelResult& sum, const FeelResult& r)
    {
        sum.gaps += r.gaps;
        sum.corrections += r.corrections;
        sum.snaps += r.snaps;
        sum.ticks += r.ticks;
        sum.still += r.still;
        sum.inputAge += r.inputAge / kPhases;
    };
    for (int i = 0; i < kPhases; ++i)
    {
        const double phase = 0.05 * i / kPhases;
        add(before, walkOverLine(2, 6, phase, 100u + static_cast<u32>(i)));
        add(after, walkOverLine(net::kInputsPerSend, net::kInputsRepeated, phase, 100u + static_cast<u32>(i)));
    }
    for (const auto& [name, r] : {std::pair{std::string("30 a second"), before}, std::pair{std::string("20 a second"), after}})
        MESSAGE(name, ": input used after ", r.inputAge * 1000.0, " ms, ", r.corrections, " corrections, ", r.gaps, " lost commands, still in ",
            r.still, " of ", r.ticks, " ticks");
    CHECK(after.gaps == 0);
    CHECK(after.corrections == 0);
    CHECK(after.snaps == 0);
    CHECK(after.inputAge < before.inputAge + 0.020);
    CHECK(after.still <= after.ticks / 20); // others see it walk evenly
}
