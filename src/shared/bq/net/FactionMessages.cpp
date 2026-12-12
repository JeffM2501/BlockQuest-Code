#include "bq/net/FactionMessages.h"

#include "bq/core/BinaryIO.h"

#include <algorithm>

namespace bq::net
{

Packet encode(const RepState& m)
{
    Packet p;
    BinaryWriter w(p);
    w.u8v(static_cast<u8>(MessageType::RepState));
    w.u8v(m.full ? 1 : 0);
    const size_t n = std::min(m.standings.size(), kMaxReputation);
    w.u16v(static_cast<u16>(n));
    for (size_t i = 0; i < n; ++i)
    {
        w.str(m.standings[i].faction.substr(0, 64));
        w.i32v(m.standings[i].standing);
    }
    return p;
}

std::optional<RepState> decodeRepState(std::span<const u8> packet)
{
    if (peekType(packet) != MessageType::RepState) return std::nullopt;
    BinaryReader r(packet);
    r.u8v();
    RepState m;
    const u8 full = r.u8v();
    const u16 n = r.u16v();
    if (!r.ok() || full > 1 || n > kMaxReputation) return std::nullopt;
    m.full = full == 1;
    m.standings.resize(n);
    for (auto& s : m.standings)
    {
        s.faction = r.str();
        s.standing = r.i32v();
        if (!r.ok() || s.faction.empty() || s.faction.size() > 64) return std::nullopt;
    }
    if (!r.ok() || r.remaining() != 0) return std::nullopt;
    return m;
}

} // namespace bq::net
