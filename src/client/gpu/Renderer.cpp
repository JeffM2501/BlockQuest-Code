#include "gpu/Renderer.h"

#include "bq/core/Log.h"
#include "bq/vfs/Vfs.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdlgpu3.h>

#include <cmath>

namespace bq::client {

bool Renderer::init(SDL_Window* window, const vfs::Vfs& vfs, const std::string& preferredDriver, bool debugLayer) {
    m_window = window;
    const SDL_GPUShaderFormat formats = SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_SPIRV;

    // Prefer D3D12 on Windows unless told otherwise; fall back to whatever SDL picks.
    const char* tryFirst = preferredDriver.empty() ? nullptr : preferredDriver.c_str();
#if defined(_WIN32)
    if (!tryFirst) tryFirst = "direct3d12";
#endif
    m_device = SDL_CreateGPUDevice(formats, debugLayer, tryFirst);
    if (!m_device && tryFirst) {
        BQ_LOG_WARN("gpu", "driver '{}' unavailable ({}), trying default", tryFirst, SDL_GetError());
        m_device = SDL_CreateGPUDevice(formats, debugLayer, nullptr);
    }
    if (!m_device) {
        BQ_LOG_ERROR("gpu", "SDL_CreateGPUDevice failed: {}", SDL_GetError());
        return false;
    }
    m_driver = SDL_GetGPUDeviceDriver(m_device);
    if (!SDL_ClaimWindowForGPUDevice(m_device, window)) {
        BQ_LOG_ERROR("gpu", "SDL_ClaimWindowForGPUDevice failed: {}", SDL_GetError());
        return false;
    }
    SDL_SetGPUSwapchainParameters(m_device, window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_PRESENTMODE_VSYNC);
    BQ_LOG_INFO("gpu", "SDL_GPU device ready: driver '{}'", m_driver);

    if (!createDebugPipeline(vfs))
        BQ_LOG_WARN("gpu", "debug pipeline unavailable - clearing only (run scripts/compile_shaders.ps1)");
    return true;
}

SDL_GPUShader* Renderer::loadShader(const vfs::Vfs& vfs, const char* name, bool vertex) {
    const SDL_GPUShaderFormat supported = SDL_GetGPUShaderFormats(m_device);
    SDL_GPUShaderFormat format;
    const char* dir;
    const char* ext;
    if (supported & SDL_GPU_SHADERFORMAT_DXIL) { format = SDL_GPU_SHADERFORMAT_DXIL; dir = "dxil"; ext = "dxil"; }
    else if (supported & SDL_GPU_SHADERFORMAT_SPIRV) { format = SDL_GPU_SHADERFORMAT_SPIRV; dir = "spirv"; ext = "spv"; }
    else { BQ_LOG_ERROR("gpu", "no supported shader format"); return nullptr; }

    const std::string rel = std::format("shaders/{}/{}.{}.{}", dir, name, vertex ? "vert" : "frag", ext);
    // Freshly compiled blobs in cache/ win; the binary's embedded copies are the fallback.
    std::string from = "cache:/" + rel;
    auto code = vfs.read(from);
    if (!code) {
        from = "embedded:/" + rel;
        code = vfs.read(from);
    }
    if (!code) {
        BQ_LOG_WARN("gpu", "shader not found: {}", rel);
        return nullptr;
    }

    SDL_GPUShaderCreateInfo info{};
    info.code = code->data();
    info.code_size = code->size();
    info.entrypoint = "main";
    info.format = format;
    info.stage = vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
    info.num_uniform_buffers = vertex ? 1 : 0;
    SDL_GPUShader* shader = SDL_CreateGPUShader(m_device, &info);
    if (!shader) {
        BQ_LOG_ERROR("gpu", "SDL_CreateGPUShader({}) failed: {}", from, SDL_GetError());
        return nullptr;
    }
    m_shaderSource = from.substr(0, from.find(":/"));
    BQ_LOG_INFO("gpu", "loaded shader {}", from);
    return shader;
}

bool Renderer::createDebugPipeline(const vfs::Vfs& vfs) {
    SDL_GPUShader* vs = loadShader(vfs, "debug_triangle", true);
    SDL_GPUShader* fs = loadShader(vfs, "debug_triangle", false);
    if (vs && fs) {
        SDL_GPUColorTargetDescription target{};
        target.format = SDL_GetGPUSwapchainTextureFormat(m_device, m_window);

        SDL_GPUGraphicsPipelineCreateInfo pi{};
        pi.vertex_shader = vs;
        pi.fragment_shader = fs;
        pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
        pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        pi.target_info.num_color_targets = 1;
        pi.target_info.color_target_descriptions = &target;
        m_debugPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &pi);
        if (!m_debugPipeline) BQ_LOG_ERROR("gpu", "pipeline creation failed: {}", SDL_GetError());
    }
    if (vs) SDL_ReleaseGPUShader(m_device, vs);
    if (fs) SDL_ReleaseGPUShader(m_device, fs);
    return m_debugPipeline != nullptr;
}

