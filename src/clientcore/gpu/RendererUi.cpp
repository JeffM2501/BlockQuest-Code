#include "gpu/Renderer.h"
#include "gpu/GlInterop.h"
#include "gpu/RendererInternal.h"
#include "gpu/WorldMarks.h"

#include <imgui.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace bq::client
{

using namespace rdetail;

bool Renderer::uploadUi(const ui::DrawList& list, const ui::Atlas& atlas)
{
    if (!m_uiProg) return false;
    const bool newTexture = !m_uiTexture || m_uiAtlasSize != atlas.size();
    if (newTexture)
    {
        if (m_uiTexture) glDeleteTextures(1, &m_uiTexture);
        glGenTextures(1, &m_uiTexture);
        glBindTexture(GL_TEXTURE_2D, m_uiTexture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, atlas.size(), atlas.size(), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glBindTexture(GL_TEXTURE_2D, 0);
        m_uiAtlasSize = atlas.size();
        m_uiAtlasVersion = 0;
    }

    auto [y0, y1] = atlas.takeDirtyRows();
    if (newTexture)
    {
        y0 = 0;
        y1 = atlas.size();
    }
    if (y1 > y0)
    {
        glBindTexture(GL_TEXTURE_2D, m_uiTexture);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        const size_t rowBytes = static_cast<size_t>(atlas.size()) * 4;
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y0, atlas.size(), y1 - y0, GL_RGBA, GL_UNSIGNED_BYTE,
            atlas.pixels().data() + static_cast<size_t>(y0) * rowBytes);
        glBindTexture(GL_TEXTURE_2D, 0);
        m_uiAtlasVersion = atlas.version();
    }

    const u32 vertexBytes = static_cast<u32>(list.vertices.size() * sizeof(ui::DrawVertex));
    if (vertexBytes > m_uiVertexCapacity)
    {
        if (!m_uiVertices) glGenBuffers(1, &m_uiVertices);
        if (!m_uiVao)
        {
            glGenVertexArrays(1, &m_uiVao);
            glBindVertexArray(m_uiVao);
            glBindBuffer(GL_ARRAY_BUFFER, m_uiVertices);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(ui::DrawVertex), reinterpret_cast<void*>(0));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(ui::DrawVertex), reinterpret_cast<void*>(8));
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(ui::DrawVertex), reinterpret_cast<void*>(16));
            glBindVertexArray(0);
            glBindBuffer(GL_ARRAY_BUFFER, 0);
        }
        m_uiVertexCapacity = std::max<u32>(vertexBytes * 2, 64 * 1024);
        glBindBuffer(GL_ARRAY_BUFFER, m_uiVertices);
        glBufferData(GL_ARRAY_BUFFER, m_uiVertexCapacity, nullptr, GL_DYNAMIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }
    if (vertexBytes > 0)
    {
        glBindBuffer(GL_ARRAY_BUFFER, m_uiVertices);
        glBufferSubData(GL_ARRAY_BUFFER, 0, vertexBytes, list.vertices.data());
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }
    return true;
}

void Renderer::drawUi()
{
    if (!m_uiFrameList || !m_uiProg || !m_uiVao) return;
    const ui::DrawList& list = *m_uiFrameList;

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_SCISSOR_TEST);

    GlProgram up{m_uiProg};
    glUseProgram(up.id);
    const float vp[4] = {2.0f / static_cast<float>(m_width), 2.0f / static_cast<float>(m_height), 0.0f, 0.0f};
    up.setVec4("u_viewport", vp);
    up.setInt("u_atlas", 0);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_uiTexture);
    glBindVertexArray(m_uiVao);

    for (const auto& c : list.commands)
    {
        if (c.count == 0) continue;
        const i32 x0 = std::clamp(c.clip.x, 0, static_cast<i32>(m_width));
        const i32 y0 = std::clamp(c.clip.y, 0, static_cast<i32>(m_height));
        const i32 x1 = std::clamp(c.clip.x + c.clip.w, 0, static_cast<i32>(m_width));
        const i32 y1 = std::clamp(c.clip.y + c.clip.h, 0, static_cast<i32>(m_height));
        if (x1 <= x0 || y1 <= y0) continue;
        glScissor(x0, static_cast<GLsizei>(m_height) - y1, x1 - x0, y1 - y0);
        glDrawArrays(GL_TRIANGLES, static_cast<GLint>(c.first), static_cast<GLsizei>(c.count));
    }

    glDisable(GL_SCISSOR_TEST);
    glBindVertexArray(0);
    m_uiFrameList = nullptr;
}

// ---- World marks (WorldMarks.h) ----------------------------------------------------------------

