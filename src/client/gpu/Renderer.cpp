#include "gpu/Renderer.h"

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

namespace
{

constexpr u32 kArenaPageBytes = 32u << 20;    // 32 MB per mesh page
constexpr u32 kMeshStagingBytes = 16u << 20;  // per-frame upload budget in bytes
constexpr u32 kArenaAlign = 256;

struct GpuMaterial
{
    float color[4];
    float params[4];
};

struct ShadingUniforms
{
    float sunDir[4];
    float sunColor[4];
    float skyAmbient[4];
    float groundAmbient[4];
    float fogColor[4];
    float camPos[4];
    float misc[4];
};

struct EntityShading
{
    float sunDir[4];
    float sunColor[4];
    float skyAmbient[4];
    float groundAmbient[4];
    float fogColor[4];
    float camPos[4];
};

struct CubeVertex
{
    float pos[3];
    float normal[3];
};

// Unit cube (-0.5..0.5), 36 vertices, counter-clockwise seen from outside.
std::vector<CubeVertex> makeCube()
{
    std::vector<CubeVertex> v;
    const glm::vec3 normals[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (const glm::vec3& n : normals)
    {
        // Two tangents spanning the face.
        const glm::vec3 t = std::abs(n.y) > 0.5f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
        const glm::vec3 b = glm::cross(n, t);
        glm::vec3 c[4] = {n * 0.5f - t * 0.5f - b * 0.5f, n * 0.5f + t * 0.5f - b * 0.5f, n * 0.5f + t * 0.5f + b * 0.5f,
            n * 0.5f - t * 0.5f + b * 0.5f};
        if (glm::dot(glm::cross(c[1] - c[0], c[2] - c[0]), n) < 0.0f) std::swap(c[1], c[3]);
        const int idx[6] = {0, 1, 2, 0, 2, 3};
        for (int i : idx) v.push_back({{c[i].x, c[i].y, c[i].z}, {n.x, n.y, n.z}});
    }
    return v;
}

struct SkyUniforms
{
    glm::mat4 invViewProj;
    float sunDir[4];
    float zenith[4];
    float horizon[4];
    float ground[4];
};

void put(float out[4], glm::vec3 v, float w = 0.0f)
{
    out[0] = v.x;
    out[1] = v.y;
    out[2] = v.z;
    out[3] = w;
}

float srgbToLinear(u32 channel) { return std::pow(static_cast<float>(channel) / 255.0f, 2.2f); }

// Left/right/bottom/top planes of a view-projection (near/far are not needed for culling).
struct Frustum
{
    glm::vec4 planes[4];
    explicit Frustum(const glm::mat4& m)
    {
        const glm::vec4 r0{m[0][0], m[1][0], m[2][0], m[3][0]};
        const glm::vec4 r1{m[0][1], m[1][1], m[2][1], m[3][1]};
        const glm::vec4 r3{m[0][3], m[1][3], m[2][3], m[3][3]};
        planes[0] = r3 + r0;
        planes[1] = r3 - r0;
        planes[2] = r3 + r1;
        planes[3] = r3 - r1;
    }
    bool visible(const glm::vec3& lo, const glm::vec3& hi) const
    {
        for (const auto& p : planes)
        {
            const glm::vec3 v{p.x >= 0 ? hi.x : lo.x, p.y >= 0 ? hi.y : lo.y, p.z >= 0 ? hi.z : lo.z};
            if (p.x * v.x + p.y * v.y + p.z * v.z + p.w < 0.0f) return false;
        }
        return true;
    }
};

} // namespace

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
    if (!SDL_ClaimWindowForGPUDevice(m_device, window))
    {
        BQ_LOG_ERROR("gpu", "SDL_ClaimWindowForGPUDevice failed: {}", SDL_GetError());
        return false;
    }
    BQ_LOG_INFO("gpu", "SDL_GPU device ready: driver '{}'", m_driver);
    setVsync(vsync);

