#include "bq/net/CombatMessages.h"

#include "bq/core/BinaryIO.h"

#include <algorithm>
#include <cmath>

namespace bq::net
{

namespace
{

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
bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::abs(v.x) < 1e7f && std::abs(v.y) < 1e7f && std::abs(v.z) < 1e7f; }
bool finite(f32 v) { return std::isfinite(v) && std::abs(v) < 1e7f; }

} // namespace

// ---- CastRequest ------------------------------------------------------------------------------
Packet encode(const CastRequest& m)
{
    Packet p;
    auto w = begin(p, MessageType::CastRequest);
    w.u32v(m.seq);
    w.u32v(m.ability);
    w.u32v(m.viewTick);
    putVec3(w, m.origin);
    putVec3(w, m.dir);
    w.u16v(m.hint);
    return p;
}

std::optional<CastRequest> decodeCastRequest(std::span<const u8> p)
{
    auto r = open(p, MessageType::CastRequest);
    if (!r) return std::nullopt;
    CastRequest m;
    m.seq = r->u32v();
    m.ability = r->u32v();
    m.viewTick = r->u32v();
    m.origin = getVec3(*r);
    m.dir = getVec3(*r);
    m.hint = r->u16v();
    if (!finished(*r) || m.ability == 0 || !finite(m.origin) || !finite(m.dir)) return std::nullopt;
    const float len = std::sqrt(m.dir.x * m.dir.x + m.dir.y * m.dir.y + m.dir.z * m.dir.z);
    if (len < 0.5f || len > 1.5f) return std::nullopt;
    m.dir /= len;
    return m;
}

// ---- CastEvent --------------------------------------------------------------------------------
Packet encode(const CastEvent& m)
{
    Packet p;
    auto w = begin(p, MessageType::CastEvent);
    w.u16v(m.caster);
    w.u32v(m.ability);
    w.u8v(static_cast<u8>(m.phase));
    w.f32v(m.duration);
    w.u16v(m.target);
    putVec3(w, m.point);
    w.u32v(m.seq);
    w.str(m.reason.substr(0, 128));
    return p;
}

std::optional<CastEvent> decodeCastEvent(std::span<const u8> p)
{
    auto r = open(p, MessageType::CastEvent);
    if (!r) return std::nullopt;
    CastEvent m;
    m.caster = r->u16v();
    m.ability = r->u32v();
    const u8 phase = r->u8v();
    m.duration = r->f32v();
    m.target = r->u16v();
    m.point = getVec3(*r);
    m.seq = r->u32v();
    m.reason = r->str();
    if (!finished(*r) || phase > 3 || !finite(m.duration) || m.duration < 0.0f || !finite(m.point) || m.reason.size() > 128) return std::nullopt;
    m.phase = static_cast<CastPhase>(phase);
    return m;
}

// ---- CombatEvents -----------------------------------------------------------------------------
Packet encode(const CombatEvents& m)
{
    Packet p;
    auto w = begin(p, MessageType::CombatEvents);
    const size_t n = std::min(m.events.size(), kMaxCombatEventsPerMessage);
    w.u8v(static_cast<u8>(n));
    for (size_t i = 0; i < n; ++i)
    {
        const auto& e = m.events[i];
        w.u16v(e.source);
        w.u16v(e.target);
        w.u32v(e.what);
        w.u8v(e.kind);
        w.f32v(e.amount);
    }
    return p;
}

