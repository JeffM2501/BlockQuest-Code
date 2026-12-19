#pragma once
// Internal OpenGL 4.3 / rlgl interop helpers for the raylib test branch.
// Not for use outside src/clientcore/gpu/.

#include "bq/core/Types.h"

#include <raylib.h>
#include <rlgl.h>
// RAYLIB-GAP 3.12: raylib's bundled GLAD isn't a public header, so we include it directly from
// raylib/src/external/glad.h (without GLAD_GL_IMPLEMENTATION, linking against raylib.lib's defs).
#include "external/glad.h"

#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <string>

namespace bq::client::rdetail
{

// RAYLIB-GAP 3.4: glClipControl is GL 4.5 / ARB_clip_control (not in raylib's GL 4.3 glad.h).
#ifndef GL_LOWER_LEFT
#define GL_LOWER_LEFT 0x8CA1
#endif
#ifndef GL_NEGATIVE_ONE_TO_ONE
#define GL_NEGATIVE_ONE_TO_ONE 0x935E
#endif
#ifndef GL_ZERO_TO_ONE
#define GL_ZERO_TO_ONE 0x935F
#endif

using PfnGlClipControl = void(GLAD_API_PTR*)(GLenum origin, GLenum depth);
extern PfnGlClipControl pfnGlClipControl;

bool initGlExtensions();

// Restores default rlgl/GL state after raw GL rendering (RAYLIB-GAP 3.12).
void restoreRlglState();

struct GlProgram
{
    u32 id = 0;
    void destroy();
    int loc(const char* name) const;
    void setMat4(const char* name, const glm::mat4& m) const;
    void setVec4(const char* name, const float v[4]) const;
    void setVec4(const char* name, const glm::vec4& v) const;
    void setInt(const char* name, int v) const;
};

GlProgram loadGlslProgram(const char* vsName, const char* fsName, std::string& shaderSource);

} // namespace bq::client::rdetail
