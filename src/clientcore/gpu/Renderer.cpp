#include "gpu/Renderer.h"
#include "gpu/RendererInternal.h"
#include "gpu/WorldMarks.h"

#include "bq/core/Clock.h"
#include "bq/core/Log.h"
#include "bq/model/ModelDraw.h"
#include "bq/vfs/Vfs.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdlgpu3.h>

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <utility>

namespace bq::client
{

using namespace rdetail;

bool Renderer::init(SDL_Window* window, const vfs::Vfs& vfs, const std::string& preferredDriver, bool debugLayer,
    const BlockRegistry& blocks, bool vsync)
{
    m_window = window;
    const SDL_GPUShaderFormat formats = SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_SPIRV;

    // Prefer D3D12 on Windows unless told otherwise; fall back to whatever SDL picks.
    const char* tryFirst = preferredDriver.empty() ? nullptr : preferredDriver.c_str();
#if defined(_WIN32)
    if (!tryFirst) tryFirst = "direct3d12";
#endif
    m_device = SDL_CreateGPUDevice(formats, debugLayer, tryFirst);
    if (!m_device && tryFirst)
    {
        BQ_LOG_WARN("gpu", "driver '{}' unavailable ({}), trying default", tryFirst, SDL_GetError());
        m_device = SDL_CreateGPUDevice(formats, debugLayer, nullptr);
    }
    if (!m_device)
    {
        BQ_LOG_ERROR("gpu", "SDL_CreateGPUDevice failed: {}", SDL_GetError());
        return false;
    }
    m_driver = SDL_GetGPUDeviceDriver(m_device);
    if (const char* name = SDL_GetStringProperty(SDL_GetGPUDeviceProperties(m_device), SDL_PROP_GPU_DEVICE_NAME_STRING, nullptr))
        m_deviceName = name;
    if (!SDL_ClaimWindowForGPUDevice(m_device, window))
    {
        BQ_LOG_ERROR("gpu", "SDL_ClaimWindowForGPUDevice failed: {}", SDL_GetError());
        return false;
    }
    BQ_LOG_INFO("gpu", "SDL_GPU device ready: driver '{}' on '{}'", m_driver, m_deviceName);
    setVsync(vsync);

    if (!createPipelines(vfs)) return false;
    if (!createPalette(blocks)) return false;
    if (!createAvatarResources()) return false;
    if (!createModelResources(vfs)) return false;
    if (!createParticleResources(vfs)) return false;
    if (!createSignResources(vfs)) return false;

    SDL_GPUBufferCreateInfo lb{};
    lb.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
    lb.size = sizeof(GpuPointLight) * kMaxPointLights;
    m_lights = SDL_CreateGPUBuffer(m_device, &lb);
    SDL_GPUTransferBufferCreateInfo tb{};
    tb.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tb.size = lb.size;
    m_lightUpload = SDL_CreateGPUTransferBuffer(m_device, &tb);
    if (!m_lights || !m_lightUpload)
    {
        BQ_LOG_ERROR("gpu", "light buffer creation failed: {}", SDL_GetError());
        return false;
    }
    return true;
}

bool Renderer::loadColorGrade(const vfs::Vfs& vfs)
{
    const auto text = vfs.readText("assets:/render/grading.json");
    if (!text)
    {
        BQ_LOG_INFO("gpu", "no assets:/render/grading.json: neutral colour grade");
        return true;
    }
    std::string err;
    ColorGrade grade;
    if (!parseColorGrade(*text, grade, err))
    {
        BQ_LOG_ERROR("gpu", "{} (keeping the current colour grade)", err);
        return false;
    }
    m_grade = grade;
    BQ_LOG_INFO("gpu", "colour grade: {} curve, exposure {:+.2f}, contrast {:.2f}, saturation {:.2f}, gamma {:.2f}",
        grade.curve == ToneCurve::Neutral ? "neutral" : "ACES", grade.exposure, grade.contrast, grade.saturation, grade.gamma);
    return true;
}

SDL_GPUShader* Renderer::loadShader(const vfs::Vfs& vfs, const char* name, bool vertex, u32 uniformBuffers, u32 storageBuffers,
    u32 samplers)
{
    const SDL_GPUShaderFormat supported = SDL_GetGPUShaderFormats(m_device);
    SDL_GPUShaderFormat format;
    const char* dir;
    const char* ext;
    if (supported & SDL_GPU_SHADERFORMAT_DXIL)
    {
        format = SDL_GPU_SHADERFORMAT_DXIL;
        dir = "dxil";
        ext = "dxil";
    }
    else if (supported & SDL_GPU_SHADERFORMAT_SPIRV)
    {
        format = SDL_GPU_SHADERFORMAT_SPIRV;
        dir = "spirv";
        ext = "spv";
    }
    else
    {
        BQ_LOG_ERROR("gpu", "no supported shader format");
        return nullptr;
    }

    const std::string rel = std::format("shaders/{}/{}.{}.{}", dir, name, vertex ? "vert" : "frag", ext);
    // Freshly compiled blobs in cache/ win; the binary's embedded copies are the fallback.
    std::string from = "cache:/" + rel;
    auto code = vfs.read(from);
    if (!code)
    {
        from = "embedded:/" + rel;
        code = vfs.read(from);
    }
    if (!code)
    {
        BQ_LOG_ERROR("gpu", "shader not found: {} (run scripts/compile_shaders.ps1)", rel);
        return nullptr;
    }

    SDL_GPUShaderCreateInfo info{};
    info.code = code->data();
    info.code_size = code->size();
    info.entrypoint = "main";
    info.format = format;
    info.stage = vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
    info.num_uniform_buffers = uniformBuffers;
    info.num_storage_buffers = storageBuffers;
    info.num_samplers = samplers;
    SDL_GPUShader* shader = SDL_CreateGPUShader(m_device, &info);
    if (!shader)
    {
        BQ_LOG_ERROR("gpu", "SDL_CreateGPUShader({}) failed: {}", from, SDL_GetError());
        return nullptr;
    }
    m_shaderSource = from.substr(0, from.find(":/"));
    BQ_LOG_DEBUG("gpu", "loaded shader {}", from);
    return shader;
}

bool Renderer::createPipelines(const vfs::Vfs& vfs)
{
    SDL_GPUShader* skyVs = loadShader(vfs, "sky", true, 0, 0);
    SDL_GPUShader* skyFs = loadShader(vfs, "sky", false, 1, 0);
    SDL_GPUShader* voxVs = loadShader(vfs, "voxel", true, 2, 0);
    SDL_GPUShader* voxFs = loadShader(vfs, "voxel", false, 1, 3, 1);
    SDL_GPUShader* waterFs = loadShader(vfs, "water", false, 1, 3, 1);
    SDL_GPUShader* entVs = loadShader(vfs, "entity", true, 1, 0);
    SDL_GPUShader* entFs = loadShader(vfs, "entity", false, 1, 0);
    SDL_GPUShader* gradeVs = loadShader(vfs, "grade", true, 0, 0);
    SDL_GPUShader* gradeFs = loadShader(vfs, "grade", false, 1, 0, 1);
    bool ok = skyVs && skyFs && voxVs && voxFs && entVs && entFs && gradeVs && gradeFs;

    SDL_GPUColorTargetDescription target{};
    target.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT; // the world draws into the HDR scene target

    if (ok)
    {
        SDL_GPUGraphicsPipelineCreateInfo pi{};
        pi.vertex_shader = skyVs;
        pi.fragment_shader = skyFs;
        pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        pi.target_info.num_color_targets = 1;
        pi.target_info.color_target_descriptions = &target;
        pi.target_info.has_depth_stencil_target = true;
        pi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
        m_skyPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &pi);

        SDL_GPUVertexBufferDescription vb{};
        vb.slot = 0;
        vb.pitch = sizeof(MeshVertex);
        vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        SDL_GPUVertexAttribute attr{};
        attr.location = 0;
        attr.buffer_slot = 0;
        attr.format = SDL_GPU_VERTEXELEMENTFORMAT_UINT2;
        attr.offset = 0;

        SDL_GPUGraphicsPipelineCreateInfo vi{};
        vi.vertex_shader = voxVs;
        vi.fragment_shader = voxFs;
        vi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        vi.vertex_input_state.num_vertex_buffers = 1;
        vi.vertex_input_state.vertex_buffer_descriptions = &vb;
        vi.vertex_input_state.num_vertex_attributes = 1;
        vi.vertex_input_state.vertex_attributes = &attr;
        vi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        vi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_BACK;
        vi.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
        vi.depth_stencil_state.enable_depth_test = true;
        vi.depth_stencil_state.enable_depth_write = true;
        vi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL; // reversed Z
        vi.target_info.num_color_targets = 1;
        vi.target_info.color_target_descriptions = &target;
        vi.target_info.has_depth_stencil_target = true;
        vi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
        m_voxelPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &vi);
        // Water: the voxel vertex shader, blended over the opaque world, depth-tested but not written,
        // both sides (the surface seen from below).
        if (waterFs)
        {
            SDL_GPUColorTargetDescription waterTarget = target;
            waterTarget.blend_state.enable_blend = true;
            waterTarget.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
            waterTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
            waterTarget.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
            waterTarget.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
            waterTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
            waterTarget.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
            SDL_GPUGraphicsPipelineCreateInfo wi = vi;
            wi.fragment_shader = waterFs;
            wi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
            wi.depth_stencil_state.enable_depth_write = false;
            wi.target_info.color_target_descriptions = &waterTarget;
            m_waterPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &wi);
        }
        if (!m_waterPipeline) BQ_LOG_WARN("gpu", "water pipeline unavailable (water won't draw): {}", SDL_GetError());
        vi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_LINE;
        vi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        m_wirePipeline = SDL_CreateGPUGraphicsPipeline(m_device, &vi);

        // Avatars: cube vertices (slot 0) + per-instance part data (slot 1).
        SDL_GPUVertexBufferDescription eb[2]{};
        eb[0].slot = 0;
        eb[0].pitch = sizeof(CubeVertex);
        eb[0].input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        eb[1].slot = 1;
        eb[1].pitch = sizeof(AvatarInstance);
        eb[1].input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE;
        SDL_GPUVertexAttribute ea[6]{};
        ea[0] = {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0};
        ea[1] = {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 12};
        ea[2] = {2, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 0};
        ea[3] = {3, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 16};
        ea[4] = {4, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 32};
        ea[5] = {5, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 48};
        SDL_GPUGraphicsPipelineCreateInfo ei = vi;
        ei.vertex_shader = entVs;
        ei.fragment_shader = entFs;
        ei.vertex_input_state.num_vertex_buffers = 2;
        ei.vertex_input_state.vertex_buffer_descriptions = eb;
        ei.vertex_input_state.num_vertex_attributes = 6;
        ei.vertex_input_state.vertex_attributes = ea;
        ei.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        ei.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_BACK;
        m_entityPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &ei);

        // Colour grade: a full-screen triangle sampling the scene into the window.
        SDL_GPUColorTargetDescription window{};
        window.format = SDL_GetGPUSwapchainTextureFormat(m_device, m_window);
        SDL_GPUGraphicsPipelineCreateInfo gi{};
        gi.vertex_shader = gradeVs;
        gi.fragment_shader = gradeFs;
        gi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        gi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        gi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        gi.target_info.num_color_targets = 1;
        gi.target_info.color_target_descriptions = &window;
        m_gradePipeline = SDL_CreateGPUGraphicsPipeline(m_device, &gi);
        SDL_GPUSamplerCreateInfo gs{};
        gs.min_filter = gs.mag_filter = SDL_GPU_FILTER_NEAREST; // same size as the window: one texel per pixel
        gs.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        gs.address_mode_u = gs.address_mode_v = gs.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        m_gradeSampler = SDL_CreateGPUSampler(m_device, &gs);
        ok = m_skyPipeline && m_voxelPipeline && m_entityPipeline && m_gradePipeline && m_gradeSampler;
        if (!ok) BQ_LOG_ERROR("gpu", "pipeline creation failed: {}", SDL_GetError());
        if (!m_wirePipeline) BQ_LOG_WARN("gpu", "wireframe pipeline unavailable: {}", SDL_GetError());
    }
    for (SDL_GPUShader* s : {skyVs, skyFs, voxVs, voxFs, waterFs, entVs, entFs, gradeVs, gradeFs})
        if (s) SDL_ReleaseGPUShader(m_device, s);

    // Game UI: 2D triangles, straight alpha blending, no depth (Stage 6B).
    SDL_GPUShader* uiVs = loadShader(vfs, "ui", true, 1, 0);
    SDL_GPUShader* uiFs = loadShader(vfs, "ui", false, 0, 0, 1);
    if (uiVs && uiFs)
    {
        SDL_GPUVertexBufferDescription ub{};
        ub.slot = 0;
        ub.pitch = sizeof(ui::DrawVertex);
        ub.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        SDL_GPUVertexAttribute ua[3]{};
        ua[0] = {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 0};
        ua[1] = {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 8};
        ua[2] = {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, 16};
        SDL_GPUColorTargetDescription blend{};
        blend.format = SDL_GetGPUSwapchainTextureFormat(m_device, m_window);
        blend.blend_state.enable_blend = true;
        blend.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        blend.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        blend.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
        blend.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        blend.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        blend.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        SDL_GPUGraphicsPipelineCreateInfo ui{};
        ui.vertex_shader = uiVs;
        ui.fragment_shader = uiFs;
        ui.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        ui.vertex_input_state.num_vertex_buffers = 1;
        ui.vertex_input_state.vertex_buffer_descriptions = &ub;
        ui.vertex_input_state.num_vertex_attributes = 3;
        ui.vertex_input_state.vertex_attributes = ua;
        ui.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        ui.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        ui.target_info.num_color_targets = 1;
        ui.target_info.color_target_descriptions = &blend;
        m_uiPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &ui);
        if (!m_uiPipeline) BQ_LOG_ERROR("gpu", "UI pipeline creation failed: {}", SDL_GetError());
        SDL_GPUSamplerCreateInfo si{};
        si.min_filter = SDL_GPU_FILTER_LINEAR;
        si.mag_filter = SDL_GPU_FILTER_LINEAR;
        si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        m_uiSampler = SDL_CreateGPUSampler(m_device, &si);

        // World marks (WorldMarks.h): the same blend and fragment shader, but each vertex has a
        // depth, tested against the world's depth buffer (reversed Z) and not written.
        if (SDL_GPUShader* markVs = loadShader(vfs, "mark", true, 1, 0))
        {
            SDL_GPUVertexBufferDescription mb{};
            mb.slot = 0;
            mb.pitch = sizeof(MarkVertex);
            mb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
            SDL_GPUVertexAttribute ma[3]{};
            ma[0] = {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0};
            ma[1] = {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 12};
            ma[2] = {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, 20};
            SDL_GPUGraphicsPipelineCreateInfo mi = ui;
            mi.vertex_shader = markVs;
            mi.vertex_input_state.vertex_buffer_descriptions = &mb;
            mi.vertex_input_state.vertex_attributes = ma;
            mi.depth_stencil_state.enable_depth_test = true;
            mi.depth_stencil_state.enable_depth_write = false;
            mi.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_GREATER_OR_EQUAL;
            mi.target_info.has_depth_stencil_target = true;
            mi.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
            m_markPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &mi);
            if (!m_markPipeline) BQ_LOG_ERROR("gpu", "world mark pipeline creation failed: {}", SDL_GetError());
            SDL_ReleaseGPUShader(m_device, markVs);
        }
        else BQ_LOG_WARN("gpu", "mark shader missing: quest marks and target rings are off (run scripts/compile_shaders.ps1)");
    }
    else
    {
        BQ_LOG_WARN("gpu", "UI shaders missing: the game UI is off (run scripts/compile_shaders.ps1)");
    }
    for (SDL_GPUShader* s : {uiVs, uiFs})
        if (s) SDL_ReleaseGPUShader(m_device, s);
    return ok;
}

