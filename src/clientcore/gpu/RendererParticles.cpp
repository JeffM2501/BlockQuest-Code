// The particle pipelines (docs/VFX.md): instanced camera-facing or velocity-stretched quads drawn
// with shaders/particle.*.hlsl after water. Additive (unlit, HDR) and alpha (lit, premultiplied)
// share one shader, one instance buffer and the sprite atlas; neither writes depth.
#include "gpu/Renderer.h"
#include "gpu/RendererInternal.h"

#include "bq/core/Log.h"
#include "bq/vfs/Vfs.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstring>

namespace bq::client
{

using namespace rdetail;

namespace
{

struct ParticleFrame
{
    glm::mat4 viewProj;
    float camPos[4];
};

struct ParticleShading
{
    float sunDir[4];
    float sunColor[4];
    float skyAmbient[4];
    float groundAmbient[4];
    float fogColor[4];
    float camPos[4];
    float misc[4]; // x lit, y light count
};

} // namespace

bool Renderer::createParticleResources(const vfs::Vfs& vfs)
{
    SDL_GPUShader* vs = loadShader(vfs, "particle", true, 1, 0);
    SDL_GPUShader* fs = loadShader(vfs, "particle", false, 1, 1, 1);
    if (vs && fs)
    {
        SDL_GPUVertexBufferDescription vb{};
        vb.slot = 0;
        vb.pitch = sizeof(vfx::ParticleInstance);
        vb.input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE;
        SDL_GPUVertexAttribute a[4]{};
        for (u32 i = 0; i < 4; ++i) a[i] = {i, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, i * 16u};
        SDL_GPUColorTargetDescription target{};
        target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT; // the HDR scene target
        target.blend_state.enable_blend = true;
        target.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        SDL_GPUGraphicsPipelineCreateInfo pi{};
        pi.vertex_shader = vs;
        pi.fragment_shader = fs;
        pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pi.vertex_input_state.num_vertex_buffers = 1;
        pi.vertex_input_state.vertex_buffer_descriptions = &vb;
        pi.vertex_input_state.num_vertex_attributes = 4;
        pi.vertex_input_state.vertex_attributes = a;
        pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        pi.depth_stencil_state.enable_depth_test = true;
        pi.depth_stencil_state.enable_depth_write = false;
        pi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL; // reversed Z
        pi.target_info.num_color_targets = 1;
        pi.target_info.color_target_descriptions = &target;
        pi.target_info.has_depth_stencil_target = true;
        pi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
        // Additive: light adds up; the target's alpha is left alone.
        target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
        target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        m_particleAddPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &pi);
        // Alpha: premultiplied "over".
        target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        m_particleAlphaPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &pi);
    }
    if (vs) SDL_ReleaseGPUShader(m_device, vs);
    if (fs) SDL_ReleaseGPUShader(m_device, fs);
    if (!m_particleAddPipeline || !m_particleAlphaPipeline)
    {
        // Not fatal: an old shader cache without the particle shaders. Effects just don't draw.
        BQ_LOG_WARN("gpu", "particle pipelines unavailable (effects won't draw): {}", SDL_GetError());
        return true;
    }

    SDL_GPUBufferCreateInfo bi{};
    bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    bi.size = sizeof(vfx::ParticleInstance) * kMaxParticleInstances;
    m_particleInstances = SDL_CreateGPUBuffer(m_device, &bi);
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = bi.size;
    m_particleUpload = SDL_CreateGPUTransferBuffer(m_device, &ti);
    SDL_GPUSamplerCreateInfo si{};
    si.min_filter = SDL_GPU_FILTER_LINEAR; // soft sprites, unlike the pixel-art blocks
    si.mag_filter = SDL_GPU_FILTER_LINEAR;
    si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    m_particleSampler = SDL_CreateGPUSampler(m_device, &si);
    if (!m_particleInstances || !m_particleUpload || !m_particleSampler)
    {
        BQ_LOG_ERROR("gpu", "particle buffers failed: {}", SDL_GetError());
        return false;
    }
    vfx::ParticleAtlas white;
    white.size = 1;
    white.rgba = {255, 255, 255, 255};
    return setParticleAtlas(white);
}

bool Renderer::setParticleAtlas(const vfx::ParticleAtlas& atlas)
{
    if (!m_device || !m_particleAddPipeline || atlas.size <= 0) return false;
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM; // masks and greys: linear values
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
        BQ_LOG_ERROR("gpu", "particle atlas failed: {}", SDL_GetError());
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
    if (m_particleTex) SDL_ReleaseGPUTexture(m_device, m_particleTex);
    m_particleTex = tex;
    return true;
}

