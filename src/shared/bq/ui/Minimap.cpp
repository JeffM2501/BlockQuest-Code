#include "bq/ui/Minimap.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace bq::ui
{

const MapTile* MinimapTiles::find(ColumnCoord c) const
{
    const auto it = m_tiles.find(c);
    return it == m_tiles.end() ? nullptr : &it->second;
}

void MinimapTiles::dropOutside(ColumnCoord centre, i32 radius)
{
    std::erase_if(m_tiles, [&](const auto& kv)
    { return std::abs(kv.first.x - centre.x) > radius || std::abs(kv.first.z - centre.z) > radius; });
}

void MinimapTiles::compose(float cx, float cz, float bpp, i32 w, i32 h, u32 background, std::vector<u8>& out) const
{
    out.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    ColumnCoord lastCoord{INT32_MIN, INT32_MIN};
    const MapTile* last = nullptr;
    for (i32 py = 0; py < h; ++py)
    {
        const i32 wz = static_cast<i32>(std::floor(cz + (static_cast<float>(py) + 0.5f - static_cast<float>(h) * 0.5f) * bpp));
        for (i32 px = 0; px < w; ++px)
        {
            const i32 wx = static_cast<i32>(std::floor(cx + (static_cast<float>(px) + 0.5f - static_cast<float>(w) * 0.5f) * bpp));
            const ColumnCoord c{floorDiv(wx, kMapTile), floorDiv(wz, kMapTile)};
            if (c.x != lastCoord.x || c.z != lastCoord.z)
            {
                lastCoord = c;
                last = find(c);
            }
            u32 col = background;
            if (last)
                if (const u32 t = last->px[static_cast<size_t>((wz - c.z * kMapTile) * kMapTile + (wx - c.x * kMapTile))]; t & 0xFFu) col = t;
            u8* o = &out[(static_cast<size_t>(py) * static_cast<size_t>(w) + static_cast<size_t>(px)) * 4];
            o[0] = static_cast<u8>(col >> 24);
            o[1] = static_cast<u8>(col >> 16);
            o[2] = static_cast<u8>(col >> 8);
            o[3] = static_cast<u8>(col);
        }
    }
}

u32 shadeColor(u32 rgba, float k)
{
    auto ch = [&](int shift)
    { return static_cast<u32>(std::clamp(static_cast<float>((rgba >> shift) & 0xFFu) * k, 0.0f, 255.0f)) << shift; };
    return ch(24) | ch(16) | ch(8) | (rgba & 0xFFu);
}

u32 mixColor(u32 a, u32 b, float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    auto ch = [&](int shift)
    {
        const float va = static_cast<float>((a >> shift) & 0xFFu), vb = static_cast<float>((b >> shift) & 0xFFu);
        return static_cast<u32>(std::lround(va + (vb - va) * t)) << shift;
    };
    return ch(24) | ch(16) | ch(8) | (a & 0xFFu);
}

u32 averageColor(const u8* rgba, i32 stride, i32 x, i32 y, i32 w, i32 h)
{
    double r = 0, g = 0, b = 0, n = 0;
    for (i32 j = y; j < y + h; ++j)
        for (i32 i = x; i < x + w; ++i)
        {
            const u8* p = &rgba[(static_cast<size_t>(j) * static_cast<size_t>(stride) + static_cast<size_t>(i)) * 4];
            const double a = p[3] / 255.0;
            r += p[0] * a;
            g += p[1] * a;
            b += p[2] * a;
            n += a;
        }
    if (n <= 0.0) return 0;
    auto c = [&](double v)
    { return static_cast<u32>(std::clamp(v / n + 0.5, 0.0, 255.0)); };
    return c(r) << 24 | c(g) << 16 | c(b) << 8 | 0xFFu;
}

} // namespace bq::ui