void Renderer::ensureTargets(u32 w, u32 h)
{
    if (m_depth && m_scene && w == m_depthW && h == m_depthH) return;
    if (m_depth) SDL_ReleaseGPUTexture(m_device, m_depth);
    if (m_scene) SDL_ReleaseGPUTexture(m_device, m_scene);
    SDL_GPUTextureCreateInfo si{};
    si.type = SDL_GPU_TEXTURETYPE_2D;
    si.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    si.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    si.width = w;
    si.height = h;
    si.layer_count_or_depth = 1;
    si.num_levels = 1;
    m_scene = SDL_CreateGPUTexture(m_device, &si);
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    ti.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    ti.width = w;
    ti.height = h;
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    m_depth = SDL_CreateGPUTexture(m_device, &ti);
    m_depthW = w;
    m_depthH = h;
}

void Renderer::drawWorldPass(void* passPtr, void* cmdPtr, const FrameView& view, u32 lightCount, u32 avatarCount, const float jig[8])
{
    auto* pass = static_cast<SDL_GPURenderPass*>(passPtr);
    auto* cmd = static_cast<SDL_GPUCommandBuffer*>(cmdPtr);

    SkyUniforms sky{};
    sky.invViewProj = view.skyInvViewProj;
    put(sky.sunDir, view.sunDir);
    put(sky.zenith, view.zenith);
    put(sky.horizon, view.horizon);
    put(sky.ground, view.horizon * 0.55f);
    SDL_BindGPUGraphicsPipeline(pass, m_skyPipeline);
    SDL_PushGPUFragmentUniformData(cmd, 0, &sky, sizeof(sky));
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);

    struct Draw { float dist; const GpuMesh* mesh; glm::vec3 origin; };
    std::vector<Draw> draws;
    ShadingUniforms su{};
    if (!m_meshes.empty())
    {
        const Frustum frustum(view.viewProj);
        draws.reserve(m_meshes.size());
        for (const auto& [c, m] : m_meshes)
        {
            const glm::vec3 lo(static_cast<float>(c.x * kChunkSize), static_cast<float>(c.y * kChunkSize), static_cast<float>(c.z * kChunkSize));
            const glm::vec3 hi = lo + glm::vec3(static_cast<float>(kChunkSize));
            if (!frustum.visible(lo, hi))
            {
                ++m_stats.culled;
                continue;
            }
            const glm::vec3 centre = lo + glm::vec3(kChunkSize * 0.5f);
            const glm::vec3 d = centre - view.cameraPos;
            draws.push_back({glm::dot(d, d), &m, lo});
        }
        std::sort(draws.begin(), draws.end(), [](const Draw& a, const Draw& b)
        {
            return a.dist < b.dist;
        });

        put(su.sunDir, view.sunDir, view.sunIntensity);
        put(su.sunColor, view.sunColor);
        put(su.skyAmbient, view.skyAmbient);
        put(su.groundAmbient, view.groundAmbient);
        put(su.fogColor, view.horizon, view.fogStart);
        put(su.camPos, view.cameraPos, view.fogEnd);
        su.misc[0] = static_cast<float>(lightCount);
        su.misc[1] = view.time;
        su.misc[2] = view.caveAmbient;
        su.misc[3] = view.plantFade;
        put(su.highlightCell, glm::vec3(view.highlightCell), view.highlightBlock ? 1.0f : 0.0f);
        put(su.highlightColor, view.highlightColor);
        put(su.caveLight, view.caveLight);

        SDL_BindGPUGraphicsPipeline(pass, view.wireframe && m_wirePipeline ? m_wirePipeline : m_voxelPipeline);
        SDL_PushGPUVertexUniformData(cmd, 0, &view.viewProj, sizeof(glm::mat4));
        SDL_PushGPUFragmentUniformData(cmd, 0, &su, sizeof(su));
        SDL_GPUTextureSamplerBinding atlasBinding{m_atlas, m_atlasSampler};
        SDL_BindGPUFragmentSamplers(pass, 0, &atlasBinding, 1);
        SDL_GPUBuffer* storage[3] = {m_palette, m_lights, m_lookup};
        SDL_BindGPUFragmentStorageBuffers(pass, 0, storage, 3);
        for (const auto& d : draws)
        {
            if (d.mesh->indexCount == 0) continue;
            const float origin[12] = {d.origin.x, d.origin.y, d.origin.z, 0.0f, jig[0], jig[1], jig[2], jig[3], jig[4], jig[5], jig[6], jig[7]};
            SDL_PushGPUVertexUniformData(cmd, 1, origin, sizeof(origin));
            SDL_GPUBufferBinding vb{m_pages[d.mesh->vertices.page].buffer, d.mesh->vertices.offset};
            SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
            SDL_GPUBufferBinding ib{m_pages[d.mesh->indices.page].buffer, d.mesh->indices.offset};
            SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            SDL_DrawGPUIndexedPrimitives(pass, d.mesh->indexCount, 1, 0, 0, 0);
            ++m_stats.drawn;
            m_stats.triangles += d.mesh->indexCount / 3;
            m_stats.sceneTriangles += d.mesh->indexCount / 3;
        }
    }
    if (avatarCount > 0)
    {
        EntityShading es{};
        put(es.sunDir, view.sunDir, view.sunIntensity);
        put(es.sunColor, view.sunColor);
        put(es.skyAmbient, view.skyAmbient);
        put(es.groundAmbient, view.groundAmbient);
        put(es.fogColor, view.horizon, view.fogStart);
        put(es.camPos, view.cameraPos, view.fogEnd);
        put(es.highlight, view.highlightColor);
        SDL_BindGPUGraphicsPipeline(pass, m_entityPipeline);
        SDL_PushGPUVertexUniformData(cmd, 0, &view.viewProj, sizeof(glm::mat4));
        SDL_PushGPUFragmentUniformData(cmd, 0, &es, sizeof(es));
        SDL_GPUBufferBinding vbs[2] = {{m_cube, 0}, {m_instances, 0}};
        SDL_BindGPUVertexBuffers(pass, 0, vbs, 2);
        SDL_DrawGPUPrimitives(pass, 36, avatarCount, 0, 0);
        m_stats.sceneTriangles += static_cast<u64>(avatarCount) * 12;
    }
    m_stats.avatars = avatarCount;
    drawModels(pass, cmd, view);
    if (!view.wireframe) drawSigns(pass, cmd, view, lightCount);

    // Water last: blended over everything opaque, far chunks first.
    if (m_waterPipeline && !view.wireframe)
    {
        bool bound = false;
        for (auto it = draws.rbegin(); it != draws.rend(); ++it)
        {
            const auto& d = *it;
            if (d.mesh->waterCount == 0) continue;
            if (!bound)
            {
                su.misc[3] = view.underwater ? 1.0f : 0.0f;
                SDL_BindGPUGraphicsPipeline(pass, m_waterPipeline);
                SDL_PushGPUVertexUniformData(cmd, 0, &view.viewProj, sizeof(glm::mat4));
                SDL_PushGPUFragmentUniformData(cmd, 0, &su, sizeof(su));
                SDL_GPUTextureSamplerBinding atlasBinding{m_atlas, m_atlasSampler};
                SDL_BindGPUFragmentSamplers(pass, 0, &atlasBinding, 1);
                SDL_GPUBuffer* storage[3] = {m_palette, m_lights, m_lookup};
                SDL_BindGPUFragmentStorageBuffers(pass, 0, storage, 3);
                bound = true;
            }
            const float origin[12] = {d.origin.x, d.origin.y, d.origin.z, 0.0f, jig[0], jig[1], jig[2], jig[3], jig[4], jig[5], jig[6], jig[7]};
            SDL_PushGPUVertexUniformData(cmd, 1, origin, sizeof(origin));
            SDL_GPUBufferBinding vb{m_pages[d.mesh->vertices.page].buffer, d.mesh->vertices.offset};
            SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
            SDL_GPUBufferBinding ib{m_pages[d.mesh->indices.page].buffer, d.mesh->indices.offset};
            SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            SDL_DrawGPUIndexedPrimitives(pass, d.mesh->waterCount, 1, d.mesh->indexCount, 0, 0);
            m_stats.triangles += d.mesh->waterCount / 3;
            m_stats.sceneTriangles += d.mesh->waterCount / 3;
        }
    }
    // Particles after water and translucent models, so effects show above/through them.
    if (!view.wireframe) drawTranslucentModels(pass, cmd, view);
    if (!view.wireframe) drawParticles(pass, cmd, view, lightCount);
}

