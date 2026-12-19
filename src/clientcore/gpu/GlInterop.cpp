#include "gpu/GlInterop.h"

#include "bq/core/Log.h"

#include <GLFW/glfw3.h>
#include <glm/gtc/type_ptr.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>

namespace bq::client::rdetail
{

PfnGlClipControl pfnGlClipControl = nullptr;

bool initGlExtensions()
{
    if (!pfnGlClipControl)
        pfnGlClipControl = reinterpret_cast<PfnGlClipControl>(glfwGetProcAddress("glClipControl"));
    if (!pfnGlClipControl)
    {
        BQ_LOG_ERROR("gpu", "glClipControl (GL 4.5 / ARB_clip_control) unavailable: reversed-Z depth requires it");
        return false;
    }
    return true;
}

void restoreRlglState()
{
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glUseProgram(0);
    if (pfnGlClipControl) pfnGlClipControl(GL_LOWER_LEFT, GL_NEGATIVE_ONE_TO_ONE);
    glDepthFunc(GL_LEQUAL);
    glClearDepth(1.0);
    glDepthMask(GL_TRUE);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
}

void GlProgram::destroy()
{
    if (id != 0)
    {
        rlUnloadShaderProgram(id);
        id = 0;
    }
}

int GlProgram::loc(const char* name) const
{
    return id ? glGetUniformLocation(id, name) : -1;
}

void GlProgram::setMat4(const char* name, const glm::mat4& m) const
{
    const int l = loc(name);
    if (l >= 0) glUniformMatrix4fv(l, 1, GL_FALSE, glm::value_ptr(m));
}

void GlProgram::setVec4(const char* name, const float v[4]) const
{
    const int l = loc(name);
    if (l >= 0) glUniform4fv(l, 1, v);
}

void GlProgram::setVec4(const char* name, const glm::vec4& v) const
{
    const int l = loc(name);
    if (l >= 0) glUniform4fv(l, 1, glm::value_ptr(v));
}

void GlProgram::setInt(const char* name, int v) const
{
    const int l = loc(name);
    if (l >= 0) glUniform1i(l, v);
}

namespace
{

std::string readShaderFile(const char* name, const char* stage)
{
    const std::string rel = std::string("shaders/") + name + "." + stage + ".glsl";
    const std::filesystem::path candidates[] = {
        std::filesystem::path(rel),
        std::filesystem::path(GetApplicationDirectory()) / rel,
        std::filesystem::path(GetApplicationDirectory()) / "../../../../code" / rel,
    };
    for (const auto& p : candidates)
    {
        std::ifstream f(p, std::ios::binary);
        if (!f) continue;
        std::ostringstream ss;
        ss << f.rdbuf();
        return ss.str();
    }
    return {};
}

} // namespace

GlProgram loadGlslProgram(const char* vsName, const char* fsName, std::string& shaderSource)
{
    const std::string vs = readShaderFile(vsName, "vert");
    const std::string fs = readShaderFile(fsName, "frag");
    if (vs.empty() || fs.empty())
    {
        BQ_LOG_ERROR("gpu", "GLSL shader missing: {}.vert.glsl or {}.frag.glsl", vsName, fsName);
        return {};
    }
    const u32 prog = LoadShaderFromMemory(vs.c_str(), fs.c_str()).id;
    if (prog == 0)
    {
        BQ_LOG_ERROR("gpu", "LoadShaderFromMemory({}, {}) failed", vsName, fsName);
        return {};
    }
    shaderSource = "glsl430";
    return GlProgram{prog};
}

} // namespace bq::client::rdetail
