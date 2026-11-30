#pragma once
// Compact per-voxel encoding (32 bits). See docs/SCHEMAS.md.
//
//   bits  0..11  material id      (4096 materials; 0 = air)
//   bits 12..14  shape            (Empty, Full, Partial, Ramp, InnerCorner, OuterCorner)
//   bits 15..16  height level     (0=25%, 1=50%, 2=75%, 3=100%) — used by Partial
//   bits 17..18  orientation      (N, E, S, W) — used by ramps
//   bits 19..31  reserved         (future: flags, light, damage)
#include "bq/core/Types.h"

namespace bq {

enum class VoxelShape : u8 { Empty = 0, Full = 1, Partial = 2, Ramp = 3, InnerCorner = 4, OuterCorner = 5 };
enum class HeightLevel : u8 { Quarter = 0, Half = 1, ThreeQuarter = 2, Full = 3 };
enum class Orientation : u8 { North = 0, East = 1, South = 2, West = 3 };

using MaterialId = u16;

inline constexpr u32 kMaterialBits = 12, kShapeBits = 3, kHeightBits = 2, kOrientBits = 2;
inline constexpr u32 kMaterialShift = 0;
inline constexpr u32 kShapeShift = kMaterialShift + kMaterialBits;
inline constexpr u32 kHeightShift = kShapeShift + kShapeBits;
inline constexpr u32 kOrientShift = kHeightShift + kHeightBits;
inline constexpr u32 kUsedBits = kOrientShift + kOrientBits;
inline constexpr MaterialId kMaxMaterial = (1u << kMaterialBits) - 1;
static_assert(kUsedBits == 19, "voxel layout changed: bump chunk format version");

struct Voxel {
    u32 bits = 0;

    static constexpr Voxel make(MaterialId material, VoxelShape shape = VoxelShape::Full,
                                HeightLevel height = HeightLevel::Full,
                                Orientation orient = Orientation::North) {
        return Voxel{(static_cast<u32>(material & kMaxMaterial) << kMaterialShift) |
                     (static_cast<u32>(shape) << kShapeShift) |
                     (static_cast<u32>(height) << kHeightShift) |
                     (static_cast<u32>(orient) << kOrientShift)};
    }
    static constexpr Voxel air() { return Voxel{0}; }

    constexpr MaterialId material() const { return static_cast<MaterialId>((bits >> kMaterialShift) & kMaxMaterial); }
    constexpr VoxelShape shape() const { return static_cast<VoxelShape>((bits >> kShapeShift) & 0x7u); }
    constexpr HeightLevel height() const { return static_cast<HeightLevel>((bits >> kHeightShift) & 0x3u); }
    constexpr Orientation orientation() const { return static_cast<Orientation>((bits >> kOrientShift) & 0x3u); }
    constexpr bool isEmpty() const { return shape() == VoxelShape::Empty; }

    // Top surface height in metres within the 1 m cell (for Partial; Full = 1.0).
    constexpr float topHeight() const {
        switch (shape()) {
            case VoxelShape::Empty: return 0.0f;
            case VoxelShape::Partial: return 0.25f * (static_cast<float>(height()) + 1.0f);
            default: return 1.0f;
        }
    }

    friend constexpr bool operator==(Voxel, Voxel) = default;
};
static_assert(sizeof(Voxel) == 4);

} // namespace bq