bool Renderer::renderFrame(const FrameView& view, ImDrawData* imgui, const ui::DrawList* uiList, const ui::Atlas* uiAtlas)
{
    const bool uiQueuedInImgui = std::exchange(m_uiQueuedInImgui, false);
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
    if (!cmd)
    {
        BQ_LOG_ERROR("gpu", "SDL_AcquireGPUCommandBuffer failed: {}", SDL_GetError());
        return false;
    }
    // Uploads go first so new chunks are visible this frame, even if the window is minimised.
    auto t0 = Clock::now();
    flushUploads(cmd);
    const bool haveUi = uiList && uiAtlas && !uiList->commands.empty() && uploadUi(cmd, *uiList, *uiAtlas);
    m_stats.uploadMs = secondsSince(t0) * 1000.0;

    // Point lights.
    const u32 lightCount = static_cast<u32>(std::min<size_t>(view.lights.size(), kMaxPointLights));
    if (lightCount > 0)
    {
        void* dst = SDL_MapGPUTransferBuffer(m_device, m_lightUpload, true);
        std::memcpy(dst, view.lights.data(), lightCount * sizeof(GpuPointLight));
        SDL_UnmapGPUTransferBuffer(m_device, m_lightUpload);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTransferBufferLocation src{m_lightUpload, 0};
        SDL_GPUBufferRegion region{m_lights, 0, static_cast<u32>(lightCount * sizeof(GpuPointLight))};
        SDL_UploadToGPUBuffer(copy, &src, &region, true);
        SDL_EndGPUCopyPass(copy);
    }

    // Avatar instances.
    const u32 avatarCount = static_cast<u32>(std::min<size_t>(view.avatars.size(), kMaxAvatarInstances));
    if (avatarCount > 0)
    {
        void* dst = SDL_MapGPUTransferBuffer(m_device, m_instanceUpload, true);
        std::memcpy(dst, view.avatars.data(), avatarCount * sizeof(AvatarInstance));
        SDL_UnmapGPUTransferBuffer(m_device, m_instanceUpload);
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        SDL_GPUTransferBufferLocation src{m_instanceUpload, 0};
        SDL_GPUBufferRegion region{m_instances, 0, static_cast<u32>(avatarCount * sizeof(AvatarInstance))};
        SDL_UploadToGPUBuffer(copy, &src, &region, true);
        SDL_EndGPUCopyPass(copy);
    }

    if (view.models) uploadModels(cmd, *view.models, view.cameraPos);
    else
    {
        m_modelGroups.clear();
        m_translucentModelGroups.clear();
    }
    if (view.particles) uploadParticles(cmd, *view.particles);
    else m_particleAdd = m_particleAlpha = 0;
    const bool haveMarks = view.marks && !view.marks->empty() && uploadMarks(cmd, *view.marks);

    SDL_GPUTexture* swapchain = nullptr;
    t0 = Clock::now();
    const bool acquired = SDL_WaitAndAcquireGPUSwapchainTexture(cmd, m_window, &swapchain, &m_width, &m_height);
    m_stats.acquireMs = secondsSince(t0) * 1000.0;
    if (!acquired)
    {
        BQ_LOG_ERROR("gpu", "swapchain acquire failed: {}", SDL_GetError());
        SDL_SubmitGPUCommandBuffer(cmd);
        return false;
    }
    if (!swapchain)
    { // minimised
        SDL_SubmitGPUCommandBuffer(cmd);
        return false;
    }
    ensureTargets(m_width, m_height);
    if (!m_scene || !m_depth)
    {
        BQ_LOG_ERROR("gpu", "render targets ({}x{}) failed: {}", m_width, m_height, SDL_GetError());
        SDL_SubmitGPUCommandBuffer(cmd);
        return false;
    }

    // A capture draws the frame into its own texture, then blits it to the window.
    SDL_GPUTexture* shot = nullptr;
    if (!m_capturePath.empty())
    {
        SDL_GPUTextureCreateInfo ti{};
        ti.type = SDL_GPU_TEXTURETYPE_2D;
        ti.format = SDL_GetGPUSwapchainTextureFormat(m_device, m_window);
        ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ti.width = m_width;
        ti.height = m_height;
        ti.layer_count_or_depth = 1;
        ti.num_levels = 1;
        shot = SDL_CreateGPUTexture(m_device, &ti);
        if (!shot)
        {
            BQ_LOG_ERROR("gpu", "capture texture failed: {}", SDL_GetError());
            m_capturePath.clear();
        }
    }
    SDL_GPUTexture* target = shot ? shot : swapchain;

    const bool drawImgui = imgui && imgui->DisplaySize.x > 0 && imgui->DisplaySize.y > 0;
    if (drawImgui) ImGui_ImplSDLGPU3_PrepareDrawData(imgui, cmd); // must happen outside a pass

    // ---- World pass (linear light, HDR target): sky, then chunks front to back ----------------
    SDL_GPUColorTargetInfo color{};
    color.texture = m_scene;
    color.clear_color = SDL_FColor{0, 0, 0, 1};
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    color.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPUDepthStencilTargetInfo depth{};
    depth.texture = m_depth;
    depth.clear_depth = 0.0f; // reversed Z
    depth.load_op = SDL_GPU_LOADOP_CLEAR;
    depth.store_op = haveMarks ? SDL_GPU_STOREOP_STORE : SDL_GPU_STOREOP_DONT_CARE; // world marks test against it
    depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, &depth);

    m_stats.meshes = static_cast<u32>(m_meshes.size());
    m_stats.drawn = m_stats.culled = 0;
    m_stats.triangles = 0;
    m_stats.sceneTriangles = 0;
    // The harvested node's jiggle (voxel.vert.hlsl, DrawUniforms), pushed with every chunk's origin.
    const float jig[8] = {view.jiggleCell.x + 0.5f, view.jiggleCell.y + 0.5f, view.jiggleCell.z + 0.5f, view.jiggleBlock ? 1.0f : 0.0f,
        view.jiggleScale.x, view.jiggleScale.y, view.jiggleScale.z, static_cast<float>(view.jiggleMaterial)};

    if (view.subViews.empty())
    {
        drawWorldPass(pass, cmd, view, lightCount, avatarCount, jig);
    }
    else
    {
        for (const SubView& sv : view.subViews)
        {
            const int x0 = std::clamp(static_cast<int>(std::floor(sv.rect.x)), 0, static_cast<int>(m_width));
            const int y0 = std::clamp(static_cast<int>(std::floor(sv.rect.y)), 0, static_cast<int>(m_height));
            const int x1 = std::clamp(static_cast<int>(std::ceil(sv.rect.x + sv.rect.z)), 0, static_cast<int>(m_width));
            const int y1 = std::clamp(static_cast<int>(std::ceil(sv.rect.y + sv.rect.w)), 0, static_cast<int>(m_height));
            const int w = x1 - x0, h = y1 - y0;
            if (w <= 0 || h <= 0) continue;

            const SDL_GPUViewport vp{static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f};
            const SDL_Rect scissor{x0, y0, w, h};
            SDL_SetGPUViewport(pass, &vp);
            SDL_SetGPUScissor(pass, &scissor);

            FrameView sub = view;
            sub.subViews.clear();
            sub.viewProj = sv.viewProj;
            sub.skyInvViewProj = sv.skyInvViewProj;
            sub.cameraPos = sv.cameraPos;
            drawWorldPass(pass, cmd, sub, lightCount, avatarCount, jig);
        }
    }
    SDL_EndGPURenderPass(pass);

    // ---- Colour grade: exposure, contrast, saturation, tone curve, lift/gamma/gain -> window --
    {
        GradeUniforms gu{};
        const ColorGrade& g = m_grade;
        gu.tone[0] = std::exp2(g.exposure);
        gu.tone[1] = g.contrast;
        gu.tone[2] = g.saturation;
        gu.tone[3] = 1.0f / (g.gamma * m_brightness);
        put(gu.balance, g.whiteBalance, g.curve == ToneCurve::Neutral ? 1.0f : 0.0f);
        put(gu.lift, g.lift, g.vignette);
        put(gu.gain, g.gain, m_height ? static_cast<float>(m_width) / static_cast<float>(m_height) : 1.0f);
        SDL_GPUColorTargetInfo out{};
        out.texture = target;
        out.load_op = SDL_GPU_LOADOP_DONT_CARE; // every pixel is written
        out.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* gradePass = SDL_BeginGPURenderPass(cmd, &out, 1, nullptr);
        SDL_BindGPUGraphicsPipeline(gradePass, m_gradePipeline);
        SDL_PushGPUFragmentUniformData(cmd, 0, &gu, sizeof(gu));
        SDL_GPUTextureSamplerBinding scene{m_scene, m_gradeSampler};
        SDL_BindGPUFragmentSamplers(gradePass, 0, &scene, 1);
        SDL_DrawGPUPrimitives(gradePass, 3, 1, 0, 0);
        SDL_EndGPURenderPass(gradePass);
    }

    // ---- World marks (WorldMarks.h): quest marks, target rings - over the graded world, hidden
    // by it where it is in front, under the game UI.
    if (haveMarks) drawMarks(cmd, target, *view.marks);

    // ---- Overlay pass (no depth): ImGui background (name tags), the game UI, ImGui windows
    if (drawImgui || haveUi)
    {
        SDL_GPUColorTargetInfo ui{};
        ui.texture = target;
        ui.load_op = SDL_GPU_LOADOP_LOAD;
        ui.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* uiPass = SDL_BeginGPURenderPass(cmd, &ui, 1, nullptr);
        // Normally the game UI is drawn by a callback at the end of ImGui's background layer
        // (drawUiAfterImguiBackground); without ImGui it's drawn here.
        const bool viaImgui = drawImgui && uiQueuedInImgui;
        m_uiFrameList = haveUi ? uiList : nullptr;
        m_uiFramePass = uiPass;
        m_uiFrameCmd = cmd;
        if (haveUi && !viaImgui) drawUi(uiPass);
        if (drawImgui) ImGui_ImplSDLGPU3_RenderDrawData(imgui, cmd, uiPass);
        m_uiFrameList = nullptr;
        m_uiFramePass = nullptr;
        m_uiFrameCmd = nullptr;
        SDL_EndGPURenderPass(uiPass);
    }
    if (shot) return writeCapture(cmd, shot, swapchain);
    t0 = Clock::now();
    SDL_SubmitGPUCommandBuffer(cmd);
    m_stats.submitMs = secondsSince(t0) * 1000.0;
    return true;
}

