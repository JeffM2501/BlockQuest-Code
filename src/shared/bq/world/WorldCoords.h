#pragma once
// World <-> chunk coordinate helpers. All floor correctly for negative coordinates.
#include "bq/core/Types.h"
#include "bq/schema/Chunk.h"
#include "bq/schema/Voxel.h"

#include <cmath>
#include <functional>

namespace bq
{

// Vertical extent of the world, in chunk rows (inclusive). -2..5 = -64 m .. +192 m.
inline constexpr i32 kMinChunkY = -2;
inline constexpr i32 kMaxChunkY = 5;
inline constexpr i32 kChunkRows = kMaxChunkY - kMinChunkY + 1;
inline constexpr i32 kWorldMinY = kMinChunkY * kChunkSize;
inline constexpr i32 kWorldMaxY = (kMaxChunkY + 1) * kChunkSize; // exclusive

constexpr i32 floorDiv(i32 a, i32 b) { return (a >= 0) ? a / b : -((-a + b - 1) / b); }
constexpr i32 floorMod(i32 a, i32 b) { return a - floorDiv(a, b) * b; }
inline i32 floorToInt(float v) { return static_cast<i32>(std::floor(v)); }

constexpr ChunkCoord chunkOf(i32 wx, i32 wy, i32 wz)
{
    return {floorDiv(wx, kChunkSize), floorDiv(wy, kChunkSize), floorDiv(wz, kChunkSize)};
}
constexpr i32 localOf(i32 w) { return floorMod(w, kChunkSize); }

struct ChunkCoordHash
{
    size_t operator()(ChunkCoord c) const noexcept
    {
        u64 h = static_cast<u64>(static_cast<u32>(c.x)) * 0x9E3779B97F4A7C15ull;
        h ^= static_cast<u64>(static_cast<u32>(c.y)) * 0xC2B2AE3D27D4EB4Full + (h << 6) + (h >> 2);
        h ^= static_cast<u64>(static_cast<u32>(c.z)) * 0x165667B19E3779F9ull + (h << 6) + (h >> 2);
        return static_cast<size_t>(h);
    }
};

// 2D column key (chunk x/z).
struct ColumnCoord
{
    i32 x = 0, z = 0;
    friend constexpr bool operator==(ColumnCoord, ColumnCoord) = default;
};
struct ColumnCoordHash
{
    size_t operator()(ColumnCoord c) const noexcept
    {
        return ChunkCoordHash{}(ChunkCoord{c.x, 0, c.z});
    }
};

class ExtraColliderSource;

// Read-only voxel access in world coordinates. Implemented by the client's chunk store, the
// server's world, and small in-memory grids in tests.
class VoxelSampler
{
public:
    virtual ~VoxelSampler() = default;
    virtual Voxel voxelAt(i32 wx, i32 wy, i32 wz) const = 0;
    // Optional non-voxel collision volumes (e.g. stamp decoration colliders).
    virtual const ExtraColliderSource* extraColliders() const { return nullptr; }
};

} // namespace bq
