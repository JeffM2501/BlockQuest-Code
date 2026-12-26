#include "bq/sim/PlayerSim.h"

#include <algorithm>
#include <cmath>

namespace bq::sim
{

CharacterParams scaledParams(const CharacterParams& base, float moveSpeed, float jumpPower)
{
    CharacterParams p = base;
    p.walkSpeed *= moveSpeed;
    p.sprintSpeed *= moveSpeed;
    p.jumpSpeed *= jumpPower;
    return p;
}

CharacterInput toCharacterInput(const net::InputCommand& cmd)
{
    CharacterInput in;
    in.move = {static_cast<float>(cmd.moveX) / 127.0f, static_cast<float>(cmd.moveY) / 127.0f};
    const float len = std::sqrt(in.move.x * in.move.x + in.move.y * in.move.y);
    if (len > 1.0f) in.move /= len;
    in.yaw = net::dequantizeYaw16(cmd.yaw);
    in.jump = cmd.buttons & net::kButtonJump;
    in.sprint = cmd.buttons & net::kButtonSprint;
    in.flyUp = cmd.buttons & net::kButtonFlyUp;
    in.flyDown = cmd.buttons & net::kButtonFlyDown;
    return in;
}

void applyCommand(CharacterState& state, const net::InputCommand& cmd, const VoxelCollision& world,
    const CharacterParams& params, bool allowFly, const MoveLimits& limits)
{
    const bool wantFly = allowFly && (cmd.buttons & net::kButtonFly);
    if (wantFly != state.flying)
    {
        state.flying = wantFly;
        state.velocity = glm::vec3(0.0f);
        state.dodgeSteps = 0;
    }
    CharacterInput in = toCharacterInput(cmd);
    CharacterParams p = params;
    if (limits.immobile)
    {
        in.move = glm::vec2(0.0f);
        in.jump = in.sprint = in.flyUp = in.flyDown = false;
        state.dodgeSteps = 0;
    }
    in.canClimb = limits.canClimb && !limits.immobile;
    if (!limits.canSprint && !state.flying) in.sprint = false; // flying fast costs no stamina
    if (cmd.buttons & net::kButtonBlock)
    {
        in.sprint = false;
        p.walkSpeed *= kBlockSpeedFactor;
    }
    if (state.dodgeCooldown > 0) --state.dodgeCooldown;
    // Dodge: starts on the ground, in the move direction (backwards with no direction held).
    if ((cmd.buttons & net::kButtonDodge) && state.dodgeSteps == 0 && state.dodgeCooldown == 0 && limits.canDodge && !limits.immobile &&
        state.onGround && !state.flying)
    {
        glm::vec3 wish = yawRight(in.yaw) * in.move.x + yawForward(in.yaw) * in.move.y;
        if (wish.x * wish.x + wish.z * wish.z < 1e-4f) wish = -yawForward(in.yaw);
        const float len = std::sqrt(wish.x * wish.x + wish.z * wish.z);
        // Quantised as the snapshot sends it (1/127), so a reconciling client replays the same dash.
        glm::vec2 d{std::round(wish.x / len * 127.0f) / 127.0f, std::round(wish.z / len * 127.0f) / 127.0f};
        const float dl = std::sqrt(d.x * d.x + d.y * d.y);
        state.dodgeDir = dl > 1e-3f ? d / dl : glm::vec2(0.0f, 1.0f);
        state.dodgeSteps = kDodgeSteps;
        state.dodgeCooldown = kDodgeCooldownSteps;
    }
    if (state.dodgeSteps > 0)
    {
        // Dash: drive straight along the dodge direction at a fixed speed, no jumping.
        --state.dodgeSteps;
        in.yaw = std::atan2(state.dodgeDir.x, -state.dodgeDir.y);
        in.move = {0.0f, 1.0f};
        in.jump = in.sprint = false;
        p.walkSpeed = kDodgeDistance / (static_cast<float>(kDodgeSteps) * kInputStep);
    }
    stepCharacter(state, in, kInputStep, world, p);
}

void PlayerSim::receive(const net::InputBatch& batch, double now)
{
    for (size_t i = 0; i < batch.cmds.size(); ++i)
    {
        const u32 seq = batch.firstSeq + static_cast<u32>(i);
        if (seq <= m_lastQueued)
        {
            ++m_stats.duplicates;
            continue;
        }
        if (m_lastQueued != 0 && seq > m_lastQueued + 1) m_stats.gaps += seq - m_lastQueued - 1;
        m_queue.push_back({seq, batch.cmds[i]});
        m_lastQueued = seq;
        m_lastInputTime = now;
    }
    while (m_queue.size() > 0 && m_queue.size() > 12 * 4)
    { // hard safety cap; config cap applied in tick
        m_queue.pop_front();
        ++m_stats.dropped;
    }
}

void PlayerSim::tick(const VoxelCollision& world, bool terrainReady, double now, const PlayerSimConfig& cfg)
{
    while (m_queue.size() > cfg.maxQueued)
    {
        m_queue.pop_front();
        ++m_stats.dropped;
    }
    if (!terrainReady) return; // hold the player until the server has their terrain

    // Real-time budget: on average one command per 1/60 s, however fast they arrive.
    m_budget = std::min(m_budget + cfg.tickSeconds / kInputStep, cfg.burstCommands);
    int applied = 0;
    while (!m_queue.empty() && m_budget >= 1.0f)
    {
        m_budget -= 1.0f;
        const Queued q = m_queue.front();
        m_queue.pop_front();
        const bool wasDodging = state.dodgeSteps > 0;
        applyCommand(state, q.cmd, world, cfg.params, cfg.allowFly, cfg.limits);
        if (!wasDodging && state.dodgeSteps == kDodgeSteps - 1) ++m_dodges;
        yaw = net::dequantizeYaw16(q.cmd.yaw);
        m_lastButtons = q.cmd.buttons;
        m_lastApplied = q.seq;
        ++applied;
        ++m_stats.applied;
    }

    // Silent client: keep gravity going so nobody hovers, at the input rate.
    if (applied == 0 && m_lastInputTime >= 0.0 && now - m_lastInputTime > cfg.idleAfterSeconds && !state.flying)
    {
        const int steps = std::clamp(static_cast<int>((now - std::max(m_lastIdleStep, m_lastInputTime)) / kInputStep), 0, 6);
        for (int i = 0; i < steps; ++i) stepCharacter(state, CharacterInput{.yaw = yaw}, kInputStep, world, cfg.params);
        if (steps > 0) m_lastIdleStep = now;
        m_stats.idleSteps += static_cast<u64>(steps);
    }
}

void PlayerSim::release()
{
    m_queue.clear();
    m_lastButtons = 0;
}

void PlayerSim::resetInputs(u32 upToSeq)
{
    while (!m_queue.empty() && m_queue.front().seq <= upToSeq) m_queue.pop_front();
    m_lastApplied = std::max(m_lastApplied, upToSeq);
    m_lastQueued = std::max(m_lastQueued, upToSeq);
}

} // namespace bq::sim
