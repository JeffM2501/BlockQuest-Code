#include "bq/net/Protocol.h"

#include "bq/core/BinaryIO.h"

#include <cmath>

namespace bq::net
{

const char* nameOf(DisconnectReason r)
{
    switch (r)
    {
        case DisconnectReason::Unknown: return "Unknown";
        case DisconnectReason::ClientQuit: return "ClientQuit";
        case DisconnectReason::VersionMismatch: return "VersionMismatch";
        case DisconnectReason::ContentMismatch: return "ContentMismatch";
        case DisconnectReason::ServerFull: return "ServerFull";
        case DisconnectReason::Timeout: return "Timeout";
        case DisconnectReason::ServerShutdown: return "ServerShutdown";
        case DisconnectReason::BadMessage: return "BadMessage";
        case DisconnectReason::NameTaken: return "NameTaken";
        case DisconnectReason::AlreadyOnline: return "AlreadyOnline";
        case DisconnectReason::AuthFailed: return "AuthFailed";
        case DisconnectReason::TokenExpired: return "TokenExpired";
        case DisconnectReason::UntrustedServer: return "UntrustedServer";
        case DisconnectReason::CharacterLimit: return "CharacterLimit";
        case DisconnectReason::Kicked: return "Kicked";
        case DisconnectReason::Banned: return "Banned";
        case DisconnectReason::TooManyRequests: return "TooManyRequests";
    }
    return "Unknown";
}

namespace
{
BinaryWriter begin(Packet& p, MessageType t)
{
    BinaryWriter w(p);
    w.u8v(static_cast<u8>(t));
    return w;
}

// Positions a reader after the type byte if it matches.
std::optional<BinaryReader> open(std::span<const u8> packet, MessageType expected)
{
    if (peekType(packet) != expected) return std::nullopt;
    BinaryReader r(packet);
    r.u8v();
    return r;
}
} // namespace

Packet encode(const ClientHello& m)
{
    Packet p;
    auto w = begin(p, MessageType::ClientHello);
    w.u32v(m.protocolVersion);
    w.u64v(m.contentHash);
    w.str(m.playerName.substr(0, kMaxPlayerNameLength));
    w.u8v(m.streamRadius);
    w.u8v(m.hasDebugSpawn ? 1 : 0);
    w.f32v(m.debugSpawnX);
    w.f32v(m.debugSpawnZ);
    w.bytes(m.accountKey);
    w.str(m.sessionToken.substr(0, kMaxSessionTokenLength));
    return p;
}

Packet encode(const ServerWelcome& m)
{
    Packet p;
    auto w = begin(p, MessageType::ServerWelcome);
    w.u32v(m.clientId);
    w.u32v(m.tickRate);
    w.u64v(m.serverTick);
    w.u64v(m.worldSeed);
    w.str(m.serverName);
    w.u16v(m.entityId);
    w.f32v(m.spawnX);
    w.f32v(m.spawnY);
    w.f32v(m.spawnZ);
    w.f32v(m.spawnYaw);
    w.f32v(m.aoiRadius);
    w.u8v(m.streamRadius);
    w.u8v(m.allowFly ? 1 : 0);
    return p;
}

Packet encode(const ServerReject& m)
{
    Packet p;
    auto w = begin(p, MessageType::ServerReject);
    w.u32v(static_cast<u32>(m.reason));
    w.str(m.message);
    return p;
}

std::optional<MessageType> peekType(std::span<const u8> packet)
{
    if (packet.empty()) return std::nullopt;
    const u8 t = packet[0];
    const bool handshake = t >= static_cast<u8>(MessageType::ClientHello) && t <= static_cast<u8>(MessageType::ServerKeyExchange);
    const bool game = t >= static_cast<u8>(MessageType::InputBatch) && t <= static_cast<u8>(MessageType::ServerCorrection);
    const bool items = t >= static_cast<u8>(MessageType::PlayerAction) && t <= static_cast<u8>(MessageType::ActionBarState);
    const bool combat = t >= static_cast<u8>(MessageType::CastRequest) && t <= static_cast<u8>(MessageType::CharacterState);
    const bool dungeon = t >= static_cast<u8>(MessageType::RealmChange) && t <= static_cast<u8>(MessageType::DebugPath);
    const bool social = t >= static_cast<u8>(MessageType::ChatSend) && t <= static_cast<u8>(MessageType::WorldTime);
    const bool quests = t >= static_cast<u8>(MessageType::QuestLogState) && t <= static_cast<u8>(MessageType::ModCommand); // quests (v15), bank (v16), map, travel, skills and recipes (v17), reputation and dialogue (v18), friends, who, mail, companies and the company vault (v19), the market, the Bazaar, its stalls and the Consigner (v20), loot dialog (v22), group loot (v24), raids, ready checks and markers (v25), character-select lobby (Milestone 3), fishing (v27), achievements (v28), claiming a character (v33), moderation (v34)
    if (!handshake && !game && !items && !combat && !dungeon && !social && !quests) return std::nullopt;
    return static_cast<MessageType>(t);
}

std::optional<u32> peekHelloVersion(std::span<const u8> packet)
{
    const auto t = peekType(packet);
    if ((t != MessageType::ClientHello && t != MessageType::ClientKeyExchange) || packet.size() < 5) return std::nullopt;
    BinaryReader r(packet.subspan(1, 4));
    return r.u32v();
}

Packet encode(const ClientKeyExchange& m)
{
    Packet p;
    auto w = begin(p, MessageType::ClientKeyExchange);
    w.u32v(m.protocolVersion);
    w.bytes(m.ephemeral);
    return p;
}

Packet encode(const ServerKeyExchange& m)
{
    Packet p;
    auto w = begin(p, MessageType::ServerKeyExchange);
    w.bytes(m.ephemeral);
    w.bytes(m.identity);
    w.bytes(m.signature);
    return p;
}

std::optional<ClientKeyExchange> decodeClientKeyExchange(std::span<const u8> packet)
{
    auto r = open(packet, MessageType::ClientKeyExchange);
    if (!r) return std::nullopt;
    ClientKeyExchange m;
    m.protocolVersion = r->u32v();
    r->bytes(m.ephemeral);
    if (!r->ok() || r->remaining() != 0) return std::nullopt;
    return m;
}

std::optional<ServerKeyExchange> decodeServerKeyExchange(std::span<const u8> packet)
{
    auto r = open(packet, MessageType::ServerKeyExchange);
    if (!r) return std::nullopt;
    ServerKeyExchange m;
    r->bytes(m.ephemeral);
    r->bytes(m.identity);
    r->bytes(m.signature);
    if (!r->ok() || r->remaining() != 0) return std::nullopt;
    return m;
}

std::optional<ClientHello> decodeClientHello(std::span<const u8> packet)
{
    auto r = open(packet, MessageType::ClientHello);
    if (!r) return std::nullopt;
    ClientHello m;
    m.protocolVersion = r->u32v();
    m.contentHash = r->u64v();
    m.playerName = r->str();
    m.streamRadius = r->u8v();
    const u8 dbg = r->u8v();
    m.hasDebugSpawn = dbg == 1;
    m.debugSpawnX = r->f32v();
    m.debugSpawnZ = r->f32v();
    r->bytes(m.accountKey);
    m.sessionToken = r->str();
    if (!r->ok() || r->remaining() != 0 || m.playerName.size() > kMaxPlayerNameLength || dbg > 1) return std::nullopt;
    if (m.sessionToken.size() > kMaxSessionTokenLength) return std::nullopt;
    if (!std::isfinite(m.debugSpawnX) || !std::isfinite(m.debugSpawnZ)) return std::nullopt;
    return m;
}

std::optional<ServerWelcome> decodeServerWelcome(std::span<const u8> packet)
{
    auto r = open(packet, MessageType::ServerWelcome);
    if (!r) return std::nullopt;
    ServerWelcome m;
    m.clientId = r->u32v();
    m.tickRate = r->u32v();
    m.serverTick = r->u64v();
    m.worldSeed = r->u64v();
    m.serverName = r->str();
    m.entityId = r->u16v();
    m.spawnX = r->f32v();
    m.spawnY = r->f32v();
    m.spawnZ = r->f32v();
    m.spawnYaw = r->f32v();
    m.aoiRadius = r->f32v();
    m.streamRadius = r->u8v();
    m.allowFly = r->u8v() != 0;
    if (!r->ok() || r->remaining() != 0) return std::nullopt;
    return m;
}

std::optional<ServerReject> decodeServerReject(std::span<const u8> packet)
{
    auto r = open(packet, MessageType::ServerReject);
    if (!r) return std::nullopt;
    ServerReject m;
    m.reason = static_cast<DisconnectReason>(r->u32v());
    m.message = r->str();
    if (!r->ok() || r->remaining() != 0) return std::nullopt;
    return m;
}

Packet encode(const CharacterList& m)
{
    Packet p;
    auto w = begin(p, MessageType::CharacterList);
    w.u8v(m.maxSlots);
    const u8 count = static_cast<u8>(m.characters.size() > 32 ? 32 : m.characters.size());
    w.u8v(count);
    for (u8 i = 0; i < count; ++i)
    {
        const auto& c = m.characters[i];
        w.str(c.key.substr(0, kMaxPlayerNameLength));
        w.str(c.name.substr(0, kMaxPlayerNameLength));
        w.str(c.cls.substr(0, 64));
        w.u16v(c.level);
        const size_t n = c.appearance.size() <= kMaxAppearanceBlob ? c.appearance.size() : 0;
        w.u16v(static_cast<u16>(n));
        w.bytes(std::span<const u8>(c.appearance.data(), n));
    }
    return p;
}

Packet encode(const CharacterSelect& m)
{
    Packet p;
    auto w = begin(p, MessageType::CharacterSelect);
    w.str(m.key.substr(0, kMaxPlayerNameLength));
    return p;
}

Packet encode(const CharacterCreate& m)
{
    Packet p;
    auto w = begin(p, MessageType::CharacterCreate);
    w.str(m.name.substr(0, kMaxPlayerNameLength));
    w.str(m.cls.substr(0, 64));
    const size_t n = m.appearance.size() <= kMaxAppearanceBlob ? m.appearance.size() : 0;
    w.u16v(static_cast<u16>(n));
    w.bytes(std::span<const u8>(m.appearance.data(), n));
    return p;
}

Packet encode(const CharacterDelete& m)
{
    Packet p;
    auto w = begin(p, MessageType::CharacterDelete);
    w.str(m.key.substr(0, kMaxPlayerNameLength));
    return p;
}

Packet encode(const CharacterClaim& m)
{
    Packet p;
    auto w = begin(p, MessageType::CharacterClaim);
    w.str(m.name.substr(0, kMaxPlayerNameLength));
    w.bytes(m.accountKey);
    return p;
}

Packet encode(const CharacterActionResult& m)
{
    Packet p;
    auto w = begin(p, MessageType::CharacterActionResult);
    w.u8v(m.ok ? 1 : 0);
    w.str(m.message.substr(0, 256));
    w.u32v(static_cast<u32>(m.reason));
    return p;
}

std::optional<CharacterList> decodeCharacterList(std::span<const u8> packet)
{
    auto r = open(packet, MessageType::CharacterList);
    if (!r) return std::nullopt;
    CharacterList m;
    m.maxSlots = r->u8v();
    const u8 count = r->u8v();
    if (count > 32) return std::nullopt;
    m.characters.reserve(count);
    for (u8 i = 0; i < count; ++i)
    {
        CharacterEntry c;
        c.key = r->str();
        c.name = r->str();
        c.cls = r->str();
        c.level = r->u16v();
        const u16 n = r->u16v();
        if (n > kMaxAppearanceBlob) return std::nullopt;
        c.appearance.resize(n);
        if (!r->bytes(c.appearance)) return std::nullopt;
        if (c.key.size() > kMaxPlayerNameLength || c.name.size() > kMaxPlayerNameLength || c.cls.size() > 64) return std::nullopt;
        m.characters.push_back(std::move(c));
    }
    if (!r->ok() || r->remaining() != 0) return std::nullopt;
    return m;
}

std::optional<CharacterSelect> decodeCharacterSelect(std::span<const u8> packet)
{
    auto r = open(packet, MessageType::CharacterSelect);
    if (!r) return std::nullopt;
    CharacterSelect m;
    m.key = r->str();
    if (!r->ok() || r->remaining() != 0 || m.key.size() > kMaxPlayerNameLength) return std::nullopt;
    return m;
}

std::optional<CharacterCreate> decodeCharacterCreate(std::span<const u8> packet)
{
    auto r = open(packet, MessageType::CharacterCreate);
    if (!r) return std::nullopt;
    CharacterCreate m;
    m.name = r->str();
    m.cls = r->str();
    const u16 n = r->u16v();
    if (n > kMaxAppearanceBlob) return std::nullopt;
    m.appearance.resize(n);
    if (!r->bytes(m.appearance)) return std::nullopt;
    if (!r->ok() || r->remaining() != 0 || m.name.size() > kMaxPlayerNameLength || m.cls.size() > 64) return std::nullopt;
    return m;
}

std::optional<CharacterDelete> decodeCharacterDelete(std::span<const u8> packet)
{
    auto r = open(packet, MessageType::CharacterDelete);
    if (!r) return std::nullopt;
    CharacterDelete m;
    m.key = r->str();
    if (!r->ok() || r->remaining() != 0 || m.key.size() > kMaxPlayerNameLength) return std::nullopt;
    return m;
}

std::optional<CharacterClaim> decodeCharacterClaim(std::span<const u8> packet)
{
    auto r = open(packet, MessageType::CharacterClaim);
    if (!r) return std::nullopt;
    CharacterClaim m;
    m.name = r->str();
    r->bytes(m.accountKey);
    if (!r->ok() || r->remaining() != 0 || m.name.size() > kMaxPlayerNameLength) return std::nullopt;
    return m;
}

std::optional<CharacterActionResult> decodeCharacterActionResult(std::span<const u8> packet)
{
    auto r = open(packet, MessageType::CharacterActionResult);
    if (!r) return std::nullopt;
    CharacterActionResult m;
    const u8 ok = r->u8v();
    m.ok = ok == 1;
    m.message = r->str();
    m.reason = static_cast<DisconnectReason>(r->u32v());
    if (!r->ok() || r->remaining() != 0 || ok > 1 || m.message.size() > 256) return std::nullopt;
    return m;
}

} // namespace bq::net
