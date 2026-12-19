#include "gpu/Renderer.h"
#include "gpu/GlInterop.h"
#include "gpu/RendererInternal.h"

#include "bq/core/Log.h"

#include <algorithm>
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
        mats[i].params[1] = d.light ? 1.2f * d.light->intensity : 0.0f;
        mats[i].params[2] = mats[i].params[3] = 0.0f;
    }
    const u32 bytes = static_cast<u32>(mats.size() * sizeof(GpuMaterial));
    m_palette = rlLoadShaderBuffer(bytes, mats.data(), RL_STATIC_DRAW);
    if (!m_palette)
    {
        BQ_LOG_ERROR("gpu", "palette SSBO creation failed");
        return false;
    }
    BQ_LOG_INFO("gpu", "material palette: {} entries", mats.size());
    return true;
}

bool Renderer::setAtlas(const AtlasLayout& atlas, const std::vector<AtlasLookupEntry>& lookup)
{
    u32 tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(atlas.mips.size() - 1));
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, 8.0f);
    for (size_t level = 0; level < atlas.mips.size(); ++level)
    {
        const GLsizei dim = static_cast<GLsizei>(static_cast<u32>(atlas.size) >> level);
        glTexImage2D(GL_TEXTURE_2D, static_cast<GLint>(level), GL_SRGB8_ALPHA8, dim, dim, 0, GL_RGBA, GL_UNSIGNED_BYTE,
            atlas.mips[level].data());
    }
    glBindTexture(GL_TEXTURE_2D, 0);

    const u32 lookupBytes = static_cast<u32>(std::max<size_t>(1, lookup.size()) * sizeof(AtlasLookupEntry));
    std::vector<u8> zero;
    const void* lookupData = lookup.empty() ? (zero.resize(lookupBytes, 0), zero.data()) : static_cast<const void*>(lookup.data());
    const u32 buf = rlLoadShaderBuffer(lookupBytes, lookupData, RL_STATIC_DRAW);
    if (!tex || !buf)
    {
        BQ_LOG_ERROR("gpu", "atlas resources failed");
        if (tex) glDeleteTextures(1, &tex);
        if (buf) rlUnloadShaderBuffer(buf);
        return false;
    }

    if (m_atlas) glDeleteTextures(1, &m_atlas);
    if (m_lookup) rlUnloadShaderBuffer(m_lookup);
    m_atlas = tex;
    m_lookup = buf;
    ++m_atlasVersion;
    BQ_LOG_INFO("gpu", "block atlas: {} x {} px, {} tiles, {} mips (version {})", atlas.size, atlas.size, atlas.ids.size(),
        atlas.mips.size(), m_atlasVersion);
    return true;
}

void Renderer::uploadMesh(ChunkCoord coord, const ChunkMesh& mesh)
{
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
            ArenaPage page;
            glGenBuffers(1, &page.buffer);
            glGenVertexArrays(1, &page.vao);
            glBindVertexArray(page.vao);
            glBindBuffer(GL_ARRAY_BUFFER, page.buffer);
            glBufferData(GL_ARRAY_BUFFER, kArenaPageBytes, nullptr, GL_DYNAMIC_DRAW);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, page.buffer);
            // RAYLIB-GAP 3.1: integer vertex attribute requires glVertexAttribIPointer.
            glEnableVertexAttribArray(0);
            glVertexAttribIPointer(0, 2, GL_UNSIGNED_INT, sizeof(MeshVertex), nullptr);
            glBindVertexArray(0);
            glBindBuffer(GL_ARRAY_BUFFER, 0);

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
    for (auto& [c, m] : m_meshes) releaseMesh(m);
    m_meshes.clear();
    m_pending.clear();
}

void Renderer::flushUploads()
{
    m_stats.uploadsLastFrame = 0;
    if (m_pending.empty()) return;

    u32 budget = kMeshStagingBytes;
    size_t consumed = 0;
    for (const PendingUpload& p : m_pending)
    {
        const u32 vBytes = static_cast<u32>(p.vertices.size() * sizeof(MeshVertex));
        const u32 iBytes = static_cast<u32>(p.indices.size() * sizeof(u32));
        if (vBytes == 0 || iBytes == 0)
        {
            if (auto it = m_meshes.find(p.coord); it != m_meshes.end())
            {
                releaseMesh(it->second);
                m_meshes.erase(it);
            }
            ++consumed;
            continue;
        }
        if (vBytes + iBytes > budget && consumed > 0) break;

        if (auto it = m_meshes.find(p.coord); it != m_meshes.end())
        {
            releaseMesh(it->second);
            m_meshes.erase(it);
        }
        GpuMesh gm;
        const u32 vAligned = (vBytes + kArenaAlign - 1) / kArenaAlign * kArenaAlign;
        ArenaAlloc combined;
        if (!arenaAlloc(vAligned + iBytes, combined)) break;
        gm.vertices = {combined.page, combined.offset, vAligned};
        gm.indices = {combined.page, combined.offset + vAligned, combined.size - vAligned};

        // RAYLIB-GAP 3.7: glBufferSubData instead of cycled staging transfer buffer.
        glBindBuffer(GL_ARRAY_BUFFER, m_pages[gm.vertices.page].buffer);
        glBufferSubData(GL_ARRAY_BUFFER, gm.vertices.offset, vBytes, p.vertices.data());
        glBufferSubData(GL_ARRAY_BUFFER, gm.indices.offset, iBytes, p.indices.data());
        glBindBuffer(GL_ARRAY_BUFFER, 0);

        gm.indexCount = p.opaqueCount;
        gm.waterCount = static_cast<u32>(p.indices.size()) - p.opaqueCount;
        gm.bytes = vBytes + iBytes;
        m_stats.gpuBytes += gm.bytes;
        m_meshes[p.coord] = gm;

        budget = budget > vBytes + iBytes ? budget - (vBytes + iBytes) : 0;
        ++m_stats.uploadsLastFrame;
        ++consumed;
    }
    m_pending.erase(m_pending.begin(), m_pending.begin() + static_cast<std::ptrdiff_t>(consumed));
}

} // namespace bq::client