bool Renderer::writeCapture(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* shot, SDL_GPUTexture* swapchain)
{
    const std::string path = std::move(m_capturePath);
    m_capturePath.clear();
    SDL_GPUBlitInfo blit{};
    blit.source.texture = shot;
    blit.source.w = m_width;
    blit.source.h = m_height;
    blit.destination.texture = swapchain;
    blit.destination.w = m_width;
    blit.destination.h = m_height;
    blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
    blit.filter = SDL_GPU_FILTER_NEAREST;
    SDL_BlitGPUTexture(cmd, &blit);

    const u32 bytes = m_width * m_height * 4;
    SDL_GPUTransferBufferCreateInfo tb{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, bytes, 0};
    SDL_GPUTransferBuffer* download = SDL_CreateGPUTransferBuffer(m_device, &tb);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureRegion region{};
    region.texture = shot;
    region.w = m_width;
    region.h = m_height;
    region.d = 1;
    SDL_GPUTextureTransferInfo dst{download, 0, m_width, m_height};
    SDL_DownloadFromGPUTexture(copy, &region, &dst);
    SDL_EndGPUCopyPass(copy);
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    if (fence)
    {
        SDL_WaitForGPUFences(m_device, true, &fence, 1);
        SDL_ReleaseGPUFence(m_device, fence);
        std::vector<u8> rgba(bytes);
        std::memcpy(rgba.data(), SDL_MapGPUTransferBuffer(m_device, download, false), bytes);
        SDL_UnmapGPUTransferBuffer(m_device, download);
        const auto format = SDL_GetGPUSwapchainTextureFormat(m_device, m_window);
        const bool bgra = format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM || format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
        for (size_t i = 0; i < rgba.size(); i += 4)
        {
            if (bgra) std::swap(rgba[i], rgba[i + 2]);
            rgba[i + 3] = 255;
        }
        const auto png = model::encodePng(static_cast<i32>(m_width), static_cast<i32>(m_height), rgba);
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
        BQ_LOG_INFO("gpu", "captured {}x{} frame to {}", m_width, m_height, path);
    }
    else BQ_LOG_ERROR("gpu", "capture submit failed: {}", SDL_GetError());
    SDL_ReleaseGPUTransferBuffer(m_device, download);
    SDL_ReleaseGPUTexture(m_device, shot);
    return true;
}

