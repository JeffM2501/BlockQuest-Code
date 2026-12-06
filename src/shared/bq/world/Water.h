#pragma once
// Water levels in the voxel bits (docs/WATER.md, ADR-0028). A liquid voxel's shape says its level:
//   Full                     level 0, a source (generated lakes and streams, stamp water)
//   Partial 75 / 50 / 25 %   level 1 / 2 / 3, flowing water that many cells from its feed
//   Ramp / InnerCorner /     a source whose surface slopes down to water one block lower: the
//   OuterCorner              top cell at a one-block step in a stream (corners low on that side)
// Flowing water with water directly above it is a fall and fills its whole cell.
#include "bq/schema/Voxel.h"
#include "bq/world/VoxelShapes.h"

#include <algorithm>
#include <array>

namespace bq::water
{

inline constexpr int kMaxLevel = 3;          // flowing water spreads at most 3 cells from its feed
inline constexpr float kSourceTop = 0.875f;  // a source's surface sits 1/8 m under the block top

// 0 for a source, 1..3 for flowing water (call only on liquid voxels).
inline int level(Voxel v)
{
    if (v.shape() != VoxelShape::Partial) return 0;
    switch (v.height())
    {
        case HeightLevel::Quarter: return 3;
        case HeightLevel::Half: return 2;
        case HeightLevel::ThreeQuarter: return 1;
        default: return 0;
    }
}

inline bool isSource(Voxel v) { return level(v) == 0; }

inline Voxel make(MaterialId material, int lvl)
{
    if (lvl <= 0) return Voxel::make(material, VoxelShape::Full);
    const HeightLevel h = lvl == 1 ? HeightLevel::ThreeQuarter : lvl == 2 ? HeightLevel::Half :
                                                                            HeightLevel::Quarter;
    return Voxel::make(material, VoxelShape::Partial, h);
}

// Surface height inside the cell in 1/8 m (the mesher's unit): 8 under more water (a fall),
// 7 for a source, then 5 / 3 / 1 for levels 1 / 2 / 3.
inline int topEighths(Voxel v, bool waterAbove)
{
    if (waterAbove) return 8;
    const int l = level(v);
    return l == 0 ? 7 : std::max(1, 7 - 2 * l);
}

inline float topMetres(Voxel v, bool waterAbove) { return static_cast<float>(topEighths(v, waterAbove)) * 0.125f; }

// A sloped source (a ramp or corner shape): its high corners sit at a source's 7/8 and its low
// corners at -1/8, level with the surface of the water one block down.
inline bool sloped(Voxel v)
{
    const VoxelShape s = v.shape();
    return s == VoxelShape::Ramp || s == VoxelShape::InnerCorner || s == VoxelShape::OuterCorner;
}

// The surface's corner heights in 1/8 m, index x + 2 * z (as ShapeGeom). Water over a sloped
// source fills its cell except where the slope dips below it.
inline std::array<int, 4> cornerEighths(Voxel v, bool waterAbove, Voxel above)
{
    std::array<int, 4> e{};
    if (waterAbove)
    {
        e.fill(8);
        if (sloped(above))
        {
            const ShapeGeom g = shapeGeom(above);
            for (size_t k = 0; k < 4; ++k) e[k] = std::min(8, 8 + 2 * g.h[k] - 1);
        }
        return e;
    }
    if (!sloped(v))
    {
        e.fill(topEighths(v, false));
        return e;
    }
    const ShapeGeom g = shapeGeom(v);
    for (size_t k = 0; k < 4; ++k) e[k] = 2 * g.h[k] - 1;
    return e;
}

// The surface height (metres above the cell's floor) at (fx, fz) inside the cell.
inline float surfaceMetres(Voxel v, bool waterAbove, float fx, float fz)
{
    if (waterAbove || !sloped(v)) return topMetres(v, waterAbove);
    return surfaceHeight(shapeGeom(v), fx, fz) - 0.125f;
}

// The source to put in the top cell of a one-block step: `lowCorners` has bit k set for each
// corner (index x + 2 * z) that dips to the water below. Full when no shape fits (no corners
// low, all four, or two opposite ones).
inline Voxel slopedSource(MaterialId material, unsigned lowCorners)
{
    for (VoxelShape s : {VoxelShape::Ramp, VoxelShape::InnerCorner, VoxelShape::OuterCorner})
        for (int o = 0; o < 4; ++o)
        {
            const Voxel v = Voxel::make(material, s, HeightLevel::Full, static_cast<Orientation>(o));
            const ShapeGeom g = shapeGeom(v);
            unsigned mask = 0;
            for (unsigned k = 0; k < 4; ++k)
                if (g.h[k] == 0) mask |= 1u << k;
            if (mask == lowCorners) return v;
        }
    return make(material, 0);
}

} // namespace bq::water
