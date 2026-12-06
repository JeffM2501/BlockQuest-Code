#pragma once
// Water levels in the voxel bits (docs/WATER.md, ADR-0028). A liquid voxel's shape says its level:
//   Full                     level 0, a source (generated lakes and streams, stamp water)
//   Partial 75 / 50 / 25 %   level 1 / 2 / 3, flowing water that many cells from its feed
// Flowing water with water directly above it is a fall and fills its whole cell.
#include "bq/schema/Voxel.h"

#include <algorithm>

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

} // namespace bq::water
