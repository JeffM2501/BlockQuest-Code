// The model pipeline (Stage 7): instanced unit primitives (bq/model/ModelDraw.h) drawn with
// shaders/model.*.hlsl, one draw per primitive mesh, plus the face-texture atlas.
#include "gpu/Renderer.h"
#include "gpu/RendererInternal.h"

#include "bq/core/Log.h"
#include "bq/vfs/Vfs.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstring>
#include <numeric>

namespace bq::client
{

using namespace rdetail;

bool Renderer::createModelResources(const vfs::Vfs& vfs)
{
    SDL_GPUShader* vs = loadShader(vfs, "model", true, 1, 1);
    SDL_GPUShader* fs = loadShader(vfs, "model", false, 1, 0, 2);
    if (vs && fs)
    {
        SDL_GPUColorTargetDescription target{};
        target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT; // the HDR scene target
        SDL_GPUVertexBufferDescription vb[2]{};
        vb[0].slot = 0;
        vb[0].pitch = sizeof(model::PrimVertex);
        vb[0].input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        vb[1].slot = 1;
        vb[1].pitch = sizeof(model::ModelInstance);
        vb[1].input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE;
        SDL_GPUVertexAttribute a[9]{};
        a[0] = {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0};
        a[1] = {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 12};
        a[2] = {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 24};
        a[3] = {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, 32};
        a[4] = {4, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 0};
        a[5] = {5, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 16};
        a[6] = {6, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 32};
        a[7] = {7, 1, SDL_GPU_VERTEXELEMENTFORMAT_UINT4, 48};
        a[8] = {8, 1, SDL_GPU_VERTEXELEMENTFORMAT_UINT4, 64};
        SDL_GPUGraphicsPipelineCreateInfo pi{};
        pi.vertex_shader = vs;
        pi.fragment_shader = fs;
        pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pi.vertex_input_state.num_vertex_buffers = 2;
        pi.vertex_input_state.vertex_buffer_descriptions = vb;
        pi.vertex_input_state.num_vertex_attributes = 9;
        pi.vertex_input_state.vertex_attributes = a;
        pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_BACK;
        pi.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
        pi.depth_stencil_state.enable_depth_test = true;
        pi.depth_stencil_state.enable_depth_write = true;
        pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL; // reversed Z
        pi.target_info.num_color_targets = 1;
        pi.target_info.color_target_descriptions = &target;
        pi.target_info.has_depth_stencil_target = true;
        pi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
        m_modelPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &pi);

        SDL_GPUColorTargetDescription translucentTarget = target;
        translucentTarget.blend_state.enable_blend = true;
        translucentTarget.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        translucentTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        translucentTarget.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        translucentTarget.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        translucentTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        translucentTarget.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        pi.depth_stencil_state.enable_depth_write = false;
        pi.target_info.color_target_descriptions = &translucentTarget;
        m_modelTranslucentPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &pi);
    }
    if (vs) SDL_ReleaseGPUShader(m_device, vs);
    if (fs) SDL_ReleaseGPUShader(m_device, fs);
    if (!m_modelPipeline)
    {
        // Not fatal: older shader caches lack the model shaders. Models just don't draw.
        BQ_LOG_WARN("gpu", "model pipeline unavailable: {}", SDL_GetError());
        return true;
    }

    SDL_GPUBufferCreateInfo bi{};
    bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    bi.size = sizeof(model::ModelInstance) * kMaxModelInstances;
    m_modelInstances = SDL_CreateGPUBuffer(m_device, &bi);
    bi.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
    bi.size = sizeof(glm::vec4) * kMaxModelFaceRects;
    m_modelRects = SDL_CreateGPUBuffer(m_device, &bi);
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = sizeof(model::ModelInstance) * kMaxModelInstances + sizeof(glm::vec4) * kMaxModelFaceRects;
    m_modelUpload = SDL_CreateGPUTransferBuffer(m_device, &ti);
    SDL_GPUSamplerCreateInfo si{};
    si.min_filter = SDL_GPU_FILTER_NEAREST; // pixel art
    si.mag_filter = SDL_GPU_FILTER_NEAREST;
    si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    m_modelSampler = SDL_CreateGPUSampler(m_device, &si);
    if (!m_modelInstances || !m_modelRects || !m_modelUpload || !m_modelSampler)
    {
        BQ_LOG_ERROR("gpu", "model buffers failed: {}", SDL_GetError());
        return false;
    }
    // Persistent runtime composite atlas (1024 x 1024 RGBA8 sRGB = 784 x 32 px layered faces).
    {
        SDL_GPUTextureCreateInfo cti{};
        cti.type = SDL_GPU_TEXTURETYPE_2D;
        cti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
        cti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        cti.width = cti.height = static_cast<u32>(model::kCompositeAtlasSize);
        cti.layer_count_or_depth = 1;
        cti.num_levels = 1;
        m_compositeTex = SDL_CreateGPUTexture(m_device, &cti);
        SDL_GPUTransferBufferCreateInfo ctbi{};
        ctbi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        ctbi.size = 256u * 1024u; // holds ~48 dirty 36x36 slots per batch
        m_compositeUpload = SDL_CreateGPUTransferBuffer(m_device, &ctbi);
    }
    // A white 1 x 1 texture until setModelAtlas: the sampler slot is always bound.
    model::ModelAtlas white;
    white.size = 1;
    white.rgba = {255, 255, 255, 255};
    return setModelAtlas(white);
}