void Renderer::uploadParticles(void* cmdPtr, const vfx::ParticleDrawList& list)
{
    m_particleAdd = m_particleAlpha = 0;
    m_stats.particles = 0;
    if (!m_particleAddPipeline || !m_particleInstances || list.size() == 0) return;
    m_particleAdd = static_cast<u32>(std::min<size_t>(list.additive.size(), kMaxParticleInstances));
    m_particleAlpha = static_cast<u32>(std::min<size_t>(list.alpha.size(), kMaxParticleInstances - m_particleAdd));
    auto* cmd = static_cast<SDL_GPUCommandBuffer*>(cmdPtr);
    auto* dst = static_cast<vfx::ParticleInstance*>(SDL_MapGPUTransferBuffer(m_device, m_particleUpload, true));
    if (m_particleAdd) std::memcpy(dst, list.additive.data(), m_particleAdd * sizeof(vfx::ParticleInstance));
    if (m_particleAlpha) std::memcpy(dst + m_particleAdd, list.alpha.data(), m_particleAlpha * sizeof(vfx::ParticleInstance));
    SDL_UnmapGPUTransferBuffer(m_device, m_particleUpload);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src{m_particleUpload, 0};
    SDL_GPUBufferRegion region{m_particleInstances, 0, static_cast<u32>((m_particleAdd + m_particleAlpha) * sizeof(vfx::ParticleInstance))};
    SDL_UploadToGPUBuffer(copy, &src, &region, true);
    SDL_EndGPUCopyPass(copy);
    m_stats.particles = m_particleAdd + m_particleAlpha;
}

void Renderer::drawParticles(void* passPtr, void* cmdPtr, const FrameView& view, u32 lightCount)
{
    if (m_particleAdd + m_particleAlpha == 0) return;
    auto* pass = static_cast<SDL_GPURenderPass*>(passPtr);
    auto* cmd = static_cast<SDL_GPUCommandBuffer*>(cmdPtr);
    ParticleFrame fu{};
    fu.viewProj = view.viewProj;
    put(fu.camPos, view.cameraPos);
    ParticleShading ps{};
    put(ps.sunDir, view.sunDir, view.sunIntensity);
    put(ps.sunColor, view.sunColor);
    put(ps.skyAmbient, view.skyAmbient);
    put(ps.groundAmbient, view.groundAmbient);
    put(ps.fogColor, view.horizon, view.fogStart);
    put(ps.camPos, view.cameraPos, view.fogEnd);
    ps.misc[1] = static_cast<float>(lightCount);
    SDL_GPUTextureSamplerBinding tex{m_particleTex, m_particleSampler};
    const auto bind = [&](SDL_GPUGraphicsPipeline* pipeline, float lit, u32 first)
    {
        SDL_BindGPUGraphicsPipeline(pass, pipeline);
        SDL_PushGPUVertexUniformData(cmd, 0, &fu, sizeof(fu));
        ps.misc[0] = lit;
        SDL_PushGPUFragmentUniformData(cmd, 0, &ps, sizeof(ps));
        SDL_BindGPUFragmentSamplers(pass, 0, &tex, 1);
        SDL_BindGPUFragmentStorageBuffers(pass, 0, &m_lights, 1);
        SDL_GPUBufferBinding vb{m_particleInstances, static_cast<u32>(first * sizeof(vfx::ParticleInstance))};
        SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
    };
    // Smoke first (far to near), then the light on top of it.
    if (m_particleAlpha)
    {
        bind(m_particleAlphaPipeline, 1.0f, m_particleAdd);
        SDL_DrawGPUPrimitives(pass, 6, m_particleAlpha, 0, 0);
        m_stats.sceneTriangles += static_cast<u64>(m_particleAlpha) * 2;
    }
    if (m_particleAdd)
    {
        bind(m_particleAddPipeline, 0.0f, 0);
        SDL_DrawGPUPrimitives(pass, 6, m_particleAdd, 0, 0);
        m_stats.sceneTriangles += static_cast<u64>(m_particleAdd) * 2;
    }
}

void Renderer::releaseParticleResources()
{
    if (m_particleAddPipeline) SDL_ReleaseGPUGraphicsPipeline(m_device, m_particleAddPipeline);
    if (m_particleAlphaPipeline) SDL_ReleaseGPUGraphicsPipeline(m_device, m_particleAlphaPipeline);
    if (m_particleInstances) SDL_ReleaseGPUBuffer(m_device, m_particleInstances);
    if (m_particleUpload) SDL_ReleaseGPUTransferBuffer(m_device, m_particleUpload);
    if (m_particleTex) SDL_ReleaseGPUTexture(m_device, m_particleTex);
    if (m_particleSampler) SDL_ReleaseGPUSampler(m_device, m_particleSampler);
    m_particleAddPipeline = m_particleAlphaPipeline = nullptr;
    m_particleInstances = nullptr;
    m_particleUpload = nullptr;
    m_particleTex = nullptr;
    m_particleSampler = nullptr;
}

} // namespace bq::client
