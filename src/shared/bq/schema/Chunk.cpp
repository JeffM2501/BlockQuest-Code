#include "bq/schema/Chunk.h"

#include "bq/core/BinaryIO.h"

#include <algorithm>

namespace bq {

std::vector<u8> Chunk::serialize(ChunkCompression compression) const {
    std::vector<u8> out;
    out.reserve(compression == ChunkCompression::Raw ? 4 * kChunkVolume + 32 : 256);
    BinaryWriter w(out);
    w.magic("BQCH");
    w.u16v(kChunkFormatVersion);
    w.u16v(0);
    w.i32v(m_coord.x);
    w.i32v(m_coord.y);
    w.i32v(m_coord.z);
    w.u8v(static_cast<u8>(compression));

    if (compression == ChunkCompression::Raw) {
        for (Voxel v : m_voxels) w.u32v(v.bits);
        return out;
    }

    // RLE: runs of identical voxels, max 65536 per run.
    std::vector<std::pair<u16, u32>> runs;
    size_t i = 0;
    while (i < m_voxels.size()) {
        const u32 bits = m_voxels[i].bits;
        size_t len = 1;
        while (i + len < m_voxels.size() && m_voxels[i + len].bits == bits && len < 65536) ++len;
        runs.emplace_back(static_cast<u16>(len - 1), bits);
        i += len;
    }
    w.u32v(static_cast<u32>(runs.size()));
    for (auto [lenMinus1, bits] : runs) {
        w.u16v(lenMinus1);
        w.u32v(bits);
    }
    return out;
}

std::optional<Chunk> Chunk::deserialize(std::span<const u8> data) {
    BinaryReader r(data);
    if (!r.expectMagic("BQCH")) return std::nullopt;
    if (r.u16v() != kChunkFormatVersion) return std::nullopt;
    r.u16v(); // flags
    ChunkCoord c;
    c.x = r.i32v();
    c.y = r.i32v();
    c.z = r.i32v();
    const auto compression = static_cast<ChunkCompression>(r.u8v());
    if (!r.ok()) return std::nullopt;

    Chunk chunk(c);
    if (compression == ChunkCompression::Raw) {
        for (auto& v : chunk.m_voxels) v.bits = r.u32v();
    } else if (compression == ChunkCompression::Rle) {
        const u32 runCount = r.u32v();
        size_t pos = 0;
        for (u32 k = 0; k < runCount && r.ok(); ++k) {
            const size_t len = static_cast<size_t>(r.u16v()) + 1;
            const u32 bits = r.u32v();
            if (pos + len > chunk.m_voxels.size()) return std::nullopt;
            std::fill_n(chunk.m_voxels.begin() + static_cast<std::ptrdiff_t>(pos), len, Voxel{bits});
            pos += len;
        }
        if (pos != chunk.m_voxels.size()) return std::nullopt;
    } else {
        return std::nullopt;
    }
    if (!r.ok()) return std::nullopt;
    return chunk;
}

} // namespace bq
