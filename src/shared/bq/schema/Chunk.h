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

namespace bq
{

inline constexpr i32 kChunkSize = 32;
inline constexpr i32 kChunkVolume = kChunkSize * kChunkSize * kChunkSize;
inline constexpr u16 kChunkFormatVersion = 1;

struct ChunkCoord
{
    i32 x = 0, y = 0, z = 0;
    friend constexpr bool operator==(ChunkCoord, ChunkCoord) = default;
};

enum class ChunkCompression : u8 { Raw = 0, Rle = 1 };

// Storage is compact: a uniform chunk (all air, all stone) holds one value; otherwise voxels are
// stored as u8 indices into a palette of up to 256 distinct values, falling back to raw u32s.
// A typical terrain chunk costs ~32 KB instead of 128 KB. The wire/disk format is unaffected.
class Chunk
{
public:
    explicit Chunk(ChunkCoord coord = {}, Voxel fillWith = Voxel::air()) : m_coord(coord), m_uniform(fillWith) {}
    // Builds a chunk from kChunkVolume voxels in index order, choosing the smallest storage.
    static Chunk fromVoxels(ChunkCoord coord, std::span<const Voxel> voxels);

    static constexpr i32 index(i32 x, i32 y, i32 z) { return x + z * kChunkSize + y * kChunkSize * kChunkSize; }
    static constexpr bool inBounds(i32 x, i32 y, i32 z)
    {
        return x >= 0 && y >= 0 && z >= 0 && x < kChunkSize && y < kChunkSize && z < kChunkSize;
    }

    Voxel get(i32 x, i32 y, i32 z) const { return at(index(x, y, z)); }
    Voxel at(i32 i) const
    {
        if (!m_raw.empty()) return m_raw[static_cast<size_t>(i)];
        if (!m_indices.empty()) return m_palette[m_indices[static_cast<size_t>(i)]];
        return m_uniform;
    }
    void set(i32 x, i32 y, i32 z, Voxel v);
    void fill(Voxel v);

    bool isUniform() const { return m_raw.empty() && m_indices.empty(); }
    Voxel uniformValue() const { return m_uniform; }
    // True if every voxel is air.
    bool isEmpty() const { return isUniform() && m_uniform.isEmpty(); }

    void copyTo(std::span<Voxel> out) const; // out.size() must be kChunkVolume
    std::vector<Voxel> toVector() const;
    size_t memoryBytes() const;
    // FNV-1a over the voxel bits in index order. Depends only on content (not the coordinate or the
    // storage mode), so server and client hashes of the same voxels always match.
    u64 contentHash() const;

    ChunkCoord coord() const { return m_coord; }

    std::vector<u8> serialize(ChunkCompression compression = ChunkCompression::Rle) const;
    static std::optional<Chunk> deserialize(std::span<const u8> data);

private:
    void toRaw();

    ChunkCoord m_coord;
    Voxel m_uniform;
    std::vector<Voxel> m_palette;
    std::vector<u8> m_indices;
    std::vector<Voxel> m_raw;
};

} // namespace bq