bool Renderer::setVsync(bool vsync)
{
    if (!m_device || !m_window) return false;
    SDL_GPUPresentMode mode = SDL_GPU_PRESENTMODE_VSYNC;
    if (!vsync)
    {
        if (SDL_WindowSupportsGPUPresentMode(m_device, m_window, SDL_GPU_PRESENTMODE_IMMEDIATE)) mode = SDL_GPU_PRESENTMODE_IMMEDIATE;
        else if (SDL_WindowSupportsGPUPresentMode(m_device, m_window, SDL_GPU_PRESENTMODE_MAILBOX)) mode = SDL_GPU_PRESENTMODE_MAILBOX;
    }
    if (!SDL_SetGPUSwapchainParameters(m_device, m_window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, mode))
    {
        BQ_LOG_WARN("gpu", "SDL_SetGPUSwapchainParameters failed: {}", SDL_GetError());
        return false;
    }
    m_vsync = mode == SDL_GPU_PRESENTMODE_VSYNC;
    m_presentMode = mode == SDL_GPU_PRESENTMODE_VSYNC ? "vsync" : (mode == SDL_GPU_PRESENTMODE_IMMEDIATE ? "immediate" : "mailbox");
    BQ_LOG_INFO("gpu", "present mode {}{}", m_presentMode, m_vsync ? "" : " (uncapped)");
    return true;
}