bool Renderer::uploadCompositeSlots(std::span<const model::DirtyCompositeSlot> dirty)
{
    if (!m_device || !m_compositeTex || !m_compositeUpload || dirty.empty()) return true;
    constexpr u32 kBufSize = 256u * 1024u;
    size_t idx = 0;
    while (idx < dirty.size())
    {
        u8* dst = static_cast<u8*>(SDL_MapGPUTransferBuffer(m_device, m_compositeUpload, true));
        if (!dst) return false;
        u32 offset = 0;
        const size_t start = idx;
        while (idx < dirty.size())
        {
            const auto& s = dirty[idx];
            const u32 bytes = static_cast<u32>(s.rgba.size());
            if (bytes == 0 || bytes > kBufSize)
            {
                ++idx;
                continue;
            }
            if (offset + bytes > kBufSize) break;
            std::memcpy(dst + offset, s.rgba.data(), bytes);
            offset += bytes;
            ++idx;
        }
        SDL_UnmapGPUTransferBuffer(m_device, m_compositeUpload);
        if (offset == 0) continue;

        SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        u32 cur = 0;
        for (size_t k = start; k < idx; ++k)
        {
            const auto& s = dirty[k];
            const u32 bytes = static_cast<u32>(s.rgba.size());
            if (bytes == 0 || bytes > kBufSize) continue;
            SDL_GPUTextureTransferInfo src{};
            src.transfer_buffer = m_compositeUpload;
            src.offset = cur;
            src.pixels_per_row = static_cast<u32>(s.w);
            src.rows_per_layer = static_cast<u32>(s.h);
            SDL_GPUTextureRegion region{};
            region.texture = m_compositeTex;
            region.x = static_cast<u32>(s.x);
            region.y = static_cast<u32>(s.y);
            region.w = static_cast<u32>(s.w);
            region.h = static_cast<u32>(s.h);
            region.d = 1;
            SDL_UploadToGPUTexture(copy, &src, &region, false);
            cur += bytes;
        }
        SDL_EndGPUCopyPass(copy);
        SDL_SubmitGPUCommandBuffer(cmd);
    }
    return true;
}

bool Renderer::setModelAtlas(const model::ModelAtlas& atlas)
{
    if (!m_device || atlas.size <= 0) return false;
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
    ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ti.width = ti.height = static_cast<u32>(atlas.size);
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    SDL_GPUTexture* tex = SDL_CreateGPUTexture(m_device, &ti);
    SDL_GPUTransferBufferCreateInfo tbi{};
    tbi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbi.size = static_cast<u32>(atlas.rgba.size());
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(m_device, &tbi);
    if (!tex || !tb)
    {
        BQ_LOG_ERROR("gpu", "model atlas failed: {}", SDL_GetError());
        if (tex) SDL_ReleaseGPUTexture(m_device, tex);
        if (tb) SDL_ReleaseGPUTransferBuffer(m_device, tb);
        return false;
    }
    std::memcpy(SDL_MapGPUTransferBuffer(m_device, tb, false), atlas.rgba.data(), atlas.rgba.size());
    SDL_UnmapGPUTransferBuffer(m_device, tb);
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = tb;
    src.pixels_per_row = static_cast<u32>(atlas.size);
    src.rows_per_layer = static_cast<u32>(atlas.size);
    SDL_GPUTextureRegion region{};
    region.texture = tex;
    region.w = region.h = static_cast<u32>(atlas.size);
    region.d = 1;
    SDL_UploadToGPUTexture(copy, &src, &region, false);
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(m_device, tb);
    if (m_modelTex) SDL_ReleaseGPUTexture(m_device, m_modelTex);
    m_modelTex = tex;
    ++m_modelAtlasVersion;
    return true;
}