    if (!createPipelines(vfs)) return false;
    if (!createPalette(blocks)) return false;
    if (!createAvatarResources()) return false;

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
    SDL_GPUShader* entVs = loadShader(vfs, "entity", true, 1, 0);
    SDL_GPUShader* entFs = loadShader(vfs, "entity", false, 1, 0);
    bool ok = skyVs && skyFs && voxVs && voxFs && entVs && entFs;

    SDL_GPUColorTargetDescription target{};
    target.format = SDL_GetGPUSwapchainTextureFormat(m_device, m_window);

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
        ok = m_skyPipeline && m_voxelPipeline && m_entityPipeline;
        if (!ok) BQ_LOG_ERROR("gpu", "pipeline creation failed: {}", SDL_GetError());
        if (!m_wirePipeline) BQ_LOG_WARN("gpu", "wireframe pipeline unavailable: {}", SDL_GetError());
    }
    for (SDL_GPUShader* s : {skyVs, skyFs, voxVs, voxFs, entVs, entFs})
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
    }
    else
    {
        BQ_LOG_WARN("gpu", "UI shaders missing: the game UI is off (run scripts/compile_shaders.ps1)");
    }
    for (SDL_GPUShader* s : {uiVs, uiFs})
        if (s) SDL_ReleaseGPUShader(m_device, s);
    return ok;
}

bool Renderer::uploadUi(void* cmdPtr, const ui::DrawList& list, const ui::Atlas& atlas)
{
    auto* cmd = static_cast<SDL_GPUCommandBuffer*>(cmdPtr);
    if (!m_uiPipeline) return false;
    const bool newTexture = !m_uiTexture || m_uiAtlasSize != atlas.size();
    if (newTexture)
    {
        if (m_uiTexture) SDL_ReleaseGPUTexture(m_device, m_uiTexture);
        SDL_GPUTextureCreateInfo ti{};
        ti.type = SDL_GPU_TEXTURETYPE_2D;
        ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        ti.width = ti.height = static_cast<u32>(atlas.size());
        ti.layer_count_or_depth = 1;
        ti.num_levels = 1;
        m_uiTexture = SDL_CreateGPUTexture(m_device, &ti);
        m_uiAtlasSize = atlas.size();
        m_uiAtlasVersion = 0;
        if (m_uiUpload) SDL_ReleaseGPUTransferBuffer(m_device, m_uiUpload);
        m_uiUpload = nullptr;
        if (!m_uiTexture) return false;
    }
    // Only the atlas rows that changed (all of them for a new texture).
    auto [y0, y1] = atlas.takeDirtyRows();
    if (newTexture)
    {
        y0 = 0;
        y1 = atlas.size();
    }
    const u32 rowBytes = static_cast<u32>(atlas.size()) * 4;
    const u32 atlasBytes = y1 > y0 ? static_cast<u32>(y1 - y0) * rowBytes : 0u;
    const u32 vertexBytes = static_cast<u32>(list.vertices.size() * sizeof(ui::DrawVertex));
    if (vertexBytes > m_uiVertexCapacity)
    {
        if (m_uiVertices) SDL_ReleaseGPUBuffer(m_device, m_uiVertices);
        m_uiVertexCapacity = std::max<u32>(vertexBytes * 2, 64 * 1024);
        SDL_GPUBufferCreateInfo bi{};
        bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        bi.size = m_uiVertexCapacity;
        m_uiVertices = SDL_CreateGPUBuffer(m_device, &bi);
        if (m_uiUpload) SDL_ReleaseGPUTransferBuffer(m_device, m_uiUpload);
        m_uiUpload = nullptr;
    }
    const u32 need = m_uiVertexCapacity + static_cast<u32>(atlas.pixels().size());
    if (!m_uiUpload)
    {
        SDL_GPUTransferBufferCreateInfo tbi{};
        tbi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        tbi.size = need;
        m_uiUpload = SDL_CreateGPUTransferBuffer(m_device, &tbi);
    }
    if (!m_uiVertices || !m_uiUpload) return false;
    if (vertexBytes == 0 && atlasBytes == 0) return true;
    u8* dst = static_cast<u8*>(SDL_MapGPUTransferBuffer(m_device, m_uiUpload, true));
    if (vertexBytes) std::memcpy(dst, list.vertices.data(), vertexBytes);
    if (atlasBytes) std::memcpy(dst + m_uiVertexCapacity, atlas.pixels().data() + static_cast<size_t>(y0) * rowBytes, atlasBytes);
    SDL_UnmapGPUTransferBuffer(m_device, m_uiUpload);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    if (vertexBytes)
    {
        SDL_GPUTransferBufferLocation src{m_uiUpload, 0};
        SDL_GPUBufferRegion region{m_uiVertices, 0, vertexBytes};
        SDL_UploadToGPUBuffer(copy, &src, &region, true);
    }
    if (atlasBytes)
    {
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = m_uiUpload;
        src.offset = m_uiVertexCapacity;
        src.pixels_per_row = static_cast<u32>(atlas.size());
        src.rows_per_layer = static_cast<u32>(y1 - y0);
        SDL_GPUTextureRegion region{};
        region.texture = m_uiTexture;
        region.y = static_cast<u32>(y0);
        region.w = static_cast<u32>(atlas.size());
        region.h = static_cast<u32>(y1 - y0);
        region.d = 1;
        SDL_UploadToGPUTexture(copy, &src, &region, false);
        m_uiAtlasVersion = atlas.version();
    }
    SDL_EndGPUCopyPass(copy);
    return true;
}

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

