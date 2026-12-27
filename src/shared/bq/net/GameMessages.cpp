#include "bq/net/GameMessages.h"

#include "bq/core/BinaryIO.h"

#include <algorithm>
#include <cmath>

namespace bq::net
{

namespace
{

constexpr float kTwoPi = 6.28318530718f;
constexpr float kPosScale = 32.0f; // 1/32 m

BinaryWriter begin(Packet& p, MessageType t)
{
    BinaryWriter w(p);
    w.u8v(static_cast<u8>(t));
    return w;
}

std::optional<BinaryReader> open(std::span<const u8> packet, MessageType expected)
{
    if (peekType(packet) != expected) return std::nullopt;
    BinaryReader r(packet);
    r.u8v();
    return r;
}

bool finished(const BinaryReader& r) { return r.ok() && r.remaining() == 0; }

void putVec3(BinaryWriter& w, const glm::vec3& v)
{
    w.f32v(v.x);
    w.f32v(v.y);
    w.f32v(v.z);
}
glm::vec3 getVec3(BinaryReader& r)
{
    glm::vec3 v;
    v.x = r.f32v();
    v.y = r.f32v();
    v.z = r.f32v();
    return v;
}

i32 quantPos(float v) { return static_cast<i32>(std::lround(v * kPosScale)); }

i32 getI24(BinaryReader& r)
{
    u32 u = r.u8v();
    u |= static_cast<u32>(r.u8v()) << 8;
    u |= static_cast<u32>(r.u8v()) << 16;
    if (u & 0x800000u) u |= 0xFF000000u; // sign-extend
    return static_cast<i32>(u);
}

u8 quantizeYaw8(float radians)
{
    float t = radians / kTwoPi;
    t -= std::floor(t);
    return static_cast<u8>(static_cast<u32>(std::lround(t * 256.0f)) & 0xFFu);
}
float dequantizeYaw8(u8 q) { return static_cast<float>(q) * (kTwoPi / 256.0f); }

bool finiteVec(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

} // namespace

u16 quantizeYaw16(float radians)
{
    float t = radians / kTwoPi;
    t -= std::floor(t);
    return static_cast<u16>(static_cast<u32>(std::lround(t * 65536.0f)) & 0xFFFFu);
}
float dequantizeYaw16(u16 q) { return static_cast<float>(q) * (kTwoPi / 65536.0f); }

// ---- input --------------------------------------------------------------------------------
Packet encode(const InputBatch& m)
{
    Packet p;
    auto w = begin(p, MessageType::InputBatch);
    w.u32v(m.firstSeq);
    const size_t n = std::min(m.cmds.size(), kMaxInputsPerBatch);
    w.u8v(static_cast<u8>(n));
    // v38: keys rarely change between two commands, so each one carries only what differs from the
    // one before it (the first: from an empty command). One bit a command says so.
    u16 turned = 0, keys = 0;
    InputCommand last;
    for (size_t i = 0; i < n; ++i)
    {
        const auto& c = m.cmds[i];
        if (c.yaw != last.yaw) turned |= static_cast<u16>(1u << i);
        if (c.moveX != last.moveX || c.moveY != last.moveY || c.buttons != last.buttons) keys |= static_cast<u16>(1u << i);
        last = c;
    }
    w.u16v(turned);
    w.u16v(keys);
    for (size_t i = 0; i < n; ++i)
    {
        const auto& c = m.cmds[i];
        if (turned & (1u << i)) w.u16v(c.yaw);
        if (!(keys & (1u << i))) continue;
        w.u8v(static_cast<u8>(c.moveX));
        w.u8v(static_cast<u8>(c.moveY));
        w.u8v(c.buttons);
    }
    return p;
}

std::optional<InputBatch> decodeInputBatch(std::span<const u8> p)
{
    auto r = open(p, MessageType::InputBatch);
    if (!r) return std::nullopt;
    InputBatch m;
    m.firstSeq = r->u32v();
    const u8 n = r->u8v();
    if (n > kMaxInputsPerBatch) return std::nullopt;
    const u16 turned = r->u16v(), keys = r->u16v();
    if ((turned >> n) != 0 || (keys >> n) != 0) return std::nullopt; // bits for commands it doesn't have
    m.cmds.reserve(n);
    InputCommand c;
    for (u8 i = 0; i < n; ++i)
    {
        if (turned & (1u << i)) c.yaw = r->u16v();
        if (keys & (1u << i))
        {
            c.moveX = static_cast<i8>(r->u8v());
            c.moveY = static_cast<i8>(r->u8v());
            c.buttons = r->u8v();
        }
        m.cmds.push_back(c);
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

// ---- snapshot -----------------------------------------------------------------------------
size_t snapshotEntityCountOffset() { return 1 + 4 + 4 + 12 + 12 + 1 + 19; }

void appendEntityUpdate(Packet& p, const EntityUpdate& e)
{
    // The server writes over 200 000 of these a second with 128 players: one block, not byte by byte.
    constexpr i32 kMin24 = -(1 << 23), kMax24 = (1 << 23) - 1; // x and z have 24 bits: 262 km each way
    const i32 x = std::clamp(quantPos(e.position.x), kMin24, kMax24);
    const i32 z = std::clamp(quantPos(e.position.z), kMin24, kMax24);
    const i32 y = std::clamp(quantPos(e.position.y), -32768, 32767);
    const std::array<u8, kEntityUpdateBytes> b{static_cast<u8>(e.id), static_cast<u8>(e.id >> 8),
        static_cast<u8>(x), static_cast<u8>(x >> 8), static_cast<u8>(x >> 16),
        static_cast<u8>(z), static_cast<u8>(z >> 8), static_cast<u8>(z >> 16),
        static_cast<u8>(y), static_cast<u8>(y >> 8), quantizeYaw8(e.yaw), e.flags, e.health, e.state};
    p.insert(p.end(), b.begin(), b.end());
    const size_t off = snapshotEntityCountOffset();
    const u16 count = static_cast<u16>(p[off] | (p[off + 1] << 8)) + 1;
    p[off] = static_cast<u8>(count);
    p[off + 1] = static_cast<u8>(count >> 8);
}

Packet encode(const Snapshot& m)
{
    Packet p;
    auto w = begin(p, MessageType::Snapshot);
    w.u32v(m.serverTick);
    w.u32v(m.lastInputSeq);
    putVec3(w, m.selfPosition);
    putVec3(w, m.selfVelocity);
    w.u8v(m.selfFlags);
    for (u16 v : {m.self.health, m.self.maxHealth, m.self.stamina, m.self.maxStamina, m.self.mana, m.self.maxMana}) w.u16v(v);
    w.u8v(m.self.state);
    w.u8v(m.self.dodgeSteps);
    w.u8v(m.self.dodgeCooldown);
    w.u8v(static_cast<u8>(m.self.dodgeDirX));
    w.u8v(static_cast<u8>(m.self.dodgeDirZ));
    w.u8v(m.self.breath);
    w.u8v(m.self.maxBreath);
    w.u16v(0);
    for (const auto& e : m.entities) appendEntityUpdate(p, e);
    return p;
}

std::optional<Snapshot> decodeSnapshot(std::span<const u8> p)
{
    auto r = open(p, MessageType::Snapshot);
    if (!r) return std::nullopt;
    Snapshot m;
    m.serverTick = r->u32v();
    m.lastInputSeq = r->u32v();
    m.selfPosition = getVec3(*r);
    m.selfVelocity = getVec3(*r);
    m.selfFlags = r->u8v();
    for (u16* v : {&m.self.health, &m.self.maxHealth, &m.self.stamina, &m.self.maxStamina, &m.self.mana, &m.self.maxMana}) *v = r->u16v();
    m.self.state = r->u8v();
    m.self.dodgeSteps = r->u8v();
    m.self.dodgeCooldown = r->u8v();
    m.self.dodgeDirX = static_cast<i8>(r->u8v());
    m.self.dodgeDirZ = static_cast<i8>(r->u8v());
    m.self.breath = r->u8v();
    m.self.maxBreath = r->u8v();
    const u16 n = r->u16v();
    if (!r->ok() || r->remaining() != static_cast<size_t>(n) * kEntityUpdateBytes) return std::nullopt;
    if (!finiteVec(m.selfPosition) || !finiteVec(m.selfVelocity)) return std::nullopt;
    m.entities.resize(n);
    for (auto& e : m.entities)
    {
        e.id = r->u16v();
        e.position.x = static_cast<float>(getI24(*r)) / kPosScale;
        e.position.z = static_cast<float>(getI24(*r)) / kPosScale;
        e.position.y = static_cast<float>(static_cast<i16>(r->u16v())) / kPosScale;
        e.yaw = dequantizeYaw8(r->u8v());
        e.flags = r->u8v();
        e.health = r->u8v();
        e.state = r->u8v();
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

// ---- entity lifecycle ---------------------------------------------------------------------
Packet encode(const EntitySpawn& m)
{
    Packet p;
    auto w = begin(p, MessageType::EntitySpawn);
    w.u16v(m.id);
    w.u8v(static_cast<u8>(m.kind));
    w.str(m.name.substr(0, kMaxPlayerNameLength));
    w.u32v(m.color);
    putVec3(w, m.position);
    w.u16v(quantizeYaw16(m.yaw));
    w.u32v(m.archetype);
    w.u8v(m.level);
    w.u8v(m.health);
    w.u8v(m.state);
    w.u32v(m.appearanceSeed);
    return p;
}

std::optional<EntitySpawn> decodeEntitySpawn(std::span<const u8> p)
{
    auto r = open(p, MessageType::EntitySpawn);
    if (!r) return std::nullopt;
    EntitySpawn m;
    m.id = r->u16v();
    m.kind = static_cast<EntityKind>(r->u8v());
    m.name = r->str();
    m.color = r->u32v();
    m.position = getVec3(*r);
    m.yaw = dequantizeYaw16(r->u16v());
    m.archetype = r->u32v();
    m.level = r->u8v();
    m.health = r->u8v();
    m.state = r->u8v();
    m.appearanceSeed = r->u32v();
    const bool kindOk = m.kind == EntityKind::Player || (m.kind == EntityKind::Creature && m.archetype != 0);
    if (!finished(*r) || m.id == 0 || !kindOk || m.name.size() > kMaxPlayerNameLength || !finiteVec(m.position))
        return std::nullopt;
    return m;
}

Packet encode(const EntityDespawn& m)
{
    Packet p;
    auto w = begin(p, MessageType::EntityDespawn);
    w.u16v(m.id);
    return p;
}

std::optional<EntityDespawn> decodeEntityDespawn(std::span<const u8> p)
{
    auto r = open(p, MessageType::EntityDespawn);
    if (!r) return std::nullopt;
    EntityDespawn m;
    m.id = r->u16v();
    if (!finished(*r)) return std::nullopt;
    return m;
}

// ---- chunk streaming ----------------------------------------------------------------------
Packet encode(const ColumnInfo& m)
{
    Packet p;
    auto w = begin(p, MessageType::ColumnInfo);
    w.i32v(m.cx);
    w.i32v(m.cz);
    w.u32v(m.version);
    w.u8v(m.hasHashes ? 1 : 0);
    if (m.hasHashes)
        for (u64 h : m.hashes) w.u64v(h);
    return p;
}

std::optional<ColumnInfo> decodeColumnInfo(std::span<const u8> p)
{
    auto r = open(p, MessageType::ColumnInfo);
    if (!r) return std::nullopt;
    ColumnInfo m;
    m.cx = r->i32v();
    m.cz = r->i32v();
    m.version = r->u32v();
    const u8 flag = r->u8v();
    if (flag > 1) return std::nullopt;
    m.hasHashes = flag == 1;
    if (m.hasHashes)
        for (auto& h : m.hashes) h = r->u64v();
    if (!finished(*r)) return std::nullopt;
    return m;
}

Packet encode(const ChunkData& m)
{
    Packet p;
    auto w = begin(p, MessageType::ChunkData);
    w.bytes(m.blob);
    return p;
}

std::optional<ChunkData> decodeChunkData(std::span<const u8> p)
{
    auto r = open(p, MessageType::ChunkData);
    if (!r || r->remaining() == 0) return std::nullopt;
    ChunkData m;
    m.blob.assign(p.begin() + 1, p.end());
    return m;
}

Packet encode(const ColumnUnload& m)
{
    Packet p;
    auto w = begin(p, MessageType::ColumnUnload);
    const size_t n = std::min<size_t>(m.columns.size(), 65535);
    w.u16v(static_cast<u16>(n));
    for (size_t i = 0; i < n; ++i)
    {
        w.i32v(m.columns[i].first);
        w.i32v(m.columns[i].second);
    }
    return p;
}

std::optional<ColumnUnload> decodeColumnUnload(std::span<const u8> p)
{
    auto r = open(p, MessageType::ColumnUnload);
    if (!r) return std::nullopt;
    const u16 n = r->u16v();
    if (!r->ok() || r->remaining() != static_cast<size_t>(n) * 8) return std::nullopt;
    ColumnUnload m;
    m.columns.resize(n);
    for (auto& c : m.columns)
    {
        c.first = r->i32v();
        c.second = r->i32v();
    }
    return m;
}

Packet encode(const ChunkRequest& m)
{
    Packet p;
    auto w = begin(p, MessageType::ChunkRequest);
    w.i32v(m.cx);
    w.i32v(m.cy);
    w.i32v(m.cz);
    return p;
}

std::optional<ChunkRequest> decodeChunkRequest(std::span<const u8> p)
{
    auto r = open(p, MessageType::ChunkRequest);
    if (!r) return std::nullopt;
    ChunkRequest m;
    m.cx = r->i32v();
    m.cy = r->i32v();
    m.cz = r->i32v();
    if (!finished(*r)) return std::nullopt;
    return m;
}

Packet encode(const ServerCorrection& m)
{
    Packet p;
    auto w = begin(p, MessageType::ServerCorrection);
    putVec3(w, m.position);
    w.u32v(m.inputSeq);
    return p;
}

std::optional<ServerCorrection> decodeServerCorrection(std::span<const u8> p)
{
    auto r = open(p, MessageType::ServerCorrection);
    if (!r) return std::nullopt;
    ServerCorrection m;
    m.position = getVec3(*r);
    m.inputSeq = r->u32v();
    if (!finished(*r) || !finiteVec(m.position)) return std::nullopt;
    return m;
}

} // namespace bq::net
