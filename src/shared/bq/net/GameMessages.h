#pragma once
// In-session game messages (protocol v3): input, snapshots, entity spawn/despawn, chunk
// streaming. Handshake messages live in Protocol.h. Byte layouts: docs/NETWORK_PROTOCOL.md.
//
// Quantisation (encode/decode is lossy where noted):
//   entity x/z   i24 at 1/32 m (+-262 km)        entity y  i16 at 1/32 m (+-1024 m)
//   entity yaw   u8 (1.4 degrees)                 input yaw u16 (0.0055 degrees)
//   input move   i8 per axis (-127..127)
// The receiving player's own state is sent as exact f32s: reconciliation needs the exact value.
#include "bq/core/Types.h"
#include "bq/net/Protocol.h"

#include <glm/vec3.hpp>

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace bq::net
{

using NetId = u16; // 0 = none

// ---- input --------------------------------------------------------------------------------
enum InputButton : u8
{
    kButtonJump = 1 << 0,
    kButtonSprint = 1 << 1,
    kButtonFlyUp = 1 << 2,
    kButtonFlyDown = 1 << 3,
    kButtonFly = 1 << 4, // request fly mode (server decides)
    kButtonBlock = 1 << 5, // v6: hold to block (slows movement)
    kButtonDodge = 1 << 6, // v6: start a dodge in the move direction (backwards if none)
};

struct InputCommand
{
    i8 moveX = 0; // strafe right
    i8 moveY = 0; // forward
    u16 yaw = 0;  // quantised: yaw / 2pi * 65536
    u8 buttons = 0;
    friend bool operator==(const InputCommand&, const InputCommand&) = default;
};

inline constexpr size_t kMaxInputsPerBatch = 12;
// Clients simulate 60 commands a second and send a batch every 3 (20 a second, one for each server
// tick) with the last 9, so each command travels three times and two lost packets in a row lose none.
inline constexpr u32 kInputsPerSend = 3;
inline constexpr size_t kInputsRepeated = 9;
// Whether to send now: `sinceSend` commands were made since the last batch, `c` the newest, after
// `last`. A key going down or up doesn't wait for the third command: a dodge or a step out of a
// circle counts from when the server hears of it.
inline bool inputDue(u32 sinceSend, const InputCommand& last, const InputCommand& c)
{
    auto way = [](i8 v)
    { return (v > 0) - (v < 0); };
    return sinceSend >= kInputsPerSend || c.buttons != last.buttons || way(c.moveX) != way(last.moveX) || way(c.moveY) != way(last.moveY);
}

struct InputBatch
{
    u32 firstSeq = 0;                 // seq of cmds[0]; cmds[i] has seq firstSeq + i
    std::vector<InputCommand> cmds;   // oldest first, newest last (redundant copies of recent inputs)
};

u16 quantizeYaw16(float radians);
float dequantizeYaw16(u16 q);

// ---- snapshots ----------------------------------------------------------------------------
enum EntityFlag : u8
{
    kEntityOnGround = 1 << 0,
    kEntityFlying = 1 << 1,
    kEntitySprinting = 1 << 2,
    kEntityClimbing = 1 << 3, // v11 (docs/CLIMBING.md); the wall side is in kEntityClimbDirMask
    kEntityClimbDirMask = 3 << 4,
    kEntityJumpLock = 1 << 6, // v11: CharacterState::jumpLock (for prediction replays)
    kEntityAutoClimb = 1 << 7, // v13: CharacterState::climbAuto (a climb started by walking into a low wall)
    kEntityLootable = 1 << 7,  // v22: when kStateDead is set, this corpse still has loot to take
    kEntityLooting = 1 << 7,   // a living player who isn't climbing: checking a corpse (they crouch); older clients ignore it
};
inline constexpr int kEntityClimbDirShift = 4;

// Combat state bits (v6), in EntityUpdate / EntitySpawn / the snapshot's own state.
enum EntityState : u8
{
    kStateCasting = 1 << 0,
    kStateBlocking = 1 << 1,
    kStateDodging = 1 << 2,
    kStateStunned = 1 << 3,
    kStateDead = 1 << 4,
    kStateWindup = 1 << 5, // telegraphed attack about to land
    kStateInCombat = 1 << 6,
    kStateExhausted = 1 << 7, // v11: out of stamina from sprinting / climbing until it recovers
};

struct EntityUpdate
{
    NetId id = 0;
    glm::vec3 position{0.0f}; // feet; quantised to 1/32 m
    float yaw = 0.0f;         // quantised to 1/256 turn
    u8 flags = 0;
    u8 health = 255;          // v6: fraction of max health, 0..255
    u8 state = 0;             // v6: EntityState bits
};
inline constexpr size_t kEntityUpdateBytes = 14;

// The receiving player's own vitals (exact enough for bars: whole points).
struct SelfVitals
{
    u16 health = 0, maxHealth = 0;
    u16 stamina = 0, maxStamina = 0;
    u16 mana = 0, maxMana = 0;
    u8 state = 0;
    // Dodge state at lastInputSeq, so prediction replays from exactly the server's state.
    u8 dodgeSteps = 0, dodgeCooldown = 0;
    i8 dodgeDirX = 0, dodgeDirZ = 0; // × 1/127
    u8 breath = 255, maxBreath = 10; // breath as a fraction of 255; maxBreath in whole seconds (v10)
    friend bool operator==(const SelfVitals&, const SelfVitals&) = default;
};

struct Snapshot
{
    u32 serverTick = 0;
    u32 lastInputSeq = 0;      // last input command the server applied for this client
    glm::vec3 selfPosition{0.0f};
    glm::vec3 selfVelocity{0.0f};
    u8 selfFlags = 0;
    SelfVitals self;           // v6
    std::vector<EntityUpdate> entities;
};
inline constexpr size_t kSnapshotHeaderBytes = 1 + 4 + 4 + 12 + 12 + 1 + 19 + 2;

// ---- entity lifecycle (reliable) ----------------------------------------------------------
enum class EntityKind : u8 { Player = 1, Creature = 2 };

struct EntitySpawn
{
    NetId id = 0;
    EntityKind kind = EntityKind::Player;
    std::string name;
    u32 color = 0xFFFFFFFF; // RGBA
    glm::vec3 position{0.0f};
    float yaw = 0.0f;
    u32 archetype = 0;      // v6: creature id hash (0 for players)
    u8 level = 1;
    u8 health = 255;
    u8 state = 0;
    u32 appearanceSeed = 0; // v14: deterministic layered face/hair/accessory seed for mobs & NPCs
};

struct EntityDespawn
{
    NetId id = 0;
};

// ---- chunk streaming ----------------------------------------------------------------------
inline constexpr i32 kColumnChunks = 8; // must equal kChunkRows

struct ColumnInfo
{
    i32 cx = 0, cz = 0;
    u32 version = 0;        // 0 = unmodified: pure function of seed + content
    bool hasHashes = false; // false: "generate locally" token
    std::array<u64, kColumnChunks> hashes{};
};

struct ChunkData
{
    std::vector<u8> blob; // Chunk::serialize() (BQCH, includes the coordinate)
};

struct ColumnUnload
{
    std::vector<std::pair<i32, i32>> columns;
};

struct ChunkRequest
{
    i32 cx = 0, cy = 0, cz = 0;
};

struct ServerCorrection
{
    glm::vec3 position{0.0f};
    u32 inputSeq = 0; // inputs up to this seq are superseded
};

// ---- encode / decode ----------------------------------------------------------------------
Packet encode(const InputBatch& m);
Packet encode(const Snapshot& m);
Packet encode(const EntitySpawn& m);
Packet encode(const EntityDespawn& m);
Packet encode(const ColumnInfo& m);
Packet encode(const ChunkData& m);
Packet encode(const ColumnUnload& m);
Packet encode(const ChunkRequest& m);
Packet encode(const ServerCorrection& m);

std::optional<InputBatch> decodeInputBatch(std::span<const u8> p);
std::optional<Snapshot> decodeSnapshot(std::span<const u8> p);
std::optional<EntitySpawn> decodeEntitySpawn(std::span<const u8> p);
std::optional<EntityDespawn> decodeEntityDespawn(std::span<const u8> p);
std::optional<ColumnInfo> decodeColumnInfo(std::span<const u8> p);
std::optional<ChunkData> decodeChunkData(std::span<const u8> p);
std::optional<ColumnUnload> decodeColumnUnload(std::span<const u8> p);
std::optional<ChunkRequest> decodeChunkRequest(std::span<const u8> p);
std::optional<ServerCorrection> decodeServerCorrection(std::span<const u8> p);

// Appends one entity update to an encoded snapshot (used by the budgeted snapshot builder so it
// can stop exactly at the byte budget). `countOffset` is where the u16 entity count lives.
void appendEntityUpdate(Packet& snapshot, const EntityUpdate& e);
size_t snapshotEntityCountOffset();

} // namespace bq::net
