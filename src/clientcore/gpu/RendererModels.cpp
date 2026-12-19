#include "gpu/Renderer.h"
#include "gpu/GlInterop.h"
#include "gpu/RendererInternal.h"

#include "bq/core/Log.h"

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace bq::client
{

using namespace rdetail;

bool Renderer::createModelResources(const vfs::Vfs& /*vfs*/)
{
    m_modelProg = loadGlslProgram("model", "model", m_shaderSource).id;
    if (!m_modelProg)
    {
        BQ_LOG_WARN("gpu", "model shader unavailable");
        return true;
    }

    glGenBuffers(1, &m_modelInstances);
    glBindBuffer(GL_ARRAY_BUFFER, m_modelInstances);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(sizeof(model::ModelInstance) * kMaxModelInstances), nullptr, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    m_modelRects = rlLoadShaderBuffer(sizeof(glm::vec4) * kMaxModelFaceRects, nullptr, RL_DYNAMIC_DRAW);
    if (!m_modelInstances || !m_modelRects)
    {
        BQ_LOG_ERROR("gpu", "model buffers failed");
        return false;
    }

    // Persistent runtime composite atlas (1024 x 1024 RGBA8 sRGB).
    glGenTextures(1, &m_compositeTex);
    glBindTexture(GL_TEXTURE_2D, m_compositeTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, model::kCompositeAtlasSize, model::kCompositeAtlasSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);

    model::ModelAtlas white;
    white.size = 1;
    white.rgba = {255, 255, 255, 255};
    return setModelAtlas(white);
}

bool Renderer::uploadCompositeSlots(std::span<const model::DirtyCompositeSlot> dirty)
{
    if (!m_ready || !m_compositeTex || dirty.empty()) return true;
    glBindTexture(GL_TEXTURE_2D, m_compositeTex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    for (const auto& s : dirty)
    {
        if (s.rgba.empty() || s.w <= 0 || s.h <= 0) continue;
        glTexSubImage2D(GL_TEXTURE_2D, 0, s.x, s.y, s.w, s.h, GL_RGBA, GL_UNSIGNED_BYTE, s.rgba.data());
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    return true;
}

bool Renderer::setModelAtlas(const model::ModelAtlas& atlas)
{
    if (!m_modelProg || atlas.size <= 0 || atlas.rgba.empty()) return false;
    u32 tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, atlas.size, atlas.size, 0, GL_RGBA, GL_UNSIGNED_BYTE, atlas.rgba.data());
    glBindTexture(GL_TEXTURE_2D, 0);

    if (m_modelTex) glDeleteTextures(1, &m_modelTex);
    m_modelTex = tex;
    ++m_modelAtlasVersion;
    BQ_LOG_INFO("gpu", "model atlas: {} x {} px (version {})", atlas.size, atlas.size, m_modelAtlasVersion);
    return true;
}

bool Renderer::ensurePrimMesh(u16 key)
{
    if (m_primMeshes.find(key) != m_primMeshes.end()) return true;
    const auto shape = static_cast<model::Primitive>(key >> 8);
    const u8 segments = static_cast<u8>(key & 0xFF);
    const model::PrimitiveMesh mesh = model::buildPrimitiveMesh(shape, segments);
    if (mesh.vertices.empty() || mesh.indices.empty()) return false;

    GpuPrimMesh g;
    glGenBuffers(1, &g.vertices);
    glBindBuffer(GL_ARRAY_BUFFER, g.vertices);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.vertices.size() * sizeof(model::PrimVertex)), mesh.vertices.data(), GL_STATIC_DRAW);

    glGenBuffers(1, &g.indices);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.indices);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(mesh.indices.size() * sizeof(u16)), mesh.indices.data(), GL_STATIC_DRAW);

    glGenVertexArrays(1, &g.vao);
    glBindVertexArray(g.vao);
    glBindBuffer(GL_ARRAY_BUFFER, g.vertices);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g.indices);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(model::PrimVertex), reinterpret_cast<void*>(offsetof(model::PrimVertex, pos)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(model::PrimVertex), reinterpret_cast<void*>(offsetof(model::PrimVertex, normal)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(model::PrimVertex), reinterpret_cast<void*>(offsetof(model::PrimVertex, uv)));
    // RAYLIB-GAP 3.1: integer vertex & instance attributes require glVertexAttribIPointer.
    glEnableVertexAttribArray(3);
    glVertexAttribIPointer(3, 1, GL_UNSIGNED_INT, sizeof(model::PrimVertex), reinterpret_cast<void*>(offsetof(model::PrimVertex, face)));

    glBindBuffer(GL_ARRAY_BUFFER, m_modelInstances);
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(model::ModelInstance), reinterpret_cast<void*>(0));
    glVertexAttribDivisor(4, 1);
    glEnableVertexAttribArray(5);
    glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, sizeof(model::ModelInstance), reinterpret_cast<void*>(16));
    glVertexAttribDivisor(5, 1);
    glEnableVertexAttribArray(6);
    glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, sizeof(model::ModelInstance), reinterpret_cast<void*>(32));
    glVertexAttribDivisor(6, 1);
    glEnableVertexAttribArray(7);
    glVertexAttribIPointer(7, 4, GL_UNSIGNED_INT, sizeof(model::ModelInstance), reinterpret_cast<void*>(48));
    glVertexAttribDivisor(7, 1);
    glEnableVertexAttribArray(8);
    glVertexAttribIPointer(8, 4, GL_UNSIGNED_INT, sizeof(model::ModelInstance), reinterpret_cast<void*>(64));
    glVertexAttribDivisor(8, 1);

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

    g.indexCount = static_cast<u32>(mesh.indices.size());
    m_primMeshes[key] = g;
    return true;
}