bool Renderer::createAvatarResources()
{
    const auto cube = makeCube();
    const u32 bytes = static_cast<u32>(cube.size() * sizeof(CubeVertex));
    SDL_GPUBufferCreateInfo bi{};
    bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    bi.size = bytes;
    m_cube = SDL_CreateGPUBuffer(m_device, &bi);
    bi.size = sizeof(AvatarInstance) * kMaxAvatarInstances;
    m_instances = SDL_CreateGPUBuffer(m_device, &bi);
    SDL_GPUTransferBufferCreateInfo ti{};
    ti.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    ti.size = sizeof(AvatarInstance) * kMaxAvatarInstances;
    m_instanceUpload = SDL_CreateGPUTransferBuffer(m_device, &ti);
    ti.size = bytes;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(m_device, &ti);
    if (!m_cube || !m_instances || !m_instanceUpload || !tb)
    {
        BQ_LOG_ERROR("gpu", "avatar buffers failed: {}", SDL_GetError());
        return false;
    }
    std::memcpy(SDL_MapGPUTransferBuffer(m_device, tb, false), cube.data(), bytes);
    SDL_UnmapGPUTransferBuffer(m_device, tb);
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src{tb, 0};
    SDL_GPUBufferRegion dst{m_cube, 0, bytes};
    SDL_UploadToGPUBuffer(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(m_device, tb);
    return true;
}

bool Renderer::setAtlas(const AtlasLayout& atlas, const std::vector<AtlasLookupEntry>& lookup)
{
    if (!m_atlasSampler)
    {
        SDL_GPUSamplerCreateInfo si{};
        si.min_filter = SDL_GPU_FILTER_NEAREST; // crisp pixel art up close...
        si.mag_filter = SDL_GPU_FILTER_NEAREST;
        si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR; // ...smooth far away
        si.address_mode_u = si.address_mode_v = si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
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

void Renderer::ensureDepth(u32 w, u32 h)
{
    if (m_depth && w == m_depthW && h == m_depthH) return;
    if (m_depth) SDL_ReleaseGPUTexture(m_device, m_depth);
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

void Renderer::uploadMesh(ChunkCoord coord, const ChunkMesh& mesh)
{
    // Replace any queued upload for the same chunk.
    std::erase_if(m_pending, [&](const PendingUpload& p)
    {
        return p.coord == coord;
    });
    m_pending.push_back({coord, mesh.vertices, mesh.indices});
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
        g.indexCount = static_cast<u32>(p.indices.size());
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
    ensureDepth(m_width, m_height);

    const bool drawImgui = imgui && imgui->DisplaySize.x > 0 && imgui->DisplaySize.y > 0;
    if (drawImgui) ImGui_ImplSDLGPU3_PrepareDrawData(imgui, cmd); // must happen outside a pass

    // ---- World pass: sky, then chunks front to back -----------------------------------------
    SDL_GPUColorTargetInfo color{};
    color.texture = swapchain;
    color.clear_color = SDL_FColor{0, 0, 0, 1};
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    color.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPUDepthStencilTargetInfo depth{};
    depth.texture = m_depth;
    depth.clear_depth = 0.0f; // reversed Z
    depth.load_op = SDL_GPU_LOADOP_CLEAR;
    depth.store_op = SDL_GPU_STOREOP_DONT_CARE;
    depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, &depth);

    SkyUniforms sky{};
    sky.invViewProj = view.skyInvViewProj;
    put(sky.sunDir, view.sunDir);
    put(sky.zenith, view.zenith);
    put(sky.horizon, view.horizon);
    put(sky.ground, view.horizon * 0.55f);
    SDL_BindGPUGraphicsPipeline(pass, m_skyPipeline);
    SDL_PushGPUFragmentUniformData(cmd, 0, &sky, sizeof(sky));
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);

    m_stats.meshes = static_cast<u32>(m_meshes.size());
    m_stats.drawn = m_stats.culled = 0;
    m_stats.triangles = 0;
    if (!m_meshes.empty())
    {
        const Frustum frustum(view.viewProj);
        struct Draw { float dist; const GpuMesh* mesh; glm::vec3 origin; };
        std::vector<Draw> draws;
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

        ShadingUniforms su{};
        put(su.sunDir, view.sunDir, view.sunIntensity);
        put(su.sunColor, view.sunColor);
        put(su.skyAmbient, view.skyAmbient);
        put(su.groundAmbient, view.groundAmbient);
        put(su.fogColor, view.horizon, view.fogStart);
        put(su.camPos, view.cameraPos, view.fogEnd);
        su.misc[0] = static_cast<float>(lightCount);
        su.misc[1] = view.time;
        su.misc[2] = view.caveAmbient;

        SDL_BindGPUGraphicsPipeline(pass, view.wireframe && m_wirePipeline ? m_wirePipeline : m_voxelPipeline);
        SDL_PushGPUVertexUniformData(cmd, 0, &view.viewProj, sizeof(glm::mat4));
        SDL_PushGPUFragmentUniformData(cmd, 0, &su, sizeof(su));
        SDL_GPUTextureSamplerBinding atlasBinding{m_atlas, m_atlasSampler};
        SDL_BindGPUFragmentSamplers(pass, 0, &atlasBinding, 1);
        SDL_GPUBuffer* storage[3] = {m_palette, m_lights, m_lookup};
        SDL_BindGPUFragmentStorageBuffers(pass, 0, storage, 3);
        for (const auto& d : draws)
        {
            const float origin[4] = {d.origin.x, d.origin.y, d.origin.z, 0.0f};
            SDL_PushGPUVertexUniformData(cmd, 1, origin, sizeof(origin));
            SDL_GPUBufferBinding vb{m_pages[d.mesh->vertices.page].buffer, d.mesh->vertices.offset};
            SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
            SDL_GPUBufferBinding ib{m_pages[d.mesh->indices.page].buffer, d.mesh->indices.offset};
            SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
            SDL_DrawGPUIndexedPrimitives(pass, d.mesh->indexCount, 1, 0, 0, 0);
            ++m_stats.drawn;
            m_stats.triangles += d.mesh->indexCount / 3;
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
        SDL_BindGPUGraphicsPipeline(pass, m_entityPipeline);
        SDL_PushGPUVertexUniformData(cmd, 0, &view.viewProj, sizeof(glm::mat4));
        SDL_PushGPUFragmentUniformData(cmd, 0, &es, sizeof(es));
        SDL_GPUBufferBinding vbs[2] = {{m_cube, 0}, {m_instances, 0}};
        SDL_BindGPUVertexBuffers(pass, 0, vbs, 2);
        SDL_DrawGPUPrimitives(pass, 36, avatarCount, 0, 0);
    }
    m_stats.avatars = avatarCount;
    SDL_EndGPURenderPass(pass);

    // ---- Overlay pass (no depth): ImGui background (world markers), the game UI, ImGui windows
    if (drawImgui || haveUi)
    {
        SDL_GPUColorTargetInfo ui{};
        ui.texture = swapchain;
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
    t0 = Clock::now();
    SDL_SubmitGPUCommandBuffer(cmd);
    m_stats.submitMs = secondsSince(t0) * 1000.0;
    return true;
}

void Renderer::drawUi(void* passPtr)
{
    auto* pass = static_cast<SDL_GPURenderPass*>(passPtr);
    auto* cmd = static_cast<SDL_GPUCommandBuffer*>(m_uiFrameCmd);
    if (!m_uiFrameList || !pass || !cmd) return;
    const ui::DrawList& list = *m_uiFrameList;
    SDL_BindGPUGraphicsPipeline(pass, m_uiPipeline);
    const float vp[4] = {2.0f / static_cast<float>(m_width), 2.0f / static_cast<float>(m_height), 0.0f, 0.0f};
    SDL_PushGPUVertexUniformData(cmd, 0, vp, sizeof(vp));
    SDL_GPUBufferBinding vb{m_uiVertices, 0};
    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
    SDL_GPUTextureSamplerBinding tsb{m_uiTexture, m_uiSampler};
    SDL_BindGPUFragmentSamplers(pass, 0, &tsb, 1);
    for (const auto& c : list.commands)
    {
        if (c.count == 0) continue;
        const i32 x0 = std::clamp(c.clip.x, 0, static_cast<i32>(m_width)), y0 = std::clamp(c.clip.y, 0, static_cast<i32>(m_height));
        const i32 x1 = std::clamp(c.clip.x + c.clip.w, 0, static_cast<i32>(m_width)), y1 = std::clamp(c.clip.y + c.clip.h, 0, static_cast<i32>(m_height));
        if (x1 <= x0 || y1 <= y0) continue;
        SDL_Rect sc{x0, y0, x1 - x0, y1 - y0};
        SDL_SetGPUScissor(pass, &sc);
        SDL_DrawGPUPrimitives(pass, c.count, 1, c.first, 0);
    }
    SDL_Rect full{0, 0, static_cast<int>(m_width), static_cast<int>(m_height)};
    SDL_SetGPUScissor(pass, &full);
    m_uiFrameList = nullptr; // once per frame
}

void Renderer::imguiUiCallback(const ImDrawList*, const ImDrawCmd* c)
{
    auto* self = static_cast<Renderer*>(c->UserCallbackData);
    self->drawUi(self->m_uiFramePass);
}

void Renderer::drawUiAfterImguiBackground()
{
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    bg->AddCallback(&Renderer::imguiUiCallback, this);
    bg->AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
    m_uiQueuedInImgui = true;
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
    for (auto& page : m_pages) SDL_ReleaseGPUBuffer(m_device, page.buffer);
    m_pages.clear();
    if (m_meshUpload) SDL_ReleaseGPUTransferBuffer(m_device, m_meshUpload);
    m_meshUpload = nullptr;
    for (SDL_GPUGraphicsPipeline* p : {m_skyPipeline, m_voxelPipeline, m_wirePipeline, m_entityPipeline, m_uiPipeline})
        if (p) SDL_ReleaseGPUGraphicsPipeline(m_device, p);
    m_skyPipeline = m_voxelPipeline = m_wirePipeline = m_entityPipeline = m_uiPipeline = nullptr;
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