bool Renderer::renderFrame(double t, ImDrawData* imgui) {
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(m_device);
    if (!cmd) {
        BQ_LOG_ERROR("gpu", "SDL_AcquireGPUCommandBuffer failed: {}", SDL_GetError());
        return false;
    }
    SDL_GPUTexture* swapchain = nullptr;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, m_window, &swapchain, &m_width, &m_height)) {
        BQ_LOG_ERROR("gpu", "swapchain acquire failed: {}", SDL_GetError());
        SDL_CancelGPUCommandBuffer(cmd);
        return false;
    }
    if (!swapchain) { // minimized
        SDL_SubmitGPUCommandBuffer(cmd);
        return false;
    }

    const bool drawImgui = imgui && imgui->DisplaySize.x > 0 && imgui->DisplaySize.y > 0;
    if (drawImgui) ImGui_ImplSDLGPU3_PrepareDrawData(imgui, cmd); // must happen outside the pass

    // Slowly cycling dark clear colour so a live swapchain is obvious at a glance.
    const float ft = static_cast<float>(t);
    SDL_GPUColorTargetInfo target{};
    target.texture = swapchain;
    target.clear_color = SDL_FColor{0.08f + 0.06f * std::sin(ft * 0.7f), 0.10f + 0.05f * std::sin(ft * 0.9f + 2.0f),
                                    0.16f + 0.08f * std::sin(ft * 0.5f + 4.0f), 1.0f};
    target.load_op = SDL_GPU_LOADOP_CLEAR;
    target.store_op = SDL_GPU_STOREOP_STORE;

    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &target, 1, nullptr);
    if (m_debugPipeline) {
        const float uniforms[4] = {ft, m_height ? static_cast<float>(m_width) / static_cast<float>(m_height) : 1.0f,
                                   0.0f, 0.0f};
        SDL_PushGPUVertexUniformData(cmd, 0, uniforms, sizeof(uniforms));
        SDL_BindGPUGraphicsPipeline(pass, m_debugPipeline);
        SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    }
    if (drawImgui) ImGui_ImplSDLGPU3_RenderDrawData(imgui, cmd, pass);
    SDL_EndGPURenderPass(pass);
    SDL_SubmitGPUCommandBuffer(cmd);
    return true;
}

void Renderer::shutdown() {
    if (!m_device) return;
    SDL_WaitForGPUIdle(m_device);
    if (m_debugPipeline) SDL_ReleaseGPUGraphicsPipeline(m_device, m_debugPipeline);
    m_debugPipeline = nullptr;
    if (m_window) SDL_ReleaseWindowFromGPUDevice(m_device, m_window);
    SDL_DestroyGPUDevice(m_device);
    m_device = nullptr;
}

} // namespace bq::client
