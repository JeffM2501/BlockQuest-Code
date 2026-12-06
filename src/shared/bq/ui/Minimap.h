#pragma once
// Minimap tiles (Stage 6B, docs/GAME_UI.md). One top-down colour tile per 32 x 32 column, composed
// into an image around a point. GPU-free and world-free: the client paints the tiles from its
// loaded columns (client/ui/MinimapUi.cpp) and hands the composed pixels to the UI atlas.
#include "bq/core/Types.h"
#include "bq/world/WorldCoords.h"

#include <unordered_map>
#include <vector>

namespace bq::ui
{

inline constexpr i32 kMapTile = kChunkSize;

struct MapTile
{
    std::vector<u32> px; // kMapTile * kMapTile colours (0xRRGGBBAA), index z * kMapTile + x; alpha 0 = nothing there
};

class MinimapTiles
{
public:
    void set(ColumnCoord c, MapTile tile) { m_tiles[c] = std::move(tile); }
    const MapTile* find(ColumnCoord c) const;
    // Forgets tiles further than `radius` columns from `centre` (Chebyshev distance).
    void dropOutside(ColumnCoord centre, i32 radius);
    void clear() { m_tiles.clear(); }
    size_t size() const { return m_tiles.size(); }

    // w x h RGBA8 pixels centred on world (cx, cz), `blocksPerPixel` blocks to a pixel. +x is right
    // and +z is down (north up). Ground without a tile is `background`.
    void compose(float cx, float cz, float blocksPerPixel, i32 w, i32 h, u32 background, std::vector<u8>& out) const;

private:
    std::unordered_map<ColumnCoord, MapTile, ColumnCoordHash> m_tiles;
};

// Scales a colour's RGB by k (clamped), keeping its alpha.
u32 shadeColor(u32 rgba, float k);
// Blends two colours' RGB: a at t = 0, b at t = 1 (clamped). Alpha is a's.
u32 mixColor(u32 a, u32 b, float t);
// The average colour of a w x h block of RGBA8 pixels (rows `stride` pixels apart), ignoring
// transparent pixels; 0 when every pixel is transparent. Alpha is always 0xFF otherwise.
u32 averageColor(const u8* rgba, i32 stride, i32 x, i32 y, i32 w, i32 h);

} // namespace bq::ui
