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

} // namespace bq::client
