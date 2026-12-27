#pragma once
// Client-side prediction with server reconciliation (docs/NETCODE.md).
//
// Every 60 Hz input command gets a sequence number, is applied locally right away (the player
// sees no latency) and is kept until the server acknowledges it. When a snapshot arrives with the
// authoritative state after command N, the predictor rewinds to that state and replays commands
// N+1.. on top. Any visible jump is hidden by a render offset that decays over ~100 ms; errors
// above `snapDistance` snap instead.
#include "bq/net/GameMessages.h"
#include "bq/sim/PlayerSim.h"

#include <deque>

namespace bq::sim
{

struct PredictionStats
{
    u64 commands = 0;
    u64 reconciliations = 0;
    u64 corrections = 0;   // reconciliations that moved the predicted position by > 1 cm
    u64 snaps = 0;         // errors above snapDistance
    float lastError = 0.0f, maxError = 0.0f;
};

class Predictor
{
public:
    float snapDistance = 2.0f;
    float smoothingSeconds = 0.1f;

    void reset(const CharacterState& s);
    // Apply a new local command; returns its sequence number.
    u32 addCommand(const net::InputCommand& cmd, const VoxelCollision& world, const CharacterParams& params, bool allowFly);
    // Authoritative state after command `ackSeq` (from a Snapshot).
    // `self` (v6) carries the server's dodge state at ackSeq; without it dodges replay from rest.
    void reconcile(const glm::vec3& position, const glm::vec3& velocity, u8 flags, u32 ackSeq, const VoxelCollision& world,
        const CharacterParams& params, bool allowFly, const net::SelfVitals* self = nullptr);
    // Server-owned limits (dead / stunned / rooted, stamina for dodging, exhaustion), applied to new and
    // replayed commands alike. The client sets them from the latest snapshot.
    MoveLimits limits;
    // Server-forced teleport: drop pending input up to `seq`.
    void correct(const glm::vec3& position, u32 seq);
    void decay(float dt);

    const CharacterState& state() const { return m_state; }
    glm::vec3 renderPosition() const { return m_state.position + m_offset; }
    u32 lastSeq() const { return m_nextSeq - 1; }
    u32 ackedSeq() const { return m_acked; }
    size_t pending() const { return m_history.size(); }
    // The newest `count` commands, for redundant sending.
    net::InputBatch batch(size_t count = net::kInputsRepeated) const;
    const PredictionStats& stats() const { return m_stats; }

private:
    struct Entry { u32 seq; net::InputCommand cmd; };
    CharacterState m_state;
    std::deque<Entry> m_history; // unacknowledged commands, oldest first
    u32 m_nextSeq = 1;
    u32 m_acked = 0;
    glm::vec3 m_offset{0.0f};
    PredictionStats m_stats;
};

} // namespace bq::sim