void Renderer::uploadModels(const model::ModelDrawList& list, const glm::vec3& cameraPos)
{
    m_modelGroups.clear();
    m_translucentModelGroups.clear();
    m_stats.modelParts = 0;
    if (!m_modelProg || list.draws.empty()) return;

    model::OrderedModelDraws ordered = model::orderModelDraws(list.draws, kMaxModelInstances, cameraPos);
    const size_t count = ordered.order.size();
    if (count == 0) return;
    const size_t rects = std::min<size_t>(list.faceRects.size(), kMaxModelFaceRects);

    std::vector<model::ModelInstance> inst(count);
    for (size_t i = 0; i < count; ++i)
    {
        const auto& d = list.draws[ordered.order[i]];
        inst[i] = d.inst;
        if (d.inst.texFlags && d.inst.texBase + model::kFaceCount > rects) inst[i].texFlags &= model::kTexFlagHighlight;
    }
    glBindBuffer(GL_ARRAY_BUFFER, m_modelInstances);
    glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(count * sizeof(model::ModelInstance)), inst.data());
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    if (rects > 0)
        rlUpdateShaderBuffer(m_modelRects, list.faceRects.data(), static_cast<u32>(rects * sizeof(glm::vec4)), 0);

    m_modelGroups = std::move(ordered.opaqueGroups);
    m_translucentModelGroups = std::move(ordered.translucentGroups);
    for (const auto& g : m_modelGroups) ensurePrimMesh(g.mesh);
    for (const auto& g : m_translucentModelGroups) ensurePrimMesh(g.mesh);
    m_stats.modelParts = static_cast<u32>(count);
}

void Renderer::drawModelGroups(const FrameView& view, bool translucent, std::span<const model::OrderedModelGroup> groups)
{
    if (!m_modelProg || groups.empty()) return;

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GEQUAL);
    glDepthMask(translucent ? GL_FALSE : GL_TRUE);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
    if (translucent)
    {
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    }
    else
    {
        glDisable(GL_BLEND);
    }

    GlProgram mp{m_modelProg};
    glUseProgram(mp.id);
    mp.setMat4("u_viewProj", view.viewProj);
    float sunDir[4], sunCol[4], skyAmb[4], gndAmb[4], fogCol[4], camPos[4], hiCol[4];
    put(sunDir, view.sunDir, view.sunIntensity);
    put(sunCol, view.sunColor);
    put(skyAmb, view.skyAmbient);
    put(gndAmb, view.groundAmbient);
    put(fogCol, view.horizon, view.fogStart);
    put(camPos, view.cameraPos, view.fogEnd);
    put(hiCol, view.highlightColor);
    mp.setVec4("u_sunDir", sunDir);
    mp.setVec4("u_sunColor", sunCol);
    mp.setVec4("u_skyAmbient", skyAmb);
    mp.setVec4("u_groundAmbient", gndAmb);
    mp.setVec4("u_fogColor", fogCol);
    mp.setVec4("u_camPos", camPos);
    mp.setVec4("u_highlight", hiCol);
    mp.setInt("u_tex", 0);
    mp.setInt("u_compTex", 1);

    rlBindShaderBuffer(m_modelRects, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_modelTex);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, m_compositeTex ? m_compositeTex : m_modelTex);
    glActiveTexture(GL_TEXTURE0);

    for (const auto& g : groups)
    {
        auto it = m_primMeshes.find(g.mesh);
        if (it == m_primMeshes.end() || it->second.indexCount == 0) continue;
        glBindVertexArray(it->second.vao);
        // RAYLIB-GAP 3.2: raw glDrawElementsInstancedBaseInstance with GL_UNSIGNED_SHORT.
        glDrawElementsInstancedBaseInstance(GL_TRIANGLES, static_cast<GLsizei>(it->second.indexCount), GL_UNSIGNED_SHORT,
            nullptr, static_cast<GLsizei>(g.count), g.first);
    }
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

void Renderer::drawModels(const FrameView& view)
{
    drawModelGroups(view, false, m_modelGroups);
}

void Renderer::drawTranslucentModels(const FrameView& view)
{
    drawModelGroups(view, true, m_translucentModelGroups);
}

void Renderer::releaseModelResources()
{
    for (auto& [k, m] : m_primMeshes)
    {
        if (m.vao) glDeleteVertexArrays(1, &m.vao);
        if (m.vertices) glDeleteBuffers(1, &m.vertices);
        if (m.indices) glDeleteBuffers(1, &m.indices);
    }
    m_primMeshes.clear();
    if (m_modelProg) rlUnloadShaderProgram(m_modelProg);
    if (m_modelInstances) glDeleteBuffers(1, &m_modelInstances);
    if (m_modelRects) rlUnloadShaderBuffer(m_modelRects);
    if (m_modelTex) glDeleteTextures(1, &m_modelTex);
    if (m_compositeTex) glDeleteTextures(1, &m_compositeTex);
    m_modelProg = 0;
    m_modelInstances = m_modelRects = 0;
    m_modelTex = m_compositeTex = 0;
}

} // namespace bq::client
