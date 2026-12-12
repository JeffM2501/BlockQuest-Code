#pragma once
// World map tiles (Stage 10; docs/WORLD_MAP_AND_TRAVEL.md#the-world-map). One picture per 64 m
// fog-of-war cell, painted from the world seed (terrain, water, roads: the world preview's look),
// composed into the map window's image with unexplored cells under fog. GPU-free, so the client and
// tests share it.
#include "bq/world/Exploration.h"

#include <unordered_map>
#include <vector>

namespace bq
{
class WorldGenerator;
}

namespace bq::ui
{

inline constexpr i32 kWorldTilePx = 16;                         // pixels per side of a cell's tile
inline constexpr i32 kWorldTileMpp = kMapCell / kWorldTilePx;  // 4 m per tile pixel

struct WorldTile
{
    std::vector<u32> px; // kWorldTilePx^2 colours (0xRRGGBBAA), index z * kWorldTilePx + x
};

// The cell's picture, from the generator alone (no voxels): about a millisecond.
WorldTile paintWorldTile(const WorldGenerator& gen, MapCell c);

class WorldMapTiles
{
public:
    void set(MapCell c, WorldTile t) { m_tiles[c] = std::move(t); }
    const WorldTile* find(MapCell c) const;
    bool has(MapCell c) const { return m_tiles.contains(c); }
    size_t size() const { return m_tiles.size(); }
    void clear() { m_tiles.clear(); }

    // w x h RGBA8 pixels centred on world (cx, cz) at `mpp` metres per pixel; +x right, +z down
    // (north up). Unexplored cells are `fog`; explored ones without a tile yet are `pending`.
    void compose(const Exploration& explored, float cx, float cz, float mpp, i32 w, i32 h, u32 fog, u32 pending, std::vector<u8>& out) const;

private:
    std::unordered_map<MapCell, WorldTile, MapCellHash> m_tiles;
};

} // namespace bq::ui