bool Renderer::ensurePrimMesh(u16 key, void* copyPass)
{
    if (m_primMeshes.contains(key)) return true;
    const auto mesh = model::buildPrimitiveMesh(static_cast<model::Primitive>(key >> 8), static_cast<u8>(key & 0xFF));
    GpuPrimMesh g;
    if (mesh.indices.empty())
    {
        m_primMeshes[key] = g; // nothing to draw (Primitive::None)
        return true;
    }
    const u32 vBytes = static_cast<u32>(mesh.vertices.size() * sizeof(model::PrimVertex));
    const u32 iBytes = static_cast<u32>(mesh.indices.size() * sizeof(u16));
    SDL_GPUBufferCreateInfo bi{};
    bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    bi.size = vBytes;
    g.vertices = SDL_CreateGPUBuffer(m_device, &bi);
    bi.usage = SDL_GPU_BUFFERUSAGE_INDEX;
    bi.size = iBytes;
    g.indices = SDL_CreateGPUBuffer(m_device, &bi);
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = vBytes + iBytes;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(m_device, &ti);
    if (!g.vertices || !g.indices || !tb)
    {
        BQ_LOG_ERROR("gpu", "primitive mesh failed: {}", SDL_GetError());
        if (g.vertices) SDL_ReleaseGPUBuffer(m_device, g.vertices);
        if (g.indices) SDL_ReleaseGPUBuffer(m_device, g.indices);
        if (tb) SDL_ReleaseGPUTransferBuffer(m_device, tb);
        return false;
    }
    u8* dst = static_cast<u8*>(SDL_MapGPUTransferBuffer(m_device, tb, false));
    std::memcpy(dst, mesh.vertices.data(), vBytes);
    std::memcpy(dst + vBytes, mesh.indices.data(), iBytes);
    SDL_UnmapGPUTransferBuffer(m_device, tb);
    auto* copy = static_cast<SDL_GPUCopyPass*>(copyPass);
    SDL_GPUTransferBufferLocation src{tb, 0};
    SDL_GPUBufferRegion r{g.vertices, 0, vBytes};
    SDL_UploadToGPUBuffer(copy, &src, &r, false);
    src.offset = vBytes;
    r = {g.indices, 0, iBytes};
    SDL_UploadToGPUBuffer(copy, &src, &r, false);
    SDL_ReleaseGPUTransferBuffer(m_device, tb); // freed once the upload has run
    g.indexCount = static_cast<u32>(mesh.indices.size());
    m_primMeshes[key] = g;
    return true;
}

void Renderer::uploadModels(void* cmdPtr, const model::ModelDrawList& list, const glm::vec3& cameraPos)
{
    m_modelGroups.clear();
    m_translucentModelGroups.clear();
    m_stats.modelParts = 0;
    if (!m_modelPipeline || list.draws.empty()) return;
    auto* cmd = static_cast<SDL_GPUCommandBuffer*>(cmdPtr);
    model::OrderedModelDraws ordered = model::orderModelDraws(list.draws, kMaxModelInstances, cameraPos);
    const size_t count = ordered.order.size();
    if (count == 0) return;
    const size_t rects = std::min<size_t>(list.faceRects.size(), kMaxModelFaceRects);

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    u8* dst = static_cast<u8*>(SDL_MapGPUTransferBuffer(m_device, m_modelUpload, true));
    auto* inst = reinterpret_cast<model::ModelInstance*>(dst);
    for (size_t i = 0; i < count; ++i)
    {
        const auto& d = list.draws[ordered.order[i]];
        inst[i] = d.inst;
        if (d.inst.texFlags && d.inst.texBase + model::kFaceCount > rects) inst[i].texFlags &= model::kTexFlagHighlight; // rects were cut off
    }
    m_modelGroups = std::move(ordered.opaqueGroups);
    m_translucentModelGroups = std::move(ordered.translucentGroups);
    const u32 instBytes = static_cast<u32>(sizeof(model::ModelInstance) * kMaxModelInstances);
    if (rects > 0) std::memcpy(dst + instBytes, list.faceRects.data(), rects * sizeof(glm::vec4));
    SDL_UnmapGPUTransferBuffer(m_device, m_modelUpload);
    SDL_GPUTransferBufferLocation src{m_modelUpload, 0};
    SDL_GPUBufferRegion region{m_modelInstances, 0, static_cast<u32>(count * sizeof(model::ModelInstance))};
    SDL_UploadToGPUBuffer(copy, &src, &region, true);
    if (rects > 0)
    {
        src.offset = instBytes;
        region = {m_modelRects, 0, static_cast<u32>(rects * sizeof(glm::vec4))};
        SDL_UploadToGPUBuffer(copy, &src, &region, true);
    }
    for (const auto& g : m_modelGroups) ensurePrimMesh(g.mesh, copy);
    for (const auto& g : m_translucentModelGroups) ensurePrimMesh(g.mesh, copy);
    SDL_EndGPUCopyPass(copy);
    m_stats.modelParts = static_cast<u32>(count);
}

