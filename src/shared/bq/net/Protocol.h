#pragma once
// Wire protocol. Every packet = u8 MessageType + BinaryWriter payload.
// Bump kProtocolVersion on any incompatible change. See docs/NETWORK_PROTOCOL.md.
#include "bq/core/Types.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bq::net {

inline constexpr u32 kProtocolVersion = 2; // 2: Stage 1 content hash covers stamps + worldgen
inline constexpr u16 kDefaultPort = 27015;
inline constexpr u32 kMaxPlayers = 128;
inline constexpr size_t kMaxPlayerNameLength = 32;

// ENet channels.
enum class Channel : u8 {
    Control = 0, // reliable: handshake, session control
    State = 1,   // unreliable sequenced: movement / entity snapshots (Stage 2)
    Stream = 2,  // reliable: chunk streaming (Stage 1/2)
    Count = 3,
};

// Sent as ENet disconnect `data`.
enum class DisconnectReason : u32 {
    Unknown = 0,
    ClientQuit = 1,
    VersionMismatch = 2,
    ContentMismatch = 3,
    ServerFull = 4,
    Timeout = 5,
    ServerShutdown = 6,
    BadMessage = 7,
};
const char* nameOf(DisconnectReason r);

enum class MessageType : u8 {
    ClientHello = 1,
    ServerWelcome = 2,
    ServerReject = 3,
};

struct ClientHello {
    u32 protocolVersion = kProtocolVersion;
    u64 contentHash = 0; // hash of assets the client loaded (game.json etc.)
    std::string playerName;
};

struct ServerWelcome {
    u32 clientId = 0;
    u32 tickRate = 20;
    u64 serverTick = 0;
    u64 worldSeed = 0;
    std::string serverName;
};

struct ServerReject {
    DisconnectReason reason = DisconnectReason::Unknown;
    std::string message;
};

using Packet = std::vector<u8>;

Packet encode(const ClientHello& m);
Packet encode(const ServerWelcome& m);
Packet encode(const ServerReject& m);

std::optional<MessageType> peekType(std::span<const u8> packet);
std::optional<ClientHello> decodeClientHello(std::span<const u8> packet);
std::optional<ServerWelcome> decodeServerWelcome(std::span<const u8> packet);
std::optional<ServerReject> decodeServerReject(std::span<const u8> packet);

} // namespace bq::net
