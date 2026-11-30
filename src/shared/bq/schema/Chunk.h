#pragma once
// 32x32x32 voxel chunk. Index order: x + z*32 + y*32*32 (y-major so horizontal slices are contiguous).
//
// Binary format ("BQCH"), see docs/SCHEMAS.md:
//   magic "BQCH", u16 version, u16 flags, i32 cx, i32 cy, i32 cz, u8 compression, payload
//   compression 0 = raw: 32768 x u32 voxel bits
//   compression 1 = RLE: u32 runCount, runs[] { u16 length-1, u32 bits }
#include "bq/core/Types.h"
#include "bq/schema/Voxel.h"

#include <algorithm>
#include <optional>
#include <span>
#include <vector>

namespace bq {

inline constexpr i32 kChunkSize = 32;
inline constexpr i32 kChunkVolume = kChunkSize * kChunkSize * kChunkSize;
inline constexpr u16 kChunkFormatVersion = 1;

struct ChunkCoord {
    i32 x = 0, y = 0, z = 0;
    friend constexpr bool operator==(ChunkCoord, ChunkCoord) = default;
};

enum class ChunkCompression : u8 { Raw = 0, Rle = 1 };

class Chunk {
public:
    explicit Chunk(ChunkCoord coord = {}) : m_coord(coord), m_voxels(kChunkVolume) {}

    static constexpr i32 index(i32 x, i32 y, i32 z) { return x + z * kChunkSize + y * kChunkSize * kChunkSize; }
    static constexpr bool inBounds(i32 x, i32 y, i32 z) {
        return x >= 0 && y >= 0 && z >= 0 && x < kChunkSize && y < kChunkSize && z < kChunkSize;
    }

    Voxel get(i32 x, i32 y, i32 z) const { return m_voxels[static_cast<size_t>(index(x, y, z))]; }
    void set(i32 x, i32 y, i32 z, Voxel v) { m_voxels[static_cast<size_t>(index(x, y, z))] = v; }
    void fill(Voxel v) { std::fill(m_voxels.begin(), m_voxels.end(), v); }

    ChunkCoord coord() const { return m_coord; }
    std::span<const Voxel> voxels() const { return m_voxels; }

    std::vector<u8> serialize(ChunkCompression compression = ChunkCompression::Rle) const;
    static std::optional<Chunk> deserialize(std::span<const u8> data);

private:
    ChunkCoord m_coord;
    std::vector<Voxel> m_voxels;
};

} // namespace bq