void Renderer::shutdown()
{
    if (!m_device) return;
    SDL_WaitForGPUIdle(m_device);
    clearMeshes();
    releaseModelResources();
    releaseParticleResources();
    releaseSignResources();
    releaseMarkResources();
    for (auto& page : m_pages) SDL_ReleaseGPUBuffer(m_device, page.buffer);
    m_pages.clear();
    if (m_meshUpload) SDL_ReleaseGPUTransferBuffer(m_device, m_meshUpload);
    m_meshUpload = nullptr;
    for (SDL_GPUGraphicsPipeline* p : {m_skyPipeline, m_voxelPipeline, m_wirePipeline, m_waterPipeline, m_entityPipeline, m_uiPipeline, m_gradePipeline})
        if (p) SDL_ReleaseGPUGraphicsPipeline(m_device, p);
    m_skyPipeline = m_voxelPipeline = m_wirePipeline = m_waterPipeline = m_entityPipeline = m_uiPipeline = m_gradePipeline = nullptr;
    if (m_gradeSampler) SDL_ReleaseGPUSampler(m_device, m_gradeSampler);
    if (m_scene) SDL_ReleaseGPUTexture(m_device, m_scene);
    m_gradeSampler = nullptr;
    m_scene = nullptr;
    if (m_uiTexture) SDL_ReleaseGPUTexture(m_device, m_uiTexture);
    if (m_uiSampler) SDL_ReleaseGPUSampler(m_device, m_uiSampler);
    if (m_uiVertices) SDL_ReleaseGPUBuffer(m_device, m_uiVertices);
    if (m_uiUpload) SDL_ReleaseGPUTransferBuffer(m_device, m_uiUpload);
    m_uiTexture = nullptr;
    m_uiSampler = nullptr;
    m_uiVertices = nullptr;
    m_uiUpload = nullptr;
    for (SDL_GPUBuffer* b : {m_cube, m_instances})
        if (b) SDL_ReleaseGPUBuffer(m_device, b);
    m_cube = m_instances = nullptr;
    if (m_instanceUpload) SDL_ReleaseGPUTransferBuffer(m_device, m_instanceUpload);
    m_instanceUpload = nullptr;
    if (m_palette) SDL_ReleaseGPUBuffer(m_device, m_palette);
    if (m_lights) SDL_ReleaseGPUBuffer(m_device, m_lights);
    if (m_lightUpload) SDL_ReleaseGPUTransferBuffer(m_device, m_lightUpload);
    if (m_depth) SDL_ReleaseGPUTexture(m_device, m_depth);
    if (m_atlas) SDL_ReleaseGPUTexture(m_device, m_atlas);
    if (m_lookup) SDL_ReleaseGPUBuffer(m_device, m_lookup);
    if (m_atlasSampler) SDL_ReleaseGPUSampler(m_device, m_atlasSampler);
    m_atlas = nullptr;
    m_lookup = nullptr;
    m_atlasSampler = nullptr;
    m_palette = m_lights = nullptr;
    m_lightUpload = nullptr;
    m_depth = nullptr;
    if (m_window) SDL_ReleaseWindowFromGPUDevice(m_device, m_window);
    SDL_DestroyGPUDevice(m_device);
    m_device = nullptr;
}

} // namespace bq::client
