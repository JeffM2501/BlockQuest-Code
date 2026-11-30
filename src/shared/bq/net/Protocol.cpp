#include "bq/net/Protocol.h"

#include "bq/core/BinaryIO.h"

namespace bq::net {

const char* nameOf(DisconnectReason r) {
    switch (r) {
        case DisconnectReason::Unknown: return "Unknown";
        case DisconnectReason::ClientQuit: return "ClientQuit";
        case DisconnectReason::VersionMismatch: return "VersionMismatch";
        case DisconnectReason::ContentMismatch: return "ContentMismatch";
        case DisconnectReason::ServerFull: return "ServerFull";
        case DisconnectReason::Timeout: return "Timeout";
        case DisconnectReason::ServerShutdown: return "ServerShutdown";
        case DisconnectReason::BadMessage: return "BadMessage";
    }
    return "Unknown";
}

namespace {
BinaryWriter begin(Packet& p, MessageType t) {
    BinaryWriter w(p);
    w.u8v(static_cast<u8>(t));
    return w;
}

// Positions a reader after the type byte if it matches.
std::optional<BinaryReader> open(std::span<const u8> packet, MessageType expected) {
    if (peekType(packet) != expected) return std::nullopt;
    BinaryReader r(packet);
    r.u8v();
    return r;
}
} // namespace

Packet encode(const ClientHello& m) {
    Packet p;
    auto w = begin(p, MessageType::ClientHello);
    w.u32v(m.protocolVersion);
    w.u64v(m.contentHash);
    w.str(m.playerName.substr(0, kMaxPlayerNameLength));
    return p;
}

Packet encode(const ServerWelcome& m) {
    Packet p;
    auto w = begin(p, MessageType::ServerWelcome);
    w.u32v(m.clientId);
    w.u32v(m.tickRate);
    w.u64v(m.serverTick);
    w.u64v(m.worldSeed);
    w.str(m.serverName);
    return p;
}

Packet encode(const ServerReject& m) {
    Packet p;
    auto w = begin(p, MessageType::ServerReject);
    w.u32v(static_cast<u32>(m.reason));
    w.str(m.message);
    return p;
}

std::optional<MessageType> peekType(std::span<const u8> packet) {
    if (packet.empty()) return std::nullopt;
    const u8 t = packet[0];
    if (t < static_cast<u8>(MessageType::ClientHello) || t > static_cast<u8>(MessageType::ServerReject))
        return std::nullopt;
    return static_cast<MessageType>(t);
}

std::optional<ClientHello> decodeClientHello(std::span<const u8> packet) {
    auto r = open(packet, MessageType::ClientHello);
    if (!r) return std::nullopt;
    ClientHello m;
    m.protocolVersion = r->u32v();
    m.contentHash = r->u64v();
    m.playerName = r->str();
    if (!r->ok() || r->remaining() != 0 || m.playerName.size() > kMaxPlayerNameLength) return std::nullopt;
    return m;
}

std::optional<ServerWelcome> decodeServerWelcome(std::span<const u8> packet) {
    auto r = open(packet, MessageType::ServerWelcome);
    if (!r) return std::nullopt;
    ServerWelcome m;
    m.clientId = r->u32v();
    m.tickRate = r->u32v();
    m.serverTick = r->u64v();
    m.worldSeed = r->u64v();
    m.serverName = r->str();
    if (!r->ok() || r->remaining() != 0) return std::nullopt;
    return m;
}

std::optional<ServerReject> decodeServerReject(std::span<const u8> packet) {
    auto r = open(packet, MessageType::ServerReject);
    if (!r) return std::nullopt;
    ServerReject m;
    m.reason = static_cast<DisconnectReason>(r->u32v());
    m.message = r->str();
    if (!r->ok() || r->remaining() != 0) return std::nullopt;
    return m;
}

} // namespace bq::net
