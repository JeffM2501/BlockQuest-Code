#include "gpu/Renderer.h"
#include "gpu/GlInterop.h"
#include "gpu/RendererInternal.h"
#include "gpu/WorldMarks.h"

#include "bq/core/Clock.h"
#include "bq/core/Log.h"
#include "bq/model/ModelDraw.h"
#include "bq/vfs/Vfs.h"

#include <imgui.h>
#include <imgui_impl_opengl3.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <utility>

namespace bq::client
{

using namespace rdetail;

bool Renderer::init(const vfs::Vfs& /*vfs*/, const std::string& /*preferredDriver*/, bool /*debugLayer*/,
    const BlockRegistry& blocks, bool vsync)
{
    if (!initGlExtensions()) return false;

    if (const auto* r = reinterpret_cast<const char*>(glGetString(GL_RENDERER)))
        m_deviceName = r;
    m_driver = "OpenGL 4.3 (raylib)";
    BQ_LOG_INFO("gpu", "raylib GL 4.3 ready on '{}'", m_deviceName);

    setVsync(vsync);
    glGenVertexArrays(1, &m_emptyVao);

    // Note: loadColorGrade() is called by ClientApp/EditorApp, and shaders are loaded from shaders/*.glsl.
    vfs::Vfs dummyVfs;
    if (!createPipelines(dummyVfs)) return false;
    if (!createPalette(blocks)) return false;
    if (!createAvatarResources()) return false;
    if (!createModelResources(dummyVfs)) return false;
    if (!createParticleResources(dummyVfs)) return false;
    if (!createSignResources(dummyVfs)) return false;

    m_lights = rlLoadShaderBuffer(sizeof(GpuPointLight) * kMaxPointLights, nullptr, RL_DYNAMIC_DRAW);
    if (!m_lights)
    {
        BQ_LOG_ERROR("gpu", "light SSBO creation failed");
        return false;
    }

    m_ready = true;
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

bool Renderer::createPipelines(const vfs::Vfs& /*vfs*/)
{
    m_skyProg = loadGlslProgram("sky", "sky", m_shaderSource).id;
    m_voxelProg = loadGlslProgram("voxel", "voxel", m_shaderSource).id;
    m_waterProg = loadGlslProgram("voxel", "water", m_shaderSource).id;
    m_entityProg = loadGlslProgram("entity", "entity", m_shaderSource).id;
    m_gradeProg = loadGlslProgram("grade", "grade", m_shaderSource).id;
    m_fsaaProg = loadGlslProgram("fsaa", "fsaa", m_shaderSource).id;
    m_uiProg = loadGlslProgram("ui", "ui", m_shaderSource).id;
    m_markProg = loadGlslProgram("mark", "ui", m_shaderSource).id;

    const bool ok = m_skyProg && m_voxelProg && m_entityProg && m_gradeProg;
    if (!ok) BQ_LOG_ERROR("gpu", "core GLSL shader program creation failed");
    if (!m_fsaaProg) BQ_LOG_WARN("gpu", "FSAA shader unavailable (skipping post-grade AA)");
    if (!m_waterProg) BQ_LOG_WARN("gpu", "water shader unavailable");
    if (!m_uiProg) BQ_LOG_WARN("gpu", "UI shader unavailable");
    if (!m_markProg) BQ_LOG_WARN("gpu", "world mark shader unavailable");
    return ok;
}

void Renderer::ensureTargets(u32 w, u32 h)
{
    if (m_sceneFbo && m_sceneTex && m_depthTex && m_gradeFbo && m_gradeTex && w == m_depthW && h == m_depthH) return;
    if (m_sceneFbo) glDeleteFramebuffers(1, &m_sceneFbo);
    if (m_sceneTex) glDeleteTextures(1, &m_sceneTex);
    if (m_depthTex) glDeleteTextures(1, &m_depthTex);
    if (m_gradeFbo) glDeleteFramebuffers(1, &m_gradeFbo);
    if (m_gradeTex) glDeleteTextures(1, &m_gradeTex);

    glGenTextures(1, &m_sceneTex);
    glBindTexture(GL_TEXTURE_2D, m_sceneTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, static_cast<GLsizei>(w), static_cast<GLsizei>(h), 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    // RAYLIB-GAP 3.5: rlLoadTextureDepth uses unsized GL_DEPTH_COMPONENT, not GL_DEPTH_COMPONENT32F.
    glGenTextures(1, &m_depthTex);
    glBindTexture(GL_TEXTURE_2D, m_depthTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, static_cast<GLsizei>(w), static_cast<GLsizei>(h), 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenFramebuffers(1, &m_sceneFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_sceneFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_sceneTex, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m_depthTex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        BQ_LOG_ERROR("gpu", "scene FBO ({}x{}) incomplete", w, h);

    // LDR graded colour target for post-grade FSAA (GL_LINEAR needed for subpixel edge taps).
    glGenTextures(1, &m_gradeTex);
    glBindTexture(GL_TEXTURE_2D, m_gradeTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(w), static_cast<GLsizei>(h), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    glGenFramebuffers(1, &m_gradeFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_gradeFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_gradeTex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        BQ_LOG_ERROR("gpu", "grade FBO ({}x{}) incomplete", w, h);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    m_depthW = w;
    m_depthH = h;
}

void Renderer::drawWorldPass(const FrameView& view, u32 lightCount, u32 avatarCount, const float jig[8])
{
    // 1. Sky pass (no depth test/write, no culling).
    {
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glDisable(GL_CULL_FACE);
        glDisable(GL_BLEND);
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);

        GlProgram sky{m_skyProg};
        glUseProgram(sky.id);
        sky.setMat4("u_invViewProj", view.skyInvViewProj);
        float sunDir[4], zenith[4], horizon[4], ground[4];
        put(sunDir, view.sunDir);
        put(zenith, view.zenith);
        put(horizon, view.horizon);
        put(ground, view.horizon * 0.55f);
        sky.setVec4("u_sunDir", sunDir);
        sky.setVec4("u_zenith", zenith);
        sky.setVec4("u_horizon", horizon);
        sky.setVec4("u_ground", ground);

        glBindVertexArray(m_emptyVao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }

    // 2. Opaque voxel chunks (front-to-back).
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

        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_GEQUAL);
        glDepthMask(GL_TRUE);
        if (view.wireframe)
        {
            glDisable(GL_CULL_FACE);
            glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
        }
        else
        {
            glEnable(GL_CULL_FACE);
            glCullFace(GL_BACK);
            glFrontFace(GL_CCW);
            glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        }

        GlProgram vox{m_voxelProg};
        glUseProgram(vox.id);
        vox.setMat4("u_viewProj", view.viewProj);
        vox.setVec4("u_sunDir", su.sunDir);
        vox.setVec4("u_sunColor", su.sunColor);
        vox.setVec4("u_skyAmbient", su.skyAmbient);
        vox.setVec4("u_groundAmbient", su.groundAmbient);
        vox.setVec4("u_fogColor", su.fogColor);
        vox.setVec4("u_camPos", su.camPos);
        vox.setVec4("u_misc", su.misc);
        vox.setVec4("u_highlightCell", su.highlightCell);
        vox.setVec4("u_highlightColor", su.highlightColor);
        vox.setVec4("u_caveLight", su.caveLight);
        vox.setVec4("u_jiggleCentre", jig);
        vox.setVec4("u_jiggleScale", jig + 4);
        vox.setInt("u_atlas", 0);

        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_atlas);
        rlBindShaderBuffer(m_palette, 1);
        rlBindShaderBuffer(m_lights, 2);
        rlBindShaderBuffer(m_lookup, 3);

        const int originLoc = vox.loc("u_chunkOrigin");
        u32 boundPage = UINT32_MAX;
        for (const auto& d : draws)
        {
            if (d.mesh->indexCount == 0) continue;
            const float origin[4] = {d.origin.x, d.origin.y, d.origin.z, 0.0f};
            if (originLoc >= 0) glUniform4fv(originLoc, 1, origin);
            if (d.mesh->vertices.page != boundPage)
            {
                boundPage = d.mesh->vertices.page;
                glBindVertexArray(m_pages[boundPage].vao);
            }
            // RAYLIB-GAP 3.2, 3.3: raw glDrawElementsBaseVertex with GL_UNSIGNED_INT.
            const GLint baseVtx = static_cast<GLint>(d.mesh->vertices.offset / sizeof(MeshVertex));
            glDrawElementsBaseVertex(GL_TRIANGLES, static_cast<GLsizei>(d.mesh->indexCount), GL_UNSIGNED_INT,
                reinterpret_cast<const void*>(static_cast<uintptr_t>(d.mesh->indices.offset)), baseVtx);
            ++m_stats.drawn;
            m_stats.triangles += d.mesh->indexCount / 3;
        }
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    }

    // 3. Remote-player avatars.
    if (avatarCount > 0)
    {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_GEQUAL);
        glDepthMask(GL_TRUE);
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        glFrontFace(GL_CCW);

        GlProgram ent{m_entityProg};
        glUseProgram(ent.id);
        ent.setMat4("u_viewProj", view.viewProj);
        float sunDir[4], sunCol[4], skyAmb[4], gndAmb[4], fogCol[4], camPos[4], hiCol[4];
        put(sunDir, view.sunDir, view.sunIntensity);
        put(sunCol, view.sunColor);
        put(skyAmb, view.skyAmbient);
        put(gndAmb, view.groundAmbient);
        put(fogCol, view.horizon, view.fogStart);
        put(camPos, view.cameraPos, view.fogEnd);
        put(hiCol, view.highlightColor);
        ent.setVec4("u_sunDir", sunDir);
        ent.setVec4("u_sunColor", sunCol);
        ent.setVec4("u_skyAmbient", skyAmb);
        ent.setVec4("u_groundAmbient", gndAmb);
        ent.setVec4("u_fogColor", fogCol);
        ent.setVec4("u_camPos", camPos);
        ent.setVec4("u_highlight", hiCol);

        glBindVertexArray(m_avatarVao);
        glDrawArraysInstanced(GL_TRIANGLES, 0, 36, static_cast<GLsizei>(avatarCount));
    }
    m_stats.avatars = avatarCount;

    // 4. Models and signposts.
    drawModels(view);
    if (!view.wireframe) drawSigns(view, lightCount);

    // 5. Water (back-to-front, blended, no depth writes, no culling).
    if (m_waterProg && !view.wireframe)
    {
        bool bound = false;
        GlProgram wat{m_waterProg};
        int originLoc = -1;
        u32 boundPage = UINT32_MAX;
        for (auto it = draws.rbegin(); it != draws.rend(); ++it)
        {
            const auto& d = *it;
            if (d.mesh->waterCount == 0) continue;
            if (!bound)
            {
                glEnable(GL_DEPTH_TEST);
                glDepthFunc(GL_GEQUAL);
                glDepthMask(GL_FALSE);
                glDisable(GL_CULL_FACE);
                glEnable(GL_BLEND);
                glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

                su.misc[3] = view.underwater ? 1.0f : 0.0f;
                glUseProgram(wat.id);
                wat.setMat4("u_viewProj", view.viewProj);
                wat.setVec4("u_sunDir", su.sunDir);
                wat.setVec4("u_sunColor", su.sunColor);
                wat.setVec4("u_skyAmbient", su.skyAmbient);
                wat.setVec4("u_groundAmbient", su.groundAmbient);
                wat.setVec4("u_fogColor", su.fogColor);
                wat.setVec4("u_camPos", su.camPos);
                wat.setVec4("u_misc", su.misc);
                wat.setVec4("u_jiggleCentre", jig);
                wat.setVec4("u_jiggleScale", jig + 4);
                wat.setInt("u_atlas", 0);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, m_atlas);
                rlBindShaderBuffer(m_palette, 1);
                rlBindShaderBuffer(m_lookup, 3);
                originLoc = wat.loc("u_chunkOrigin");
                bound = true;
            }
            const float origin[4] = {d.origin.x, d.origin.y, d.origin.z, 0.0f};
            if (originLoc >= 0) glUniform4fv(originLoc, 1, origin);
            if (d.mesh->vertices.page != boundPage)
            {
                boundPage = d.mesh->vertices.page;
                glBindVertexArray(m_pages[boundPage].vao);
            }
            const GLint baseVtx = static_cast<GLint>(d.mesh->vertices.offset / sizeof(MeshVertex));
            const uintptr_t idxOff = d.mesh->indices.offset + static_cast<uintptr_t>(d.mesh->indexCount) * sizeof(u32);
            glDrawElementsBaseVertex(GL_TRIANGLES, static_cast<GLsizei>(d.mesh->waterCount), GL_UNSIGNED_INT,
                reinterpret_cast<const void*>(idxOff), baseVtx);
            m_stats.triangles += d.mesh->waterCount / 3;
        }
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }

    if (!view.wireframe) drawTranslucentModels(view);
    if (!view.wireframe) drawParticles(view, lightCount);
}

bool Renderer::renderFrame(const FrameView& view, ImDrawData* imgui, const ui::DrawList* uiList, const ui::Atlas* uiAtlas)
{
    if (!m_ready) return false;
    const bool uiQueuedInImgui = std::exchange(m_uiQueuedInImgui, false);

    // Flush any pending raylib batch draws before touching raw GL state (RAYLIB-GAP 3.12).
    rlDrawRenderBatchActive();

    auto t0 = Clock::now();
    flushUploads();
    const bool haveUi = uiList && uiAtlas && !uiList->commands.empty() && uploadUi(*uiList, *uiAtlas);
    m_stats.uploadMs = secondsSince(t0) * 1000.0;

    // Point lights.
    const u32 lightCount = static_cast<u32>(std::min<size_t>(view.lights.size(), kMaxPointLights));
    if (lightCount > 0)
        rlUpdateShaderBuffer(m_lights, view.lights.data(), lightCount * sizeof(GpuPointLight), 0);

    // Avatar instances.
    const u32 avatarCount = static_cast<u32>(std::min<size_t>(view.avatars.size(), kMaxAvatarInstances));
    if (avatarCount > 0)
    {
        glBindBuffer(GL_ARRAY_BUFFER, m_instances);
        glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(avatarCount * sizeof(AvatarInstance)), view.avatars.data());
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }

    if (view.models) uploadModels(*view.models, view.cameraPos);
    else
    {
        m_modelGroups.clear();
        m_translucentModelGroups.clear();
    }
    if (view.particles) uploadParticles(*view.particles);
    else m_particleAdd = m_particleAlpha = 0;
    const bool haveMarks = view.marks && !view.marks->empty() && uploadMarks(*view.marks);

    t0 = Clock::now();
    const int rw = GetRenderWidth();
    const int rh = GetRenderHeight();
    m_stats.acquireMs = secondsSince(t0) * 1000.0;
    if (rw <= 0 || rh <= 0) return false;
    m_width = static_cast<u32>(rw);
    m_height = static_cast<u32>(rh);
    ensureTargets(m_width, m_height);

    // ---- World pass (linear HDR FBO, reversed Z) ----
    // RAYLIB-GAP 3.4: glClipControl + reversed Z depth func & clear.
    pfnGlClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);
    glBindFramebuffer(GL_FRAMEBUFFER, m_sceneFbo);
    glViewport(0, 0, static_cast<GLsizei>(m_width), static_cast<GLsizei>(m_height));
    glDisable(GL_SCISSOR_TEST);
    glClearDepth(0.0);
    glDepthMask(GL_TRUE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    m_stats.meshes = static_cast<u32>(m_meshes.size());
    m_stats.drawn = m_stats.culled = 0;
    m_stats.triangles = 0;
    const float jig[8] = {view.jiggleCell.x + 0.5f, view.jiggleCell.y + 0.5f, view.jiggleCell.z + 0.5f, view.jiggleBlock ? 1.0f : 0.0f,
        view.jiggleScale.x, view.jiggleScale.y, view.jiggleScale.z, static_cast<float>(view.jiggleMaterial)};

    if (view.subViews.empty())
    {
        drawWorldPass(view, lightCount, avatarCount, jig);
    }
    else
    {
        glEnable(GL_SCISSOR_TEST);
        for (const SubView& sv : view.subViews)
        {
            const int x0 = std::clamp(static_cast<int>(std::floor(sv.rect.x)), 0, static_cast<int>(m_width));
            const int y0 = std::clamp(static_cast<int>(std::floor(sv.rect.y)), 0, static_cast<int>(m_height));
            const int x1 = std::clamp(static_cast<int>(std::ceil(sv.rect.x + sv.rect.z)), 0, static_cast<int>(m_width));
            const int y1 = std::clamp(static_cast<int>(std::ceil(sv.rect.y + sv.rect.w)), 0, static_cast<int>(m_height));
            const int w = x1 - x0, h = y1 - y0;
            if (w <= 0 || h <= 0) continue;

            const int glY = static_cast<int>(m_height) - y1;
            glViewport(x0, glY, w, h);
            glScissor(x0, glY, w, h);

            FrameView sub = view;
            sub.subViews.clear();
            sub.viewProj = sv.viewProj;
            sub.skyInvViewProj = sv.skyInvViewProj;
            sub.cameraPos = sv.cameraPos;
            drawWorldPass(sub, lightCount, avatarCount, jig);
        }
        glDisable(GL_SCISSOR_TEST);
    }

    // ---- Colour grade pass -> graded FBO (or directly to default FBO if FSAA unavailable) ----
    glBindFramebuffer(GL_FRAMEBUFFER, m_fsaaProg ? m_gradeFbo : 0);
    glViewport(0, 0, static_cast<GLsizei>(m_width), static_cast<GLsizei>(m_height));
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    {
        GradeUniforms gu{};
        const ColorGrade& g = m_grade;
        gu.tone[0] = std::exp2(g.exposure);
        gu.tone[1] = g.contrast;
        gu.tone[2] = g.saturation;
        gu.tone[3] = 1.0f / g.gamma;
        put(gu.balance, g.whiteBalance, g.curve == ToneCurve::Neutral ? 1.0f : 0.0f);
        put(gu.lift, g.lift, g.vignette);
        put(gu.gain, g.gain, m_height ? static_cast<float>(m_width) / static_cast<float>(m_height) : 1.0f);

        GlProgram grade{m_gradeProg};
        glUseProgram(grade.id);
        grade.setInt("u_scene", 0);
        grade.setVec4("u_tone", gu.tone);
        grade.setVec4("u_balance", gu.balance);
        grade.setVec4("u_lift", gu.lift);
        grade.setVec4("u_gain", gu.gain);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_sceneTex);
        glBindVertexArray(m_emptyVao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }

    // ---- FSAA post-processing pass -> default framebuffer ----
    if (m_fsaaProg)
    {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        GlProgram fsaa{m_fsaaProg};
        glUseProgram(fsaa.id);
        fsaa.setInt("u_graded", 0);
        const float ts[4] = {
            1.0f / static_cast<float>(m_width),
            1.0f / static_cast<float>(m_height),
            static_cast<float>(m_width),
            static_cast<float>(m_height),
        };
        fsaa.setVec4("u_texelSize", ts);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_gradeTex);
        glBindVertexArray(m_emptyVao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }

    // ---- World marks (if any) ----
    if (haveMarks) drawMarks(*view.marks);

    // Restore default GL clip control before ImGui / raylib overlay.
    pfnGlClipControl(GL_LOWER_LEFT, GL_NEGATIVE_ONE_TO_ONE);

    // ---- Overlay pass: Game UI + ImGui ----
    const bool drawImgui = imgui && imgui->DisplaySize.x > 0 && imgui->DisplaySize.y > 0;
    if (drawImgui || haveUi)
    {
        const bool viaImgui = drawImgui && uiQueuedInImgui;
        m_uiFrameList = haveUi ? uiList : nullptr;
        if (haveUi && !viaImgui) drawUi();
        if (drawImgui) ImGui_ImplOpenGL3_RenderDrawData(imgui);
        m_uiFrameList = nullptr;
    }

    if (!m_capturePath.empty()) writeCapture();

    restoreRlglState();
    m_stats.submitMs = 0.0;
    return true;
}

void Renderer::writeCapture()
{
    const std::string path = std::move(m_capturePath);
    m_capturePath.clear();
    const u32 w = m_width, h = m_height;
    std::vector<u8> raw(static_cast<size_t>(w) * h * 4);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, static_cast<GLsizei>(w), static_cast<GLsizei>(h), GL_RGBA, GL_UNSIGNED_BYTE, raw.data());
    // OpenGL glReadPixels is bottom-up; flip vertically for PNG.
    std::vector<u8> rgba(raw.size());
    const size_t row = static_cast<size_t>(w) * 4;
    for (u32 y = 0; y < h; ++y)
    {
        const u8* srcRow = raw.data() + static_cast<size_t>(h - 1 - y) * row;
        u8* dstRow = rgba.data() + static_cast<size_t>(y) * row;
        std::memcpy(dstRow, srcRow, row);
        for (u32 x = 0; x < w; ++x) dstRow[x * 4 + 3] = 255;
    }
    const auto png = model::encodePng(static_cast<i32>(w), static_cast<i32>(h), rgba);
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    BQ_LOG_INFO("gpu", "captured {}x{} frame to {}", w, h, path);
}