std::optional<CombatEvents> decodeCombatEvents(std::span<const u8> p)
{
    auto r = open(p, MessageType::CombatEvents);
    if (!r) return std::nullopt;
    CombatEvents m;
    const u8 n = r->u8v();
    if (n > kMaxCombatEventsPerMessage) return std::nullopt;
    m.events.resize(n);
    for (auto& e : m.events)
    {
        e.source = r->u16v();
        e.target = r->u16v();
        e.what = r->u32v();
        e.kind = r->u8v();
        e.amount = r->f32v();
        if (e.kind > 7 || !finite(e.amount) || e.amount < 0.0f) return std::nullopt;
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

// ---- projectiles ------------------------------------------------------------------------------
Packet encode(const ProjectileSpawn& m)
{
    Packet p;
    auto w = begin(p, MessageType::ProjectileSpawn);
    w.u32v(m.id);
    w.u16v(m.owner);
    w.u32v(m.ability);
    putVec3(w, m.origin);
    putVec3(w, m.velocity);
    w.f32v(m.gravity);
    w.f32v(m.maxDistance);
    return p;
}

std::optional<ProjectileSpawn> decodeProjectileSpawn(std::span<const u8> p)
{
    auto r = open(p, MessageType::ProjectileSpawn);
    if (!r) return std::nullopt;
    ProjectileSpawn m;
    m.id = r->u32v();
    m.owner = r->u16v();
    m.ability = r->u32v();
    m.origin = getVec3(*r);
    m.velocity = getVec3(*r);
    m.gravity = r->f32v();
    m.maxDistance = r->f32v();
    if (!finished(*r) || m.id == 0 || !finite(m.origin) || !finite(m.velocity) || !finite(m.gravity) || !finite(m.maxDistance)) return std::nullopt;
    return m;
}

Packet encode(const ProjectileEnd& m)
{
    Packet p;
    auto w = begin(p, MessageType::ProjectileEnd);
    w.u32v(m.id);
    putVec3(w, m.position);
    w.u16v(m.hit);
    return p;
}

std::optional<ProjectileEnd> decodeProjectileEnd(std::span<const u8> p)
{
    auto r = open(p, MessageType::ProjectileEnd);
    if (!r) return std::nullopt;
    ProjectileEnd m;
    m.id = r->u32v();
    m.position = getVec3(*r);
    m.hit = r->u16v();
    if (!finished(*r) || m.id == 0 || !finite(m.position)) return std::nullopt;
    return m;
}

// ---- StatusUpdate -----------------------------------------------------------------------------
Packet encode(const StatusUpdate& m)
{
    Packet p;
    auto w = begin(p, MessageType::StatusUpdate);
    w.u16v(m.entity);
    const size_t n = std::min<size_t>(m.statuses.size(), 32);
    w.u8v(static_cast<u8>(n));
    for (size_t i = 0; i < n; ++i)
    {
        w.u32v(m.statuses[i].status);
        w.u8v(m.statuses[i].stacks);
        w.f32v(m.statuses[i].remaining);
        w.f32v(m.statuses[i].duration);
    }
    return p;
}

std::optional<StatusUpdate> decodeStatusUpdate(std::span<const u8> p)
{
    auto r = open(p, MessageType::StatusUpdate);
    if (!r) return std::nullopt;
    StatusUpdate m;
    m.entity = r->u16v();
    const u8 n = r->u8v();
    if (n > 32) return std::nullopt;
    m.statuses.resize(n);
    for (auto& s : m.statuses)
    {
        s.status = r->u32v();
        s.stacks = r->u8v();
        s.remaining = r->f32v();
        s.duration = r->f32v();
        if (!finite(s.remaining) || !finite(s.duration) || s.stacks == 0) return std::nullopt;
    }
    if (!finished(*r) || m.entity == 0) return std::nullopt;
    return m;
}

// ---- CharacterState ---------------------------------------------------------------------------
Packet encode(const CharacterState& m)
{
    Packet p;
    auto w = begin(p, MessageType::CharacterState);
    w.u32v(m.cls);
    w.u32v(m.spec);
    w.u8v(m.level);
    w.u32v(m.xp);
    w.u32v(m.xpToNext);
    w.u8v(m.flags);
    const size_t na = std::min<size_t>(m.abilities.size(), 64);
    w.u8v(static_cast<u8>(na));
    for (size_t i = 0; i < na; ++i) w.u32v(m.abilities[i]);
    const size_t nc = std::min<size_t>(m.cooldowns.size(), 64);
    w.u8v(static_cast<u8>(nc));
    for (size_t i = 0; i < nc; ++i)
    {
        w.u32v(m.cooldowns[i].ability);
        w.f32v(m.cooldowns[i].remaining);
        w.f32v(m.cooldowns[i].total);
    }
    w.f32v(m.globalCooldown);
    w.u64v(m.gold);
    const size_t nt = std::min<size_t>(m.talents.size(), 64);
    w.u8v(static_cast<u8>(nt));
    for (size_t i = 0; i < nt; ++i)
    {
        w.u32v(m.talents[i].talent);
        w.u8v(m.talents[i].rank);
    }
    w.u8v(m.respecs);
    return p;
}

std::optional<CharacterState> decodeCharacterState(std::span<const u8> p)
{
    auto r = open(p, MessageType::CharacterState);
    if (!r) return std::nullopt;
    CharacterState m;
    m.cls = r->u32v();
    m.spec = r->u32v();
    m.level = r->u8v();
    m.xp = r->u32v();
    m.xpToNext = r->u32v();
    m.flags = r->u8v();
    const u8 na = r->u8v();
    if (na > 64) return std::nullopt;
    m.abilities.resize(na);
    for (auto& a : m.abilities) a = r->u32v();
    const u8 nc = r->u8v();
    if (nc > 64) return std::nullopt;
    m.cooldowns.resize(nc);
    for (auto& c : m.cooldowns)
    {
        c.ability = r->u32v();
        c.remaining = r->f32v();
        c.total = r->f32v();
        if (!finite(c.remaining) || !finite(c.total)) return std::nullopt;
    }
    m.globalCooldown = r->f32v();
    m.gold = r->u64v();
    const u8 nt = r->u8v();
    if (nt > 64) return std::nullopt;
    m.talents.resize(nt);
    for (auto& t : m.talents)
    {
        t.talent = r->u32v();
        t.rank = r->u8v();
        if (t.rank == 0) return std::nullopt;
    }
    m.respecs = r->u8v();
    if (!finished(*r) || m.level == 0 || !finite(m.globalCooldown)) return std::nullopt;
    return m;
}

} // namespace bq::net
