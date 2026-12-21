#include "bq/net/DungeonMessages.h"

#include "bq/core/BinaryIO.h"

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
bool finite(const glm::vec3& v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::abs(v.x) < 1e7f && std::abs(v.y) < 1e7f && std::abs(v.z) < 1e7f;
}
bool shortId(const std::string& s) { return s.size() <= 64; }

} // namespace

Packet encode(const RealmChange& m)
{
    Packet p;
    auto w = begin(p, MessageType::RealmChange);
    w.u32v(m.realm);
    w.u32v(m.tick);
    w.u8v(static_cast<u8>(m.kind));
    w.str(m.dungeonId);
    w.u64v(m.seed);
    putVec3(w, m.spawn);
    w.str(m.name);
    const size_t tagCount = std::min<size_t>(m.themeTags.size(), 16);
    w.u8v(static_cast<u8>(tagCount));
    for (size_t i = 0; i < tagCount; ++i) w.str(m.themeTags[i]);
    return p;
}

std::optional<RealmChange> decodeRealmChange(std::span<const u8> p)
{
    auto r = open(p, MessageType::RealmChange);
    if (!r) return std::nullopt;
    RealmChange m;
    m.realm = r->u32v();
    m.tick = r->u32v();
    const u8 kind = r->u8v();
    m.dungeonId = r->str();
    m.seed = r->u64v();
    m.spawn = getVec3(*r);
    m.name = r->str();
    const u8 tagCount = r->u8v();
    if (tagCount > 16) return std::nullopt;
    for (u8 i = 0; i < tagCount && r->ok(); ++i)
    {
        std::string t = r->str();
        if (!shortId(t)) return std::nullopt;
        m.themeTags.push_back(std::move(t));
    }
    if (!finished(*r) || kind > 1 || !finite(m.spawn) || !shortId(m.dungeonId) || m.name.size() > 96) return std::nullopt;
    m.kind = static_cast<RealmKind>(kind);
    if ((m.kind == RealmKind::Dungeon) == m.dungeonId.empty()) return std::nullopt;
    return m;
}

Packet encode(const PortalGroup& m)
{
    Packet p;
    auto w = begin(p, MessageType::PortalGroup);
    w.str(m.dungeonId);
    w.str(m.name);
    w.f32v(m.countdown);
    w.u8v(m.members);
    w.u8v(m.maxMembers);
    w.u8v(static_cast<u8>((m.heroic ? 1 : 0) | (m.canHeroic ? 2 : 0)));
    return p;
}

std::optional<PortalGroup> decodePortalGroup(std::span<const u8> p)
{
    auto r = open(p, MessageType::PortalGroup);
    if (!r) return std::nullopt;
    PortalGroup m;
    m.dungeonId = r->str();
    m.name = r->str();
    m.countdown = r->f32v();
    m.members = r->u8v();
    m.maxMembers = r->u8v();
    const u8 flags = r->u8v();
    m.heroic = (flags & 1) != 0;
    m.canHeroic = (flags & 2) != 0;
    if (!finished(*r) || flags > 3 || !shortId(m.dungeonId) || m.name.size() > 96 || !std::isfinite(m.countdown) || m.countdown > 600.0f || m.members > m.maxMembers)
        return std::nullopt;
    return m;
}

Packet encode(const EncounterState& m)
{
    Packet p;
    auto w = begin(p, MessageType::EncounterState);
    w.u16v(m.boss);
    w.u8v(m.phase);
    w.u8v(static_cast<u8>((m.sealed ? 1 : 0) | (m.cleared ? 2 : 0)));
    w.str(m.name);
    return p;
}

std::optional<EncounterState> decodeEncounterState(std::span<const u8> p)
{
    auto r = open(p, MessageType::EncounterState);
    if (!r) return std::nullopt;
    EncounterState m;
    m.boss = r->u16v();
    m.phase = r->u8v();
    const u8 flags = r->u8v();
    m.name = r->str();
    if (!finished(*r) || flags > 3 || m.phase > 16 || m.name.size() > 96) return std::nullopt;
    m.sealed = flags & 1;
    m.cleared = flags & 2;
    return m;
}

Packet encode(const CreatureYell& m)
{
    Packet p;
    auto w = begin(p, MessageType::CreatureYell);
    w.u16v(m.creature);
    w.str(m.text.size() > kMaxYellLength ? m.text.substr(0, kMaxYellLength) : m.text);
    return p;
}

std::optional<CreatureYell> decodeCreatureYell(std::span<const u8> p)
{
    auto r = open(p, MessageType::CreatureYell);
    if (!r) return std::nullopt;
    CreatureYell m;
    m.creature = r->u16v();
    m.text = r->str();
    if (!finished(*r) || m.creature == 0 || m.text.size() > kMaxYellLength) return std::nullopt;
    return m;
}

Packet encode(const DebugPath& m)
{
    Packet p;
    auto w = begin(p, MessageType::DebugPath);
    w.u16v(m.creature);
    const size_t n = std::min(m.points.size(), kMaxDebugPathPoints);
    w.u8v(static_cast<u8>(n));
    for (size_t i = 0; i < n; ++i) putVec3(w, m.points[i]);
    return p;
}

std::optional<DebugPath> decodeDebugPath(std::span<const u8> p)
{
    auto r = open(p, MessageType::DebugPath);
    if (!r) return std::nullopt;
    DebugPath m;
    m.creature = r->u16v();
    const u8 n = r->u8v();
    if (n > kMaxDebugPathPoints) return std::nullopt;
    for (u8 i = 0; i < n && r->ok(); ++i)
    {
        m.points.push_back(getVec3(*r));
        if (!finite(m.points.back())) return std::nullopt;
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

} // namespace bq::net
