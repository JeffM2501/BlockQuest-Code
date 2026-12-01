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

namespace bq::net {

using NetId = u16; // 0 = none

// ---- input --------------------------------------------------------------------------------
enum InputButton : u8 {
    kButtonJump = 1 << 0,
    kButtonSprint = 1 << 1,
    kButtonFlyUp = 1 << 2,
    kButtonFlyDown = 1 << 3,
    kButtonFly = 1 << 4, // request fly mode (server decides)
};

struct InputCommand {
    i8 moveX = 0; // strafe right
    i8 moveY = 0; // forward
    u16 yaw = 0;  // quantised: yaw / 2pi * 65536
    u8 buttons = 0;
    friend bool operator==(const InputCommand&, const InputCommand&) = default;
};

inline constexpr size_t kMaxInputsPerBatch = 8;

struct InputBatch {
    u32 firstSeq = 0;                 // seq of cmds[0]; cmds[i] has seq firstSeq + i
    std::vector<InputCommand> cmds;   // oldest first, newest last (redundant copies of recent inputs)
};

u16 quantizeYaw16(float radians);
float dequantizeYaw16(u16 q);

// ---- snapshots ----------------------------------------------------------------------------
enum EntityFlag : u8 {
    kEntityOnGround = 1 << 0,
    kEntityFlying = 1 << 1,
    kEntitySprinting = 1 << 2,
};

struct EntityUpdate {
    NetId id = 0;
    glm::vec3 position{0.0f}; // feet; quantised to 1/32 m
    float yaw = 0.0f;         // quantised to 1/256 turn
    u8 flags = 0;
};
inline constexpr size_t kEntityUpdateBytes = 12;

struct Snapshot {
    u32 serverTick = 0;
    u32 lastInputSeq = 0;      // last input command the server applied for this client
    glm::vec3 selfPosition{0.0f};
    glm::vec3 selfVelocity{0.0f};
    u8 selfFlags = 0;
    std::vector<EntityUpdate> entities;
};
inline constexpr size_t kSnapshotHeaderBytes = 1 + 4 + 4 + 12 + 12 + 1 + 2;

// ---- entity lifecycle (reliable) ----------------------------------------------------------
enum class EntityKind : u8 { Player = 1 };

struct EntitySpawn {
    NetId id = 0;
    EntityKind kind = EntityKind::Player;
    std::string name;
    u32 color = 0xFFFFFFFF; // RGBA
    glm::vec3 position{0.0f};
    float yaw = 0.0f;
};

struct EntityDespawn {
    NetId id = 0;
};

// ---- chunk streaming ----------------------------------------------------------------------
inline constexpr i32 kColumnChunks = 8; // must equal kChunkRows

struct ColumnInfo {
    i32 cx = 0, cz = 0;
    u32 version = 0;        // 0 = unmodified: pure function of seed + content
    bool hasHashes = false; // false: "generate locally" token
    std::array<u64, kColumnChunks> hashes{};
};

struct ChunkData {
    std::vector<u8> blob; // Chunk::serialize() (BQCH, includes the coordinate)
};

struct ColumnUnload {
    std::vector<std::pair<i32, i32>> columns;
};

struct ChunkRequest {
    i32 cx = 0, cy = 0, cz = 0;
};

struct ServerCorrection {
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