void Renderer::drawModelGroups(void* passPtr, void* cmdPtr, const FrameView& view, SDL_GPUGraphicsPipeline* pipeline,
    std::span<const model::OrderedModelGroup> groups)
{
    if (!pipeline || groups.empty()) return;
    auto* pass = static_cast<SDL_GPURenderPass*>(passPtr);
    auto* cmd = static_cast<SDL_GPUCommandBuffer*>(cmdPtr);
    EntityShading es{};
    put(es.sunDir, view.sunDir, view.sunIntensity);
    put(es.sunColor, view.sunColor);
    put(es.skyAmbient, view.skyAmbient);
    put(es.groundAmbient, view.groundAmbient);
    put(es.fogColor, view.horizon, view.fogStart);
    put(es.camPos, view.cameraPos, view.fogEnd);
    put(es.highlight, view.highlightColor);
    SDL_BindGPUGraphicsPipeline(pass, pipeline);
    SDL_PushGPUVertexUniformData(cmd, 0, &view.viewProj, sizeof(glm::mat4));
    SDL_PushGPUFragmentUniformData(cmd, 0, &es, sizeof(es));
    SDL_BindGPUVertexStorageBuffers(pass, 0, &m_modelRects, 1);
    SDL_GPUTextureSamplerBinding tex[2] = {
        {m_modelTex, m_modelSampler},
        {m_compositeTex ? m_compositeTex : m_modelTex, m_modelSampler},
    };
    SDL_BindGPUFragmentSamplers(pass, 0, tex, 2);
    for (const auto& g : groups)
    {
        auto it = m_primMeshes.find(g.mesh);
        if (it == m_primMeshes.end() || it->second.indexCount == 0) continue;
        SDL_GPUBufferBinding vbs[2] = {{it->second.vertices, 0}, {m_modelInstances, static_cast<u32>(g.first * sizeof(model::ModelInstance))}};
        SDL_BindGPUVertexBuffers(pass, 0, vbs, 2);
        SDL_GPUBufferBinding ib{it->second.indices, 0};
        SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_16BIT);
        SDL_DrawGPUIndexedPrimitives(pass, it->second.indexCount, g.count, 0, 0, 0);
        m_stats.sceneTriangles += static_cast<u64>(it->second.indexCount / 3) * g.count;
    }
}

void Renderer::drawModels(void* passPtr, void* cmdPtr, const FrameView& view)
{
    drawModelGroups(passPtr, cmdPtr, view, m_modelPipeline, m_modelGroups);
}

void Renderer::drawTranslucentModels(void* passPtr, void* cmdPtr, const FrameView& view)
{
    drawModelGroups(passPtr, cmdPtr, view, m_modelTranslucentPipeline, m_translucentModelGroups);
}

void Renderer::releaseModelResources()
{
    for (auto& [k, m] : m_primMeshes)
    {
        if (m.vertices) SDL_ReleaseGPUBuffer(m_device, m.vertices);
        if (m.indices) SDL_ReleaseGPUBuffer(m_device, m.indices);
    }
    m_primMeshes.clear();
    if (m_modelPipeline) SDL_ReleaseGPUGraphicsPipeline(m_device, m_modelPipeline);
    if (m_modelTranslucentPipeline) SDL_ReleaseGPUGraphicsPipeline(m_device, m_modelTranslucentPipeline);
    if (m_modelInstances) SDL_ReleaseGPUBuffer(m_device, m_modelInstances);
    if (m_modelRects) SDL_ReleaseGPUBuffer(m_device, m_modelRects);
    if (m_modelUpload) SDL_ReleaseGPUTransferBuffer(m_device, m_modelUpload);
    if (m_modelTex) SDL_ReleaseGPUTexture(m_device, m_modelTex);
    if (m_compositeTex) SDL_ReleaseGPUTexture(m_device, m_compositeTex);
    if (m_compositeUpload) SDL_ReleaseGPUTransferBuffer(m_device, m_compositeUpload);
    if (m_modelSampler) SDL_ReleaseGPUSampler(m_device, m_modelSampler);
    m_modelPipeline = nullptr;
    m_modelTranslucentPipeline = nullptr;
    m_modelInstances = m_modelRects = nullptr;
    m_modelUpload = nullptr;
    m_modelTex = nullptr;
    m_compositeTex = nullptr;
    m_compositeUpload = nullptr;
    m_modelSampler = nullptr;
}

} // namespace bq::client