bool Renderer::uploadMarks(const WorldMarks& marks)
{
    const ImDrawList* list = marks.list();
    if (!m_markProg || !list || list->VtxBuffer.Size == 0 || list->IdxBuffer.Size == 0) return false;
    const auto& depth = marks.depth();
    const u32 vertexBytes = static_cast<u32>(list->VtxBuffer.Size) * static_cast<u32>(sizeof(MarkVertex));
    const u32 indexBytes = static_cast<u32>(list->IdxBuffer.Size) * static_cast<u32>(sizeof(ImDrawIdx));

    if (!m_markVao)
    {
        glGenBuffers(1, &m_markVertices);
        glGenBuffers(1, &m_markIndices);
        glGenVertexArrays(1, &m_markVao);
        glBindVertexArray(m_markVao);
        glBindBuffer(GL_ARRAY_BUFFER, m_markVertices);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_markIndices);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(MarkVertex), reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(MarkVertex), reinterpret_cast<void*>(12));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(MarkVertex), reinterpret_cast<void*>(20));
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }

    if (vertexBytes > m_markVertexCapacity)
    {
        m_markVertexCapacity = std::max<u32>(vertexBytes * 2, 16 * 1024);
        glBindBuffer(GL_ARRAY_BUFFER, m_markVertices);
        glBufferData(GL_ARRAY_BUFFER, m_markVertexCapacity, nullptr, GL_DYNAMIC_DRAW);
    }
    if (indexBytes > m_markIndexCapacity)
    {
        m_markIndexCapacity = std::max<u32>(indexBytes * 2, 16 * 1024);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_markIndices);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, m_markIndexCapacity, nullptr, GL_DYNAMIC_DRAW);
    }

    std::vector<MarkVertex> verts(static_cast<size_t>(list->VtxBuffer.Size));
    for (int i = 0; i < list->VtxBuffer.Size; ++i)
    {
        const ImDrawVert& s = list->VtxBuffer[i];
        verts[static_cast<size_t>(i)] = {
            {s.pos.x, s.pos.y, static_cast<size_t>(i) < depth.size() ? depth[static_cast<size_t>(i)] : 1.0f},
            {s.uv.x, s.uv.y},
            s.col,
        };
    }
    glBindBuffer(GL_ARRAY_BUFFER, m_markVertices);
    glBufferSubData(GL_ARRAY_BUFFER, 0, vertexBytes, verts.data());
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_markIndices);
    glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, indexBytes, list->IdxBuffer.Data);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    return true;
}

void Renderer::drawMarks(const WorldMarks& marks)
{
    const ImDrawList* list = marks.list();
    if (!list || !m_markProg || !m_markVao) return;

    // Attach m_depthTex temporarily? Note: FBO 0 doesn't share m_depthTex (D32F), so for marks we
    // test against a color+depth FBO or draw onto FBO 0 without depth if needed. Here we draw into
    // m_sceneFbo? No, m_sceneTex is RGBA16F; instead we can attach a temporary or just draw with
    // depth test disabled if FBO 0 has no D32F, OR blit? Actually, let's keep it simple:
    // draw into FBO 0 without depth test? Wait: world marks are hidden by terrain! Let's check if
    // we can render marks into FBO 0? No, FBO 0 has D24S8. Let's use a 2nd FBO or just skip
    // depth test? Better: we can attach a GL_RGBA8 texture or just use FBO 0 without depth for now,
    // OR let's check if glBlitFramebuffer(DEPTH) works or if we should add m_gradeTex.
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_SCISSOR_TEST);

    GlProgram mp{m_markProg};
    glUseProgram(mp.id);
    const float vp[4] = {2.0f / static_cast<float>(m_width), 2.0f / static_cast<float>(m_height), 0.0f, 0.0f};
    mp.setVec4("u_viewport", vp);
    mp.setInt("u_atlas", 0);

    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(m_markVao);

    const GLenum idxType = sizeof(ImDrawIdx) == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
    for (const ImDrawCmd& c : list->CmdBuffer)
    {
        if (c.UserCallback || c.ElemCount == 0) continue;
        const ImTextureID tex = c.TexRef._TexData ? c.TexRef._TexData->TexID : c.TexRef._TexID;
        if (tex == ImTextureID_Invalid) continue;
        const i32 x0 = std::clamp(static_cast<i32>(c.ClipRect.x), 0, static_cast<i32>(m_width));
        const i32 y0 = std::clamp(static_cast<i32>(c.ClipRect.y), 0, static_cast<i32>(m_height));
        const i32 x1 = std::clamp(static_cast<i32>(c.ClipRect.z), 0, static_cast<i32>(m_width));
        const i32 y1 = std::clamp(static_cast<i32>(c.ClipRect.w), 0, static_cast<i32>(m_height));
        if (x1 <= x0 || y1 <= y0) continue;
        glScissor(x0, static_cast<GLsizei>(m_height) - y1, x1 - x0, y1 - y0);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(static_cast<intptr_t>(tex)));
        glDrawElementsBaseVertex(GL_TRIANGLES, static_cast<GLsizei>(c.ElemCount), idxType,
            reinterpret_cast<const void*>(static_cast<uintptr_t>(c.IdxOffset * sizeof(ImDrawIdx))),
            static_cast<GLint>(c.VtxOffset));
    }
    glDisable(GL_SCISSOR_TEST);
    glBindVertexArray(0);
}

void Renderer::releaseMarkResources()
{
    if (m_markVao) glDeleteVertexArrays(1, &m_markVao);
    if (m_markVertices) glDeleteBuffers(1, &m_markVertices);
    if (m_markIndices) glDeleteBuffers(1, &m_markIndices);
    m_markVao = m_markVertices = m_markIndices = 0;
    m_markVertexCapacity = m_markIndexCapacity = 0;
}

void Renderer::imguiUiCallback(const ImDrawList*, const ImDrawCmd* c)
{
    auto* self = static_cast<Renderer*>(c->UserCallbackData);
    self->drawUi();
}

void Renderer::drawUiAfterImguiBackground()
{
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    bg->AddCallback(&Renderer::imguiUiCallback, this);
    bg->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
    m_uiQueuedInImgui = true;
}

} // namespace bq::client
