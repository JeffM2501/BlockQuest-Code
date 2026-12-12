#include "bq/ui/WorldMapTiles.h"

#include "bq/worldgen/WorldPreview.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace bq::ui
{

WorldTile paintWorldTile(const WorldGenerator& gen, MapCell c)
{
    const i32 half = kMapCell / 2;
    const PreviewImage img = renderWorldPreview(gen, c.x * kMapCell + half, c.z * kMapCell + half, half, kWorldTileMpp);
    WorldTile t;
    t.px.resize(static_cast<size_t>(kWorldTilePx * kWorldTilePx), 0x000000FFu);
    for (i32 i = 0; i < kWorldTilePx * kWorldTilePx && i < img.width * img.height; ++i)
    {
        const u8* p = &img.rgb[static_cast<size_t>(i) * 3];
        t.px[static_cast<size_t>(i)] = (static_cast<u32>(p[0]) << 24) | (static_cast<u32>(p[1]) << 16) | (static_cast<u32>(p[2]) << 8) | 0xFFu;
    }
    return t;
}

const WorldTile* WorldMapTiles::find(MapCell c) const
{
    const auto it = m_tiles.find(c);
    return it == m_tiles.end() ? nullptr : &it->second;
}

void WorldMapTiles::compose(const Exploration& explored, float cx, float cz, float mpp, i32 w, i32 h, u32 fog, u32 pending,
    std::vector<u8>& out) const
{
    out.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    auto put = [&](size_t i, u32 c)
    {
        out[i * 4 + 0] = static_cast<u8>(c >> 24);
        out[i * 4 + 1] = static_cast<u8>(c >> 16);
        out[i * 4 + 2] = static_cast<u8>(c >> 8);
        out[i * 4 + 3] = static_cast<u8>(c);
    };
    const float x0 = cx - static_cast<float>(w) * 0.5f * mpp, z0 = cz - static_cast<float>(h) * 0.5f * mpp;
    for (i32 py = 0; py < h; ++py)
    {
        const float wz = z0 + (static_cast<float>(py) + 0.5f) * mpp;
        // Neighbouring pixels share a cell: look it up again only when the cell changes.
        MapCell last{INT16_MIN, INT16_MIN};
        bool lastExplored = false;
        const WorldTile* lastTile = nullptr;
        for (i32 px = 0; px < w; ++px)
        {
            const float wx = x0 + (static_cast<float>(px) + 0.5f) * mpp;
            const MapCell c = mapCellOf(wx, wz);
            if (!(c == last))
            {
                last = c;
                lastExplored = explored.explored(c);
                lastTile = lastExplored ? find(c) : nullptr;
            }
            const size_t i = static_cast<size_t>(py) * static_cast<size_t>(w) + static_cast<size_t>(px);
            if (!lastExplored) put(i, fog);
            else if (!lastTile) put(i, pending);
            else
            {
                const i32 tx = std::clamp(static_cast<i32>(std::floor((wx - static_cast<float>(c.x) * kMapCell) / kWorldTileMpp)), 0, kWorldTilePx - 1);
                const i32 tz = std::clamp(static_cast<i32>(std::floor((wz - static_cast<float>(c.z) * kMapCell) / kWorldTileMpp)), 0, kWorldTilePx - 1);
                put(i, lastTile->px[static_cast<size_t>(tz * kWorldTilePx + tx)]);
            }
        }
    }
}

} // namespace bq::ui
