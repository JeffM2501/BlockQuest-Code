// Town signposts (docs/TOWNS.md, "Signposts"): the client bakes each town's name into a texture
// once (ClientSigns.cpp); this pipeline draws it on a quad on each face of the board, in the
// opaque pass, so it is depth-tested and lit and fogged like the rest of the world.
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

struct SignUniforms
{
    float centre[4];
    float right[4];
    float up[4];
};

struct SignShading
{
    float sunDir[4];
    float sunColor[4];
    float skyAmbient[4];
    float groundAmbient[4];
    float fogColor[4];
    float camPos[4];
    float misc[4]; // y light count
};

// Halves an RGBA8 image (box filter; a lone last row or column is kept as it is).
std::vector<u8> halve(const std::vector<u8>& src, i32 w, i32 h, i32& outW, i32& outH)
{
    outW = std::max(1, w / 2);
    outH = std::max(1, h / 2);
    std::vector<u8> dst(static_cast<size_t>(outW) * outH * 4);
    for (i32 y = 0; y < outH; ++y)
        for (i32 x = 0; x < outW; ++x)
            for (i32 c = 0; c < 4; ++c)
            {
                u32 sum = 0;
                for (i32 dy = 0; dy < 2; ++dy)
                    for (i32 dx = 0; dx < 2; ++dx)
                    {
                        const i32 sx = std::min(x * 2 + dx, w - 1), sy = std::min(y * 2 + dy, h - 1);
                        sum += src[(static_cast<size_t>(sy) * w + sx) * 4 + c];
                    }
                dst[(static_cast<size_t>(y) * outW + x) * 4 + c] = static_cast<u8>((sum + 2) / 4);
            }
    return dst;
}

} // namespace

bool Renderer::createSignResources(const vfs::Vfs& vfs)
{
    SDL_GPUShader* vs = loadShader(vfs, "sign", true, 2, 0);
    SDL_GPUShader* fs = loadShader(vfs, "sign", false, 1, 1, 1);
    if (vs && fs)
    {
        SDL_GPUColorTargetDescription target{};
        target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT; // the HDR scene target
        SDL_GPUGraphicsPipelineCreateInfo pi{};
        pi.vertex_shader = vs;
        pi.fragment_shader = fs;
        pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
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
        m_signPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &pi);
    }
    if (vs) SDL_ReleaseGPUShader(m_device, vs);
    if (fs) SDL_ReleaseGPUShader(m_device, fs);
    if (!m_signPipeline)
    {
        // Not fatal: an older shader cache lacks the sign shaders. The boards are just blank.
        BQ_LOG_WARN("gpu", "sign pipeline unavailable: {}", SDL_GetError());
        return true;
    }
    SDL_GPUSamplerCreateInfo si{};
    si.min_filter = SDL_GPU_FILTER_LINEAR;
    si.mag_filter = SDL_GPU_FILTER_LINEAR;
    si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    si.max_lod = 1000.0f;
    si.enable_anisotropy = true;
    si.max_anisotropy = 8.0f; // signs are mostly read at an angle
    m_signSampler = SDL_CreateGPUSampler(m_device, &si);
    if (!m_signSampler)
    {
        BQ_LOG_ERROR("gpu", "sign sampler failed: {}", SDL_GetError());
        return false;
    }
    return true;
}

