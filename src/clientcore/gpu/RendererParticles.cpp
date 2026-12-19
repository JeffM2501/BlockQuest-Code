#include "gpu/Renderer.h"
#include "gpu/GlInterop.h"
#include "gpu/RendererInternal.h"

#include "bq/core/Log.h"

#include <algorithm>
#include <cstring>

namespace bq::client
{

using namespace rdetail;

bool Renderer::createParticleResources(const vfs::Vfs& /*vfs*/)
{
    m_particleProg = loadGlslProgram("particle", "particle", m_shaderSource).id;
    if (!m_particleProg)
    {
        BQ_LOG_WARN("gpu", "particle shader unavailable (effects won't draw)");
        return true;
    }

    glGenBuffers(1, &m_particleInstances);
    glBindBuffer(GL_ARRAY_BUFFER, m_particleInstances);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(sizeof(vfx::ParticleInstance) * kMaxParticleInstances), nullptr, GL_DYNAMIC_DRAW);

    glGenVertexArrays(1, &m_particleVao);
    glBindVertexArray(m_particleVao);
    for (u32 i = 0; i < 4; ++i)
    {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, 4, GL_FLOAT, GL_FALSE, sizeof(vfx::ParticleInstance), reinterpret_cast<void*>(static_cast<uintptr_t>(i * 16)));
        glVertexAttribDivisor(i, 1);
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    vfx::ParticleAtlas white;
    white.size = 1;
    white.rgba = {255, 255, 255, 255};
    return setParticleAtlas(white);
}

bool Renderer::setParticleAtlas(const vfx::ParticleAtlas& atlas)
{
    if (!m_particleProg || atlas.size <= 0 || atlas.rgba.empty()) return false;
    u32 tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, atlas.size, atlas.size, 0, GL_RGBA, GL_UNSIGNED_BYTE, atlas.rgba.data());
    glBindTexture(GL_TEXTURE_2D, 0);

    if (m_particleTex) glDeleteTextures(1, &m_particleTex);
    m_particleTex = tex;
    return true;
}

void Renderer::uploadParticles(const vfx::ParticleDrawList& list)
{
    m_particleAdd = m_particleAlpha = 0;
    m_stats.particles = 0;
    if (!m_particleProg) return;
    const u32 add = static_cast<u32>(std::min<size_t>(list.additive.size(), kMaxParticleInstances));
    const u32 alpha = static_cast<u32>(std::min<size_t>(list.alpha.size(), kMaxParticleInstances - add));
    const u32 total = add + alpha;
    if (total == 0) return;

    glBindBuffer(GL_ARRAY_BUFFER, m_particleInstances);
    if (add > 0)
        glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(add * sizeof(vfx::ParticleInstance)), list.additive.data());
    if (alpha > 0)
        glBufferSubData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(add * sizeof(vfx::ParticleInstance)),
            static_cast<GLsizeiptr>(alpha * sizeof(vfx::ParticleInstance)), list.alpha.data());
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    m_particleAdd = add;
    m_particleAlpha = alpha;
    m_stats.particles = total;
}

void Renderer::drawParticles(const FrameView& view, u32 lightCount)
{
    if (!m_particleProg || (m_particleAdd == 0 && m_particleAlpha == 0)) return;

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GEQUAL);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);

    GlProgram pp{m_particleProg};
    glUseProgram(pp.id);
    pp.setMat4("u_viewProj", view.viewProj);
    float camPos[4], sunDir[4], sunCol[4], skyAmb[4], gndAmb[4], fogCol[4], misc[4];
    put(camPos, view.cameraPos, view.fogEnd);
    put(sunDir, view.sunDir, view.sunIntensity);
    put(sunCol, view.sunColor);
    put(skyAmb, view.skyAmbient);
    put(gndAmb, view.groundAmbient);
    put(fogCol, view.horizon, view.fogStart);
    pp.setVec4("u_camPos", camPos);
    pp.setVec4("u_sunDir", sunDir);
    pp.setVec4("u_sunColor", sunCol);
    pp.setVec4("u_skyAmbient", skyAmb);
    pp.setVec4("u_groundAmbient", gndAmb);
    pp.setVec4("u_fogColor", fogCol);
    pp.setInt("u_tex", 0);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_particleTex);
    rlBindShaderBuffer(m_lights, 2);
    glBindVertexArray(m_particleVao);

    if (m_particleAdd > 0)
    {
        misc[0] = 0.0f;
        misc[1] = static_cast<float>(lightCount);
        misc[2] = misc[3] = 0.0f;
        pp.setVec4("u_misc", misc);
        glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ZERO, GL_ONE);
        glDrawArraysInstancedBaseInstance(GL_TRIANGLES, 0, 6, static_cast<GLsizei>(m_particleAdd), 0);
    }
    if (m_particleAlpha > 0)
    {
        misc[0] = 1.0f;
        misc[1] = static_cast<float>(lightCount);
        misc[2] = misc[3] = 0.0f;
        pp.setVec4("u_misc", misc);
        glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glDrawArraysInstancedBaseInstance(GL_TRIANGLES, 0, 6, static_cast<GLsizei>(m_particleAlpha), m_particleAdd);
    }
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

void Renderer::releaseParticleResources()
{
    if (m_particleProg) rlUnloadShaderProgram(m_particleProg);
    if (m_particleVao) glDeleteVertexArrays(1, &m_particleVao);
    if (m_particleInstances) glDeleteBuffers(1, &m_particleInstances);
    if (m_particleTex) glDeleteTextures(1, &m_particleTex);
    m_particleProg = 0;
    m_particleVao = m_particleInstances = m_particleTex = 0;
}

} // namespace bq::client
