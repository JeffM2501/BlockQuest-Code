#pragma once
// Server-side simulation of one player: queued input commands -> stepCharacter.
//
// Clients send 60 Hz input commands (with redundancy) in batches; the server applies them in
// sequence order at its own tick. Validation:
//   - duplicates (redundant copies) are ignored by sequence number;
//   - commands are applied against a real-time budget (60 per second, with a small burst
//     allowance for jitter) and the queue is capped, so sending inputs faster than real time
//     (speed hacking) cannot move a player faster;
//   - move vectors are clamped to length 1 and fly is honoured only when the server allows it;
//   - while the player's terrain isn't loaded on the server, the player is held in place.
// If a client goes silent (no input for `idleAfterSeconds`) the server keeps simulating gravity
// with empty input, so stalled players don't hover.
#include "bq/net/GameMessages.h"
#include "bq/physics/CharacterController.h"

#include <deque>

namespace bq::sim
{

inline constexpr float kInputStep = 1.0f / 60.0f;

// Stage 4: what the player may do this step (from server-owned combat state).
struct MoveLimits
{
    bool immobile = false; // dead, stunned or rooted: no movement or jumping (turning is fine)
    bool canDodge = true;  // enough stamina for a dodge
    bool canSprint = true; // not exhausted (docs/CLIMBING.md)
    bool canClimb = true;  // not exhausted: may grab or keep holding a wall
};
inline constexpr u8 kDodgeSteps = 15;          // 0.25 s
inline constexpr u8 kDodgeCooldownSteps = 40;  // 0.67 s between dodges
inline constexpr float kDodgeDistance = 4.5f;  // metres
inline constexpr float kBlockSpeedFactor = 0.5f;

struct PlayerSimConfig
{
    float tickSeconds = 0.05f;    // server tick length; earns tickSeconds / kInputStep commands
    float burstCommands = 6.0f;   // max saved-up budget (absorbs network jitter)
    size_t maxQueued = 12;        // ~200 ms of input
    bool allowFly = false;
    double idleAfterSeconds = 0.25;
    CharacterParams params;
    MoveLimits limits; // Stage 4: set per player per tick by the combat system
};

// Movement params scaled by the player's final stats (move_speed scales walk/sprint, jump_power
// scales jump velocity). Shared by server and client prediction so both move identically.
CharacterParams scaledParams(const CharacterParams& base, float moveSpeed, float jumpPower);

// Convert a network input command into controller input (shared with client prediction so both
// sides interpret commands identically).
CharacterInput toCharacterInput(const net::InputCommand& cmd);
// Apply one command to a character (fly toggling included). Pure; used by server and prediction.

// One input command: movement (block slows, no sprint), dodge start / dash, then physics.
void applyCommand(CharacterState& state, const net::InputCommand& cmd, const VoxelCollision& world,
    const CharacterParams& params, bool allowFly, const MoveLimits& limits = {});

struct PlayerSimStats
{
    u64 applied = 0;     // commands simulated
    u64 duplicates = 0;  // redundant copies ignored
    u64 dropped = 0;     // over the queue cap (sent too fast)
    u64 gaps = 0;        // commands that never arrived (lost beyond redundancy)
    u64 idleSteps = 0;   // steps simulated with no input (client silent)
};

class PlayerSim
{
public:
    CharacterState state;
    float yaw = 0.0f;

    void receive(const net::InputBatch& batch, double now);
    // Advance one server tick. `terrainReady` = the server has the player's column loaded.
    void tick(const VoxelCollision& world, bool terrainReady, double now, const PlayerSimConfig& cfg);

    u32 lastAppliedSeq() const { return m_lastApplied; }
    size_t queued() const { return m_queue.size(); }
    const PlayerSimStats& stats() const { return m_stats; }
    bool sprinting() const { return m_lastButtons & net::kButtonSprint; }
    bool blocking() const { return m_lastButtons & net::kButtonBlock; }
    bool dodging() const { return state.dodgeSteps > 0; }
    bool climbing() const { return state.climbing; }
    bool climbMoving() const { return state.climbing && state.climbMoving; }
    // Dodges started so far (the server charges stamina for each new one).
    u32 dodgesStarted() const { return m_dodges; }
    // Discard queued input after a server-forced teleport.
    void resetInputs(u32 upToSeq);
    // The client has gone: every key is up, and what it still had queued is dropped.
    void release();

private:
    struct Queued { u32 seq; net::InputCommand cmd; };
    std::deque<Queued> m_queue;
    u32 m_dodges = 0;
    u32 m_lastQueued = 0;
    u32 m_lastApplied = 0;
    double m_lastInputTime = -1.0;
    double m_lastIdleStep = 0.0;
    float m_budget = 0.0f;
    u8 m_lastButtons = 0;
    PlayerSimStats m_stats;
};

} // namespace bq::sim
