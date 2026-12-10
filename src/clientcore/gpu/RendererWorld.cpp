#include "gpu/Renderer.h"
#include "gpu/RendererInternal.h"

#include "bq/core/Clock.h"
#include "bq/core/Log.h"
#include "bq/vfs/Vfs.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdlgpu3.h>

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace bq::client
{

using namespace rdetail;

bool Renderer::createPalette(const BlockRegistry& blocks)
{
    std::vector<GpuMaterial> mats(std::max<size_t>(blocks.size(), 1));
    for (size_t i = 0; i < blocks.size(); ++i)
    {
        const BlockDef& d = blocks.def(static_cast<MaterialId>(i));
        const u32 c = d.debugColor;
        mats[i].color[0] = srgbToLinear((c >> 24) & 0xFF);
        mats[i].color[1] = srgbToLinear((c >> 16) & 0xFF);
        mats[i].color[2] = srgbToLinear((c >> 8) & 0xFF);
        mats[i].color[3] = 1.0f;
        mats[i].params[0] = d.tintNoise;
        mats[i].params[1] = d.light ? 1.2f * d.light->intensity : 0.0f; // emissive glow
        mats[i].params[2] = mats[i].params[3] = 0.0f;
    }
    const u32 bytes = static_cast<u32>(mats.size() * sizeof(GpuMaterial));
    SDL_GPUBufferCreateInfo bi{};
    bi.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
    bi.size = bytes;
    m_palette = SDL_CreateGPUBuffer(m_device, &bi);
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = bytes;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(m_device, &ti);
    if (!m_palette || !tb)
    {
        BQ_LOG_ERROR("gpu", "palette buffer creation failed: {}", SDL_GetError());
        return false;
    }
    std::memcpy(SDL_MapGPUTransferBuffer(m_device, tb, false), mats.data(), bytes);
    SDL_UnmapGPUTransferBuffer(m_device, tb);
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src{tb, 0};
    SDL_GPUBufferRegion dst{m_palette, 0, bytes};
    SDL_UploadToGPUBuffer(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(m_device, tb);
    BQ_LOG_INFO("gpu", "material palette: {} entries", mats.size());
    return true;
}

bool Renderer::setAtlas(const AtlasLayout& atlas, const std::vector<AtlasLookupEntry>& lookup)
{
    if (!m_atlasSampler)
    {
        SDL_GPUSamplerCreateInfo si{};
        si.min_filter = SDL_GPU_FILTER_LINEAR; // smooth painterly 64x64 brushwork up close & far away
        si.mag_filter = SDL_GPU_FILTER_LINEAR;
        si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
        si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        si.enable_anisotropy = true;
        si.max_anisotropy = 8.0f;
        si.max_lod = static_cast<float>(kAtlasMips - 1);
        m_atlasSampler = SDL_CreateGPUSampler(m_device, &si);
    }
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
    ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ti.width = static_cast<u32>(atlas.size);
    ti.height = static_cast<u32>(atlas.size);
    ti.layer_count_or_depth = 1;
    ti.num_levels = static_cast<u32>(atlas.mips.size());
    SDL_GPUTexture* tex = SDL_CreateGPUTexture(m_device, &ti);

    const u32 lookupBytes = static_cast<u32>(std::max<size_t>(1, lookup.size()) * sizeof(AtlasLookupEntry));
    SDL_GPUBufferCreateInfo bi{};
    bi.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
    bi.size = lookupBytes;
    SDL_GPUBuffer* buf = SDL_CreateGPUBuffer(m_device, &bi);
    if (!tex || !buf || !m_atlasSampler)
    {
        BQ_LOG_ERROR("gpu", "atlas resources failed: {}", SDL_GetError());
        if (tex) SDL_ReleaseGPUTexture(m_device, tex);
        if (buf) SDL_ReleaseGPUBuffer(m_device, buf);
        return false;
    }

    u32 total = lookupBytes;
    for (const auto& m : atlas.mips) total += static_cast<u32>(m.size());
    SDL_GPUTransferBufferCreateInfo tbi{};
    tbi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbi.size = total;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(m_device, &tbi);
    u8* dst = static_cast<u8*>(SDL_MapGPUTransferBuffer(m_device, tb, false));
    u32 offset = 0;
    for (const auto& m : atlas.mips)
    {
        std::memcpy(dst + offset, m.data(), m.size());
        offset += static_cast<u32>(m.size());
    }
    if (!lookup.empty()) std::memcpy(dst + offset, lookup.data(), lookup.size() * sizeof(AtlasLookupEntry));
    else std::memset(dst + offset, 0, lookupBytes);
    SDL_UnmapGPUTransferBuffer(m_device, tb);

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    offset = 0;
    for (size_t level = 0; level < atlas.mips.size(); ++level)
    {
        const u32 dim = static_cast<u32>(atlas.size) >> level;
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = tb;
        src.offset = offset;
        src.pixels_per_row = dim;
        src.rows_per_layer = dim;
        SDL_GPUTextureRegion region{};
        region.texture = tex;
        region.mip_level = static_cast<u32>(level);
        region.w = dim;
        region.h = dim;
        region.d = 1;
        SDL_UploadToGPUTexture(copy, &src, &region, false);
        offset += static_cast<u32>(atlas.mips[level].size());
    }
    SDL_GPUTransferBufferLocation lsrc{tb, offset};
    SDL_GPUBufferRegion ldst{buf, 0, lookupBytes};
    SDL_UploadToGPUBuffer(copy, &lsrc, &ldst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(m_device, tb);

    if (m_atlas) SDL_ReleaseGPUTexture(m_device, m_atlas);
    if (m_lookup) SDL_ReleaseGPUBuffer(m_device, m_lookup);
    m_atlas = tex;
    m_lookup = buf;
    ++m_atlasVersion;
    BQ_LOG_INFO("gpu", "block atlas: {} x {} px, {} tiles, {} mips (version {})", atlas.size, atlas.size, atlas.ids.size(),
        atlas.mips.size(), m_atlasVersion);
    return true;
}

void Renderer::uploadMesh(ChunkCoord coord, const ChunkMesh& mesh)
{
    // Replace any queued upload for the same chunk.
    std::erase_if(m_pending, [&](const PendingUpload& p)
    {
        return p.coord == coord;
    });
    PendingUpload p{coord, mesh.vertices, mesh.indices, static_cast<u32>(mesh.indices.size())};
    p.indices.insert(p.indices.end(), mesh.waterIndices.begin(), mesh.waterIndices.end());
    m_pending.push_back(std::move(p));
}

bool Renderer::arenaAlloc(u32 size, ArenaAlloc& out)
{
    size = (size + kArenaAlign - 1) / kArenaAlign * kArenaAlign;
    if (size > kArenaPageBytes) return false;
    for (u32 pi = 0;; ++pi)
    {
        if (pi == m_pages.size())
        {
            SDL_GPUBufferCreateInfo bi{};
            bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX | SDL_GPU_BUFFERUSAGE_INDEX;
            bi.size = kArenaPageBytes;
            ArenaPage page;
            page.buffer = SDL_CreateGPUBuffer(m_device, &bi);
            if (!page.buffer)
            {
                BQ_LOG_ERROR("gpu", "mesh arena page creation failed: {}", SDL_GetError());
                return false;
            }
            page.freeList.push_back({0u, kArenaPageBytes});
            m_pages.push_back(std::move(page));
            m_stats.arenaPages = static_cast<u32>(m_pages.size());
            BQ_LOG_DEBUG("gpu", "mesh arena: page {} ({} MB)", pi, kArenaPageBytes >> 20);
        }
        auto& fl = m_pages[pi].freeList;
        for (size_t i = 0; i < fl.size(); ++i)
        {
            if (fl[i].second < size) continue;
            out = {pi, fl[i].first, size};
            fl[i].first += size;
            fl[i].second -= size;
            if (fl[i].second == 0) fl.erase(fl.begin() + static_cast<std::ptrdiff_t>(i));
            return true;
        }
    }
}

void Renderer::arenaFree(ArenaAlloc& a)
{
    if (!a.valid()) return;
    auto& fl = m_pages[a.page].freeList;
    auto it = std::lower_bound(fl.begin(), fl.end(), std::make_pair(a.offset, 0u));
    it = fl.insert(it, {a.offset, a.size});
    // Merge with the next and previous free blocks.
    if (auto next = it + 1; next != fl.end() && it->first + it->second == next->first)
    {
        it->second += next->second;
        fl.erase(next);
    }
    if (it != fl.begin())
    {
        auto prev = it - 1;
        if (prev->first + prev->second == it->first)
        {
            prev->second += it->second;
            fl.erase(it);
        }
    }
    a = {};
}

void Renderer::releaseMesh(GpuMesh& m)
{
    arenaFree(m.vertices);
    arenaFree(m.indices);
    m_stats.gpuBytes -= std::min(m_stats.gpuBytes, m.bytes);
    m = {};
}

void Renderer::removeColumn(ColumnCoord column)
{
    for (i32 row = kMinChunkY; row <= kMaxChunkY; ++row)
    {
        const ChunkCoord c{column.x, row, column.z};
        if (auto it = m_meshes.find(c); it != m_meshes.end())
        {
            releaseMesh(it->second);
            m_meshes.erase(it);
        }
        std::erase_if(m_pending, [&](const PendingUpload& p)
        {
            return p.coord == c;
        });
    }
}

void Renderer::clearMeshes()
{
    for (auto& [_, m] : m_meshes) releaseMesh(m);
    m_meshes.clear();
    m_pending.clear();
}

void Renderer::flushUploads(void* cmdPtr)
{
    auto* cmd = static_cast<SDL_GPUCommandBuffer*>(cmdPtr);
    m_stats.uploadsLastFrame = 0;
    if (m_pending.empty()) return;

    // Take as many pending meshes as fit in the staging buffer this frame; the rest wait.
    size_t count = 0;
    u32 total = 0;
    for (; count < m_pending.size(); ++count)
    {
        const u32 bytes = static_cast<u32>(m_pending[count].vertices.size() * sizeof(MeshVertex) + m_pending[count].indices.size() * sizeof(u32));
        if (count > 0 && total + bytes > kMeshStagingBytes) break;
        total += bytes;
    }

    u8* mapped = nullptr;
    SDL_GPUCopyPass* copy = nullptr;
    if (total > 0)
    {
        if (!m_meshUpload)
        {
            SDL_GPUTransferBufferCreateInfo ti{};
            ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
            ti.size = kMeshStagingBytes;
            m_meshUpload = SDL_CreateGPUTransferBuffer(m_device, &ti);
            if (!m_meshUpload)
            {
                BQ_LOG_ERROR("gpu", "mesh staging buffer failed: {}", SDL_GetError());
                return;
            }
        }
        if (total > kMeshStagingBytes)
        { // a single huge mesh: give it a one-off staging buffer
            BQ_LOG_WARN("gpu", "mesh of {} bytes exceeds the staging buffer; skipped", total);
            m_pending.erase(m_pending.begin());
            return;
        }
        mapped = static_cast<u8*>(SDL_MapGPUTransferBuffer(m_device, m_meshUpload, true));
        copy = SDL_BeginGPUCopyPass(cmd);
    }

    u32 offset = 0;
    for (size_t i = 0; i < count; ++i)
    {
        auto& p = m_pending[i];
        if (auto it = m_meshes.find(p.coord); it != m_meshes.end())
        {
            releaseMesh(it->second);
            m_meshes.erase(it);
        }
        if (p.indices.empty()) continue;
        GpuMesh g;
        const u32 vBytes = static_cast<u32>(p.vertices.size() * sizeof(MeshVertex));
        const u32 iBytes = static_cast<u32>(p.indices.size() * sizeof(u32));
        if (!arenaAlloc(vBytes, g.vertices) || !arenaAlloc(iBytes, g.indices))
        {
            releaseMesh(g);
            continue;
        }
        std::memcpy(mapped + offset, p.vertices.data(), vBytes);
        SDL_GPUTransferBufferLocation src{m_meshUpload, offset};
        SDL_GPUBufferRegion dst{m_pages[g.vertices.page].buffer, g.vertices.offset, vBytes};
        SDL_UploadToGPUBuffer(copy, &src, &dst, false);
        offset += vBytes;
        std::memcpy(mapped + offset, p.indices.data(), iBytes);
        src.offset = offset;
        dst = {m_pages[g.indices.page].buffer, g.indices.offset, iBytes};
        SDL_UploadToGPUBuffer(copy, &src, &dst, false);
        offset += iBytes;
        g.indexCount = p.opaqueCount;
        g.waterCount = static_cast<u32>(p.indices.size()) - p.opaqueCount;
        g.bytes = vBytes + iBytes;
        m_stats.gpuBytes += g.bytes;
        m_meshes[p.coord] = g;
        ++m_stats.uploadsLastFrame;
    }
    if (copy)
    {
        SDL_UnmapGPUTransferBuffer(m_device, m_meshUpload);
        SDL_EndGPUCopyPass(copy);
    }
    m_pending.erase(m_pending.begin(), m_pending.begin() + static_cast<std::ptrdiff_t>(count));
}

} // namespace bq::client
