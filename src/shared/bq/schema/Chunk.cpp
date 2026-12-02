#include "bq/schema/Chunk.h"

#include "bq/core/BinaryIO.h"

#include <algorithm>

namespace bq
{

Chunk Chunk::fromVoxels(ChunkCoord coord, std::span<const Voxel> voxels)
{
    Chunk c(coord, voxels.empty() ? Voxel::air() : voxels[0]);
    if (voxels.size() != static_cast<size_t>(kChunkVolume)) return c;
    // Build a palette; bail out to raw storage if it grows past 256 entries.
    std::vector<Voxel> palette;
    palette.reserve(16);
    std::vector<u8> indices(static_cast<size_t>(kChunkVolume));
    u32 lastBits = voxels[0].bits;
    u8 lastIndex = 0;
    palette.push_back(voxels[0]);
    for (size_t i = 0; i < voxels.size(); ++i)
    {
        const u32 bits = voxels[i].bits;
        if (bits != lastBits)
        {
            auto it = std::find(palette.begin(), palette.end(), voxels[i]);
            if (it == palette.end())
            {
                if (palette.size() == 256)
                {
                    c.m_raw.assign(voxels.begin(), voxels.end());
                    return c;
                }
                palette.push_back(voxels[i]);
                it = palette.end() - 1;
            }
            lastBits = bits;
            lastIndex = static_cast<u8>(it - palette.begin());
        }
        indices[i] = lastIndex;
    }
    if (palette.size() == 1) return c; // uniform
    c.m_palette = std::move(palette);
    c.m_indices = std::move(indices);
    return c;
}

void Chunk::set(i32 x, i32 y, i32 z, Voxel v)
{
    const size_t i = static_cast<size_t>(index(x, y, z));
    if (!m_raw.empty())
    {
        m_raw[i] = v;
        return;
    }
    if (m_indices.empty())
    {
        if (v == m_uniform) return;
        m_palette = {m_uniform, v};
        m_indices.assign(static_cast<size_t>(kChunkVolume), 0);
        m_indices[i] = 1;
        return;
    }
    auto it = std::find(m_palette.begin(), m_palette.end(), v);
    if (it != m_palette.end())
    {
        m_indices[i] = static_cast<u8>(it - m_palette.begin());
        return;
    }
    if (m_palette.size() < 256)
    {
        m_palette.push_back(v);
        m_indices[i] = static_cast<u8>(m_palette.size() - 1);
        return;
    }
    toRaw();
    m_raw[i] = v;
}

void Chunk::fill(Voxel v)
{
    m_uniform = v;
    m_palette.clear();
    m_indices.clear();
    m_raw.clear();
}

void Chunk::toRaw()
{
    std::vector<Voxel> raw(static_cast<size_t>(kChunkVolume));
    copyTo(raw);
    m_raw = std::move(raw);
    m_palette.clear();
    m_indices.clear();
}

void Chunk::copyTo(std::span<Voxel> out) const
{
    if (out.size() < static_cast<size_t>(kChunkVolume)) return;
    if (!m_raw.empty())
    {
        std::copy(m_raw.begin(), m_raw.end(), out.begin());
    }
    else if (!m_indices.empty())
    {
        for (size_t i = 0; i < m_indices.size(); ++i) out[i] = m_palette[m_indices[i]];
    }
    else
    {
        std::fill_n(out.begin(), kChunkVolume, m_uniform);
    }
}

std::vector<Voxel> Chunk::toVector() const
{
    std::vector<Voxel> v(static_cast<size_t>(kChunkVolume));
    copyTo(v);
    return v;
}

size_t Chunk::memoryBytes() const
{
    return sizeof(Chunk) + m_raw.capacity() * sizeof(Voxel) + m_indices.capacity() + m_palette.capacity() * sizeof(Voxel);
}

u64 Chunk::contentHash() const
{
    u64 h = 0xcbf29ce484222325ull;
    auto mix = [&h](u32 bits)
    {
        for (int i = 0; i < 4; ++i)
        {
            h ^= (bits >> (8 * i)) & 0xFFu;
            h *= 0x100000001b3ull;
        }
    };
    if (!m_raw.empty())
    {
        for (Voxel v : m_raw) mix(v.bits);
    }
    else if (!m_indices.empty())
    {
        for (u8 i : m_indices) mix(m_palette[i].bits);
    }
    else
    {
        for (i32 i = 0; i < kChunkVolume; ++i) mix(m_uniform.bits);
    }
    return h;
}

std::vector<u8> Chunk::serialize(ChunkCompression compression) const
{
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

    const std::vector<Voxel> voxels = toVector();
    if (compression == ChunkCompression::Raw)
    {
        for (Voxel v : voxels) w.u32v(v.bits);
        return out;
    }

    // RLE: runs of identical voxels, max 65536 per run.
    std::vector<std::pair<u16, u32>> runs;
    size_t i = 0;
    while (i < voxels.size())
    {
        const u32 bits = voxels[i].bits;
        size_t len = 1;
        while (i + len < voxels.size() && voxels[i + len].bits == bits && len < 65536) ++len;
        runs.emplace_back(static_cast<u16>(len - 1), bits);
        i += len;
    }
    w.u32v(static_cast<u32>(runs.size()));
    for (auto [lenMinus1, bits] : runs)
    {
        w.u16v(lenMinus1);
        w.u32v(bits);
    }
    return out;
}

std::optional<Chunk> Chunk::deserialize(std::span<const u8> data)
{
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

    std::vector<Voxel> voxels(static_cast<size_t>(kChunkVolume));
    if (compression == ChunkCompression::Raw)
    {
        for (auto& v : voxels) v.bits = r.u32v();
    }
    else if (compression == ChunkCompression::Rle)
    {
        const u32 runCount = r.u32v();
        size_t pos = 0;
        for (u32 k = 0; k < runCount && r.ok(); ++k)
        {
            const size_t len = static_cast<size_t>(r.u16v()) + 1;
            const u32 bits = r.u32v();
            if (pos + len > voxels.size()) return std::nullopt;
            std::fill_n(voxels.begin() + static_cast<std::ptrdiff_t>(pos), len, Voxel{bits});
            pos += len;
        }
        if (pos != voxels.size()) return std::nullopt;
    }
    else
    {
        return std::nullopt;
    }
    if (!r.ok()) return std::nullopt;
    return fromVoxels(c, voxels);
}

} // namespace bq
