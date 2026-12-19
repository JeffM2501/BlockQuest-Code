#include "gpu/Renderer.h"
#include "gpu/GlInterop.h"
#include "gpu/RendererInternal.h"

#include "bq/core/Log.h"

#include <algorithm>
#include <vector>

namespace bq::client
{

using namespace rdetail;

namespace
{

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

bool Renderer::createSignResources(const vfs::Vfs& /*vfs*/)
{
    m_signProg = loadGlslProgram("sign", "sign", m_shaderSource).id;
    if (!m_signProg) BQ_LOG_WARN("gpu", "sign shader unavailable");
    return true;
}

u32 Renderer::createSignTexture(const u8* rgba, i32 w, i32 h)
{
    if (!m_ready || !m_signProg || !rgba || w <= 0 || h <= 0) return 0;
    std::vector<std::vector<u8>> levels{std::vector<u8>(rgba, rgba + static_cast<size_t>(w) * h * 4)};
    std::vector<std::pair<i32, i32>> sizes{{w, h}};
    while (sizes.back().first > 1 || sizes.back().second > 1)
    {
        i32 nw = 0, nh = 0;
        levels.push_back(halve(levels.back(), sizes.back().first, sizes.back().second, nw, nh));
        sizes.emplace_back(nw, nh);
    }
    u32 tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(levels.size() - 1));
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, 8.0f);
    for (size_t i = 0; i < levels.size(); ++i)
    {
        glTexImage2D(GL_TEXTURE_2D, static_cast<GLint>(i), GL_SRGB8_ALPHA8, sizes[i].first, sizes[i].second, 0, GL_RGBA,
            GL_UNSIGNED_BYTE, levels[i].data());
    }
    glBindTexture(GL_TEXTURE_2D, 0);

    const u32 id = m_nextSignTexture++;
    m_signTextures[id] = tex;
    return id;
}

void Renderer::releaseSignTexture(u32 id)
{
    if (auto it = m_signTextures.find(id); it != m_signTextures.end())
    {
        if (it->second) glDeleteTextures(1, &it->second);
        m_signTextures.erase(it);
    }
}

void Renderer::drawSigns(const FrameView& view, u32 lightCount)
{
    if (!m_signProg || !view.signs || view.signs->empty()) return;

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GEQUAL);
    glDepthMask(GL_TRUE);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
    glDisable(GL_BLEND);

    GlProgram sp{m_signProg};
    glUseProgram(sp.id);
    sp.setMat4("u_viewProj", view.viewProj);
    float sunDir[4], sunCol[4], skyAmb[4], gndAmb[4], fogCol[4], camPos[4], misc[4];
    put(sunDir, view.sunDir, view.sunIntensity);
    put(sunCol, view.sunColor);
    put(skyAmb, view.skyAmbient);
    put(gndAmb, view.groundAmbient);
    put(fogCol, view.horizon, view.fogStart);
    put(camPos, view.cameraPos, view.fogEnd);
    misc[0] = 0.0f;
    misc[1] = static_cast<float>(lightCount);
    misc[2] = misc[3] = 0.0f;
    sp.setVec4("u_sunDir", sunDir);
    sp.setVec4("u_sunColor", sunCol);
    sp.setVec4("u_skyAmbient", skyAmb);
    sp.setVec4("u_groundAmbient", gndAmb);
    sp.setVec4("u_fogColor", fogCol);
    sp.setVec4("u_camPos", camPos);
    sp.setVec4("u_misc", misc);
    sp.setInt("u_tex", 0);

    rlBindShaderBuffer(m_lights, 2);
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(m_emptyVao);

    const int cLoc = sp.loc("u_centre");
    const int rLoc = sp.loc("u_right");
    const int uLoc = sp.loc("u_up");

    for (const SignDraw& s : *view.signs)
    {
        auto it = m_signTextures.find(s.texture);
        if (it == m_signTextures.end() || !it->second) continue;
        float centre[4], right[4], up[4];
        put(centre, s.centre);
        put(right, s.right);
        put(up, s.up);
        if (cLoc >= 0) glUniform4fv(cLoc, 1, centre);
        if (rLoc >= 0) glUniform4fv(rLoc, 1, right);
        if (uLoc >= 0) glUniform4fv(uLoc, 1, up);
        glBindTexture(GL_TEXTURE_2D, it->second);
        glDrawArrays(GL_TRIANGLES, 0, 6);
    }
}

void Renderer::releaseSignResources()
{
    for (auto& [id, tex] : m_signTextures)
        if (tex) glDeleteTextures(1, &tex);
    m_signTextures.clear();
    if (m_signProg) rlUnloadShaderProgram(m_signProg);
    m_signProg = 0;
}

} // namespace bq::client
