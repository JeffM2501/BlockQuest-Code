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

} // namespace bq::client
