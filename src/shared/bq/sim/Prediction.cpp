#include "bq/sim/Prediction.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace bq::sim
{

void Predictor::reset(const CharacterState& s)
{
    m_state = s;
    m_history.clear();
    m_offset = glm::vec3(0.0f);
}

u32 Predictor::addCommand(const net::InputCommand& cmd, const VoxelCollision& world, const CharacterParams& params, bool allowFly)
{
    const u32 seq = m_nextSeq++;
    m_history.push_back({seq, cmd});
    // Keep at most ~2 s of unacknowledged input (a stalled connection must not grow forever).
    while (m_history.size() > 120) m_history.pop_front();
    applyCommand(m_state, cmd, world, params, allowFly, limits);
    ++m_stats.commands;
    return seq;
}

void Predictor::reconcile(const glm::vec3& position, const glm::vec3& velocity, u8 flags, u32 ackSeq, const VoxelCollision& world,
    const CharacterParams& params, bool allowFly, const net::SelfVitals* self)
{
    if (ackSeq < m_acked) return; // older than what we already applied (shouldn't happen: sequenced)
    m_acked = ackSeq;
    while (!m_history.empty() && m_history.front().seq <= ackSeq) m_history.pop_front();

    CharacterState s;
    s.position = position;
    s.velocity = velocity;
    s.onGround = flags & net::kEntityOnGround;
    s.flying = flags & net::kEntityFlying;
    s.climbing = flags & net::kEntityClimbing;
    s.climbDir = static_cast<u8>((flags & net::kEntityClimbDirMask) >> net::kEntityClimbDirShift);
    s.jumpLock = flags & net::kEntityJumpLock;
    s.climbAuto = s.climbing && (flags & net::kEntityAutoClimb);
    if (self)
    {
        s.dodgeSteps = self->dodgeSteps;
        s.dodgeCooldown = self->dodgeCooldown;
        s.dodgeDir = {static_cast<float>(self->dodgeDirX) / 127.0f, static_cast<float>(self->dodgeDirZ) / 127.0f};
        const float len = std::sqrt(s.dodgeDir.x * s.dodgeDir.x + s.dodgeDir.y * s.dodgeDir.y);
        if (len > 1e-3f) s.dodgeDir /= len;
    }
    for (const auto& e : m_history) applyCommand(s, e.cmd, world, params, allowFly, limits);

    const glm::vec3 before = m_state.position + m_offset;
    const float error = glm::length(s.position - m_state.position);
    ++m_stats.reconciliations;
    m_stats.lastError = error;
    m_stats.maxError = std::max(m_stats.maxError, error);
    if (error > 0.01f) ++m_stats.corrections;
    m_state = s;
    if (error > snapDistance)
    {
        ++m_stats.snaps;
        m_offset = glm::vec3(0.0f);
    }
    else
    {
        m_offset = before - m_state.position; // keep the rendered position continuous, then decay
    }
}

void Predictor::correct(const glm::vec3& position, u32 seq)
{
    m_state.position = position;
    m_state.velocity = glm::vec3(0.0f);
    m_offset = glm::vec3(0.0f);
    while (!m_history.empty() && m_history.front().seq <= seq) m_history.pop_front();
    ++m_stats.snaps;
}

void Predictor::decay(float dt)
{
    const float k = smoothingSeconds > 0.0f ? std::exp(-dt / (smoothingSeconds * 0.5f)) : 0.0f;
    m_offset *= k;
    if (glm::length(m_offset) < 0.001f) m_offset = glm::vec3(0.0f);
}

net::InputBatch Predictor::batch(size_t count) const
{
    net::InputBatch b;
    const size_t n = std::min(count, m_history.size());
    if (n == 0) return b;
    const size_t start = m_history.size() - n;
    b.firstSeq = m_history[start].seq;
    for (size_t i = start; i < m_history.size(); ++i) b.cmds.push_back(m_history[i].cmd);
    return b;
}

} // namespace bq::sim
