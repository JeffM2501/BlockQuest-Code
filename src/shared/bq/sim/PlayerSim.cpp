#include "bq/sim/PlayerSim.h"

#include <algorithm>
#include <cmath>

namespace bq::sim {

CharacterParams scaledParams(const CharacterParams& base, float moveSpeed, float jumpPower) {
    CharacterParams p = base;
    p.walkSpeed *= moveSpeed;
    p.sprintSpeed *= moveSpeed;
    p.jumpSpeed *= jumpPower;
    return p;
}


CharacterInput toCharacterInput(const net::InputCommand& cmd) {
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
                  const CharacterParams& params, bool allowFly) {
    const bool wantFly = allowFly && (cmd.buttons & net::kButtonFly);
    if (wantFly != state.flying) {
        state.flying = wantFly;
        state.velocity = glm::vec3(0.0f);
    }
    stepCharacter(state, toCharacterInput(cmd), kInputStep, world, params);
}

void PlayerSim::receive(const net::InputBatch& batch, double now) {
    for (size_t i = 0; i < batch.cmds.size(); ++i) {
        const u32 seq = batch.firstSeq + static_cast<u32>(i);
        if (seq <= m_lastQueued) {
            ++m_stats.duplicates;
            continue;
        }
        if (m_lastQueued != 0 && seq > m_lastQueued + 1) m_stats.gaps += seq - m_lastQueued - 1;
        m_queue.push_back({seq, batch.cmds[i]});
        m_lastQueued = seq;
        m_lastInputTime = now;
    }
    while (m_queue.size() > 0 && m_queue.size() > 12 * 4) { // hard safety cap; config cap applied in tick
        m_queue.pop_front();
        ++m_stats.dropped;
    }
}

void PlayerSim::tick(const VoxelCollision& world, bool terrainReady, double now, const PlayerSimConfig& cfg) {
    while (m_queue.size() > cfg.maxQueued) {
        m_queue.pop_front();
        ++m_stats.dropped;
    }
    if (!terrainReady) return; // hold the player until the server has their terrain

    // Real-time budget: on average one command per 1/60 s, however fast they arrive.
    m_budget = std::min(m_budget + cfg.tickSeconds / kInputStep, cfg.burstCommands);
    int applied = 0;
    while (!m_queue.empty() && m_budget >= 1.0f) {
        m_budget -= 1.0f;
        const Queued q = m_queue.front();
        m_queue.pop_front();
        applyCommand(state, q.cmd, world, cfg.params, cfg.allowFly);
        yaw = net::dequantizeYaw16(q.cmd.yaw);
        m_lastButtons = q.cmd.buttons;
        m_lastApplied = q.seq;
        ++applied;
        ++m_stats.applied;
    }

    // Silent client: keep gravity going so nobody hovers, at the input rate.
    if (applied == 0 && m_lastInputTime >= 0.0 && now - m_lastInputTime > cfg.idleAfterSeconds && !state.flying) {
        const int steps = std::clamp(static_cast<int>((now - std::max(m_lastIdleStep, m_lastInputTime)) / kInputStep), 0, 6);
        for (int i = 0; i < steps; ++i) stepCharacter(state, CharacterInput{.yaw = yaw}, kInputStep, world, cfg.params);
        if (steps > 0) m_lastIdleStep = now;
        m_stats.idleSteps += static_cast<u64>(steps);
    }
}

void PlayerSim::resetInputs(u32 upToSeq) {
    while (!m_queue.empty() && m_queue.front().seq <= upToSeq) m_queue.pop_front();
    m_lastApplied = std::max(m_lastApplied, upToSeq);
    m_lastQueued = std::max(m_lastQueued, upToSeq);
}

} // namespace bq::sim