bool Renderer::setVsync(bool vsync)
{
    if (vsync)
    {
        SetWindowState(FLAG_VSYNC_HINT);
        m_vsync = true;
        m_presentMode = "vsync";
    }
    else
    {
        ClearWindowState(FLAG_VSYNC_HINT);
        m_vsync = false;
        m_presentMode = "immediate";
    }
    BQ_LOG_INFO("gpu", "present mode {}{}", m_presentMode, m_vsync ? "" : " (uncapped)");
    return true;
}

void Renderer::shutdown()
{
    if (!m_ready) return;
    clearMeshes();
    releaseModelResources();
    releaseParticleResources();
    releaseSignResources();
    releaseMarkResources();
    for (auto& page : m_pages)
    {
        if (page.vao) glDeleteVertexArrays(1, &page.vao);
        if (page.buffer) glDeleteBuffers(1, &page.buffer);
    }
    m_pages.clear();

    for (u32* p : {&m_skyProg, &m_voxelProg, &m_waterProg, &m_entityProg, &m_gradeProg, &m_fsaaProg, &m_uiProg, &m_markProg})
    {
        if (*p) rlUnloadShaderProgram(*p);
        *p = 0;
    }
    if (m_sceneFbo) glDeleteFramebuffers(1, &m_sceneFbo);
    if (m_sceneTex) glDeleteTextures(1, &m_sceneTex);
    if (m_depthTex) glDeleteTextures(1, &m_depthTex);
    if (m_gradeFbo) glDeleteFramebuffers(1, &m_gradeFbo);
    if (m_gradeTex) glDeleteTextures(1, &m_gradeTex);
    m_sceneFbo = m_sceneTex = m_depthTex = m_gradeFbo = m_gradeTex = 0;
    m_sceneFbo = m_sceneTex = m_depthTex = 0;

    if (m_uiTexture) glDeleteTextures(1, &m_uiTexture);
    if (m_uiVao) glDeleteVertexArrays(1, &m_uiVao);
    if (m_uiVertices) glDeleteBuffers(1, &m_uiVertices);
    m_uiTexture = m_uiVao = m_uiVertices = 0;

    if (m_avatarVao) glDeleteVertexArrays(1, &m_avatarVao);
    if (m_cube) glDeleteBuffers(1, &m_cube);
    if (m_instances) glDeleteBuffers(1, &m_instances);
    m_avatarVao = m_cube = m_instances = 0;

    if (m_palette) rlUnloadShaderBuffer(m_palette);
    if (m_lights) rlUnloadShaderBuffer(m_lights);
    if (m_lookup) rlUnloadShaderBuffer(m_lookup);
    if (m_atlas) glDeleteTextures(1, &m_atlas);
    m_palette = m_lights = m_lookup = m_atlas = 0;

    if (m_emptyVao) glDeleteVertexArrays(1, &m_emptyVao);
    m_emptyVao = 0;
    m_ready = false;
}

} // namespace bq::client
