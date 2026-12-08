#pragma once
// Shared pieces of the Renderer translation units (Renderer*.cpp). Not for use outside gpu/.
#include "bq/core/Types.h"

#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>

#include <cmath>
#include <utility>
#include <vector>

namespace bq::client::rdetail
{

inline constexpr u32 kArenaPageBytes = 32u << 20;    // 32 MB per mesh page
inline constexpr u32 kMeshStagingBytes = 16u << 20;  // per-frame upload budget in bytes
inline constexpr u32 kArenaAlign = 256;

// The colour grade pass's uniforms (grade.frag.hlsl, docs/RENDERING_GRADE.md). The world is drawn
// in linear light into an R16G16B16A16_FLOAT target that this pass tonemaps into the window.
struct GradeUniforms
{
    float tone[4];    // x exposure multiplier, y contrast, z saturation, w 1 / gamma
    float balance[4]; // rgb white balance, w curve (0 ACES, 1 Neutral)
    float lift[4];    // rgb lift, w vignette
    float gain[4];    // rgb gain, w aspect
};

struct GpuMaterial
{
    float color[4];
    float params[4];
};

struct ShadingUniforms
{
    float sunDir[4];
    float sunColor[4];
    float skyAmbient[4];
    float groundAmbient[4];
    float fogColor[4];
    float camPos[4];
    float misc[4];
    float highlightCell[4];  // xyz cell, w = 1 when a block glows
    float highlightColor[4]; // rgb linear glow
    float caveLight[4];      // rgb faint light where the sky is not visible (any time of day)
};

struct EntityShading
{
    float sunDir[4];
    float sunColor[4];
    float skyAmbient[4];
    float groundAmbient[4];
    float fogColor[4];
    float camPos[4];
    float highlight[4]; // rgb linear hover glow for flagged instances
};

struct CubeVertex
{
    float pos[3];
    float normal[3];
};

// Unit cube (-0.5..0.5), 36 vertices, counter-clockwise seen from outside.
inline std::vector<CubeVertex> makeCube()
{
    std::vector<CubeVertex> v;
    const glm::vec3 normals[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (const glm::vec3& n : normals)
    {
        // Two tangents spanning the face.
        const glm::vec3 t = std::abs(n.y) > 0.5f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
        const glm::vec3 b = glm::cross(n, t);
        glm::vec3 c[4] = {n * 0.5f - t * 0.5f - b * 0.5f, n * 0.5f + t * 0.5f - b * 0.5f, n * 0.5f + t * 0.5f + b * 0.5f,
            n * 0.5f - t * 0.5f + b * 0.5f};
        if (glm::dot(glm::cross(c[1] - c[0], c[2] - c[0]), n) < 0.0f) std::swap(c[1], c[3]);
        const int idx[6] = {0, 1, 2, 0, 2, 3};
        for (int i : idx) v.push_back({{c[i].x, c[i].y, c[i].z}, {n.x, n.y, n.z}});
    }
    return v;
}

struct SkyUniforms
{
    glm::mat4 invViewProj;
    float sunDir[4];
    float zenith[4];
    float horizon[4];
    float ground[4];
};

inline void put(float out[4], glm::vec3 v, float w = 0.0f)
{
    out[0] = v.x;
    out[1] = v.y;
    out[2] = v.z;
    out[3] = w;
}

inline float srgbToLinear(u32 channel) { return std::pow(static_cast<float>(channel) / 255.0f, 2.2f); }

// Left/right/bottom/top planes of a view-projection (near/far are not needed for culling).
struct Frustum
{
    glm::vec4 planes[4];
    explicit Frustum(const glm::mat4& m)
    {
        const glm::vec4 r0{m[0][0], m[1][0], m[2][0], m[3][0]};
        const glm::vec4 r1{m[0][1], m[1][1], m[2][1], m[3][1]};
        const glm::vec4 r3{m[0][3], m[1][3], m[2][3], m[3][3]};
        planes[0] = r3 + r0;
        planes[1] = r3 - r0;
        planes[2] = r3 + r1;
        planes[3] = r3 - r1;
    }
    bool visible(const glm::vec3& lo, const glm::vec3& hi) const
    {
        for (const auto& p : planes)
        {
            const glm::vec3 v{p.x >= 0 ? hi.x : lo.x, p.y >= 0 ? hi.y : lo.y, p.z >= 0 ? hi.z : lo.z};
            if (p.x * v.x + p.y * v.y + p.z * v.z + p.w < 0.0f) return false;
        }
        return true;
    }
};

} // namespace bq::client::rdetail
