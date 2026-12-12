#include "bq/net/MapMessages.h"

#include "bq/core/BinaryIO.h"

#include <algorithm>
#include <cmath>

namespace bq::net
{

void MapView::apply(const MapState& m)
{
    if (m.full)
    {
        explored.clear();
        have = true;
    }
    for (const MapCell& c : m.cells) explored.add(c);
    for (const TownKey& t : m.towns) explored.visit(t);
    hasBind = m.hasBind;
    bindX = m.bindX;
    bindZ = m.bindZ;
    bindName = m.bindName;
}

Packet encode(const MapState& m)
{
    Packet p;
    BinaryWriter w(p);
    w.u8v(static_cast<u8>(MessageType::MapState));
    w.u8v(m.full ? 1 : 0);
    const size_t nc = std::min(m.cells.size(), kMaxMapCellsPerMessage);
    w.u16v(static_cast<u16>(nc));
    for (size_t i = 0; i < nc; ++i)
    {
        w.u16v(static_cast<u16>(m.cells[i].x));
        w.u16v(static_cast<u16>(m.cells[i].z));
    }
    const size_t nt = std::min(m.towns.size(), kMaxVisitedTowns);
    w.u16v(static_cast<u16>(nt));
    for (size_t i = 0; i < nt; ++i)
    {
        w.i32v(m.towns[i].regionX);
        w.i32v(m.towns[i].regionZ);
    }
    w.u8v(m.hasBind ? 1 : 0);
    if (m.hasBind)
    {
        w.f32v(m.bindX);
        w.f32v(m.bindZ);
        w.str(m.bindName.substr(0, 64));
    }
    return p;
}

std::optional<MapState> decodeMapState(std::span<const u8> packet)
{
    if (peekType(packet) != MessageType::MapState) return std::nullopt;
    BinaryReader r(packet);
    r.u8v();
    MapState m;
    const u8 full = r.u8v();
    const u16 nc = r.u16v();
    if (!r.ok() || full > 1 || nc > kMaxMapCellsPerMessage) return std::nullopt;
    m.full = full == 1;
    m.cells.resize(nc);
    for (auto& c : m.cells)
    {
        c.x = static_cast<i16>(r.u16v());
        c.z = static_cast<i16>(r.u16v());
    }
    const u16 nt = r.u16v();
    if (!r.ok() || nt > kMaxVisitedTowns) return std::nullopt;
    m.towns.resize(nt);
    for (auto& t : m.towns)
    {
        t.regionX = r.i32v();
        t.regionZ = r.i32v();
    }
    const u8 bind = r.u8v();
    if (!r.ok() || bind > 1) return std::nullopt;
    m.hasBind = bind == 1;
    if (m.hasBind)
    {
        m.bindX = r.f32v();
        m.bindZ = r.f32v();
        m.bindName = r.str();
        if (!r.ok() || !std::isfinite(m.bindX) || !std::isfinite(m.bindZ) || m.bindName.size() > 64) return std::nullopt;
    }
    if (!r.ok() || r.remaining() != 0) return std::nullopt;
    return m;
}

Packet encode(const CaravanState& m)
{
    Packet p;
    BinaryWriter w(p);
    w.u8v(static_cast<u8>(MessageType::CaravanState));
    w.u16v(m.master);
    w.str(m.from.substr(0, 64));
    const size_t n = m.master ? std::min(m.destinations.size(), kMaxCaravanDestinations) : 0;
    w.u16v(static_cast<u16>(n));
    for (size_t i = 0; i < n; ++i)
    {
        const auto& d = m.destinations[i];
        w.i32v(d.town.regionX);
        w.i32v(d.town.regionZ);
        w.str(d.name.substr(0, 64));
        w.u32v(d.fee);
        w.u32v(d.metres);
    }
    return p;
}

std::optional<CaravanState> decodeCaravanState(std::span<const u8> packet)
{
    if (peekType(packet) != MessageType::CaravanState) return std::nullopt;
    BinaryReader r(packet);
    r.u8v();
    CaravanState m;
    m.master = r.u16v();
    m.from = r.str();
    const u16 n = r.u16v();
    if (!r.ok() || m.from.size() > 64 || n > kMaxCaravanDestinations || (!m.master && n)) return std::nullopt;
    m.destinations.resize(n);
    for (auto& d : m.destinations)
    {
        d.town.regionX = r.i32v();
        d.town.regionZ = r.i32v();
        d.name = r.str();
        d.fee = r.u32v();
        d.metres = r.u32v();
        if (!r.ok() || d.name.size() > 64) return std::nullopt;
    }
    if (!r.ok() || r.remaining() != 0) return std::nullopt;
    return m;
}

} // namespace bq::net
