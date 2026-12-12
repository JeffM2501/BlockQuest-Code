#include "bq/world/Exploration.h"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace bq
{

namespace
{

i16 cellCoord(float w)
{
    const double c = std::floor(static_cast<double>(w) / kMapCell);
    return static_cast<i16>(std::clamp(c, -32768.0, 32767.0));
}

} // namespace

MapCell mapCellOf(float x, float z) { return {cellCoord(x), cellCoord(z)}; }

bool Exploration::add(MapCell c)
{
    if (m_cells.size() >= kMaxExploredCells) return false;
    return m_cells.insert(c).second;
}

std::vector<MapCell> Exploration::reveal(float x, float z, float radius)
{
    std::vector<MapCell> fresh;
    const MapCell lo = mapCellOf(x - radius, z - radius), hi = mapCellOf(x + radius, z + radius);
    const float r2 = radius * radius;
    for (int cz = lo.z; cz <= hi.z; ++cz)
        for (int cx = lo.x; cx <= hi.x; ++cx)
        {
            // The nearest point of the cell to (x, z).
            const float nx = std::clamp(x, static_cast<float>(cx * kMapCell), static_cast<float>((cx + 1) * kMapCell));
            const float nz = std::clamp(z, static_cast<float>(cz * kMapCell), static_cast<float>((cz + 1) * kMapCell));
            if ((nx - x) * (nx - x) + (nz - z) * (nz - z) > r2) continue;
            const MapCell c{static_cast<i16>(cx), static_cast<i16>(cz)};
            if (add(c)) fresh.push_back(c);
        }
    return fresh;
}

bool Exploration::visit(TownKey t)
{
    if (visited(t) || m_towns.size() >= kMaxVisitedTowns) return false;
    m_towns.push_back(t);
    return true;
}

bool Exploration::visited(TownKey t) const { return std::find(m_towns.begin(), m_towns.end(), t) != m_towns.end(); }

void Exploration::clear()
{
    m_cells.clear();
    m_towns.clear();
}

std::vector<u8> Exploration::cellsBlob() const
{
    // Sorted, so the same exploration always saves the same bytes.
    std::vector<MapCell> sorted(m_cells.begin(), m_cells.end());
    std::sort(sorted.begin(), sorted.end(), [](const MapCell& a, const MapCell& b)
    { return a.z != b.z ? a.z < b.z : a.x < b.x; });
    std::vector<u8> out;
    out.reserve(sorted.size() * 4);
    for (const MapCell& c : sorted)
        for (const i16 v : {c.x, c.z})
        {
            const u16 u = static_cast<u16>(v);
            out.push_back(static_cast<u8>(u & 0xFF));
            out.push_back(static_cast<u8>(u >> 8));
        }
    return out;
}

void Exploration::loadCells(std::span<const u8> blob)
{
    m_cells.clear();
    for (size_t i = 0; i + 4 <= blob.size(); i += 4)
    {
        const auto x = static_cast<i16>(static_cast<u16>(blob[i] | (blob[i + 1] << 8)));
        const auto z = static_cast<i16>(static_cast<u16>(blob[i + 2] | (blob[i + 3] << 8)));
        add({x, z});
    }
}

std::string Exploration::townsText() const
{
    std::string out;
    for (const TownKey& t : m_towns)
    {
        if (!out.empty()) out += ';';
        out += std::to_string(t.regionX) + "," + std::to_string(t.regionZ);
    }
    return out;
}

void Exploration::loadTowns(std::string_view text)
{
    m_towns.clear();
    while (!text.empty())
    {
        const size_t end = text.find(';');
        const std::string_view item = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        const size_t comma = item.find(',');
        if (comma == std::string_view::npos) continue;
        TownKey t;
        const auto a = std::from_chars(item.data(), item.data() + comma, t.regionX);
        const auto b = std::from_chars(item.data() + comma + 1, item.data() + item.size(), t.regionZ);
        if (a.ec != std::errc() || b.ec != std::errc() || a.ptr != item.data() + comma || b.ptr != item.data() + item.size()) continue;
        visit(t);
    }
}

} // namespace bq