u32 Renderer::createSignTexture(const u8* rgba, i32 w, i32 h)
{
    if (!m_device || !m_signPipeline || !rgba || w <= 0 || h <= 0) return 0;
    // The mip chain, down to 1 x 1, so the lettering doesn't shimmer far away.
    std::vector<std::vector<u8>> levels{std::vector<u8>(rgba, rgba + static_cast<size_t>(w) * h * 4)};
    std::vector<std::pair<i32, i32>> sizes{{w, h}};
    while (sizes.back().first > 1 || sizes.back().second > 1)
    {
        i32 nw = 0, nh = 0;
        levels.push_back(halve(levels.back(), sizes.back().first, sizes.back().second, nw, nh));
        sizes.emplace_back(nw, nh);
    }
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
    ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    ti.width = static_cast<u32>(w);
    ti.height = static_cast<u32>(h);
    ti.layer_count_or_depth = 1;
    ti.num_levels = static_cast<u32>(levels.size());
    SDL_GPUTexture* tex = SDL_CreateGPUTexture(m_device, &ti);
    size_t total = 0;
    for (const auto& l : levels) total += l.size();
    SDL_GPUTransferBufferCreateInfo tbi{};
    tbi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbi.size = static_cast<u32>(total);
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(m_device, &tbi);
    if (!tex || !tb)
    {
        BQ_LOG_ERROR("gpu", "sign texture failed: {}", SDL_GetError());
        if (tex) SDL_ReleaseGPUTexture(m_device, tex);
        if (tb) SDL_ReleaseGPUTransferBuffer(m_device, tb);
        return 0;
    }
    u8* dst = static_cast<u8*>(SDL_MapGPUTransferBuffer(m_device, tb, false));
    size_t offset = 0;
    for (const auto& l : levels)
    {
        std::memcpy(dst + offset, l.data(), l.size());
        offset += l.size();
    }
    SDL_UnmapGPUTransferBuffer(m_device, tb);
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    offset = 0;
    for (size_t i = 0; i < levels.size(); ++i)
    {
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = tb;
        src.offset = static_cast<u32>(offset);
        src.pixels_per_row = static_cast<u32>(sizes[i].first);
        src.rows_per_layer = static_cast<u32>(sizes[i].second);
        SDL_GPUTextureRegion region{};
        region.texture = tex;
        region.mip_level = static_cast<u32>(i);
        region.w = static_cast<u32>(sizes[i].first);
        region.h = static_cast<u32>(sizes[i].second);
        region.d = 1;
        SDL_UploadToGPUTexture(copy, &src, &region, false);
        offset += levels[i].size();
    }
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(m_device, tb);
    const u32 id = m_nextSignTexture++;
    m_signTextures[id] = tex;
    return id;
}

void Renderer::releaseSignTexture(u32 id)
{
    auto it = m_signTextures.find(id);
    if (it == m_signTextures.end()) return;
    SDL_ReleaseGPUTexture(m_device, it->second); // SDL keeps it until frames in flight are done
    m_signTextures.erase(it);
}

void Renderer::drawSigns(void* passPtr, void* cmdPtr, const FrameView& view, u32 lightCount)
{
    if (!m_signPipeline || !view.signs || view.signs->empty()) return;
    auto* pass = static_cast<SDL_GPURenderPass*>(passPtr);
    auto* cmd = static_cast<SDL_GPUCommandBuffer*>(cmdPtr);
    SignShading ss{};
    put(ss.sunDir, view.sunDir, view.sunIntensity);
    put(ss.sunColor, view.sunColor);
    put(ss.skyAmbient, view.skyAmbient);
    put(ss.groundAmbient, view.groundAmbient);
    put(ss.fogColor, view.horizon, view.fogStart);
    put(ss.camPos, view.cameraPos, view.fogEnd);
    ss.misc[1] = static_cast<float>(lightCount);
    SDL_BindGPUGraphicsPipeline(pass, m_signPipeline);
    SDL_PushGPUVertexUniformData(cmd, 0, &view.viewProj, sizeof(glm::mat4));
    SDL_PushGPUFragmentUniformData(cmd, 0, &ss, sizeof(ss));
    SDL_BindGPUFragmentStorageBuffers(pass, 0, &m_lights, 1);
    for (const SignDraw& s : *view.signs)
    {
        auto it = m_signTextures.find(s.texture);
        if (it == m_signTextures.end()) continue;
        SignUniforms su{};
        put(su.centre, s.centre);
        put(su.right, s.right);
        put(su.up, s.up);
        SDL_PushGPUVertexUniformData(cmd, 1, &su, sizeof(su));
        SDL_GPUTextureSamplerBinding tex{it->second, m_signSampler};
        SDL_BindGPUFragmentSamplers(pass, 0, &tex, 1);
        SDL_DrawGPUPrimitives(pass, 6, 1, 0, 0);
        m_stats.sceneTriangles += 2;
    }
}

void Renderer::releaseSignResources()
{
    for (auto& [id, tex] : m_signTextures) SDL_ReleaseGPUTexture(m_device, tex);
    m_signTextures.clear();
    if (m_signPipeline) SDL_ReleaseGPUGraphicsPipeline(m_device, m_signPipeline);
    if (m_signSampler) SDL_ReleaseGPUSampler(m_device, m_signSampler);
    m_signPipeline = nullptr;
    m_signSampler = nullptr;
}

} // namespace bq::client
