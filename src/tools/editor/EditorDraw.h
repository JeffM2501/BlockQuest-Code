#pragma once
// Overlay drawing for the 3D view (Stage 7): world-space lines, boxes and labels drawn with
// ImGui's background draw list, so they sit over the scene and under the panels.
#include "EditorTool.h"
#include "ViewCamera.h"

#include <glm/mat4x4.hpp>
#include <imgui.h>

namespace bq::editor
{

inline ImVec2 iv(glm::vec2 p) { return {p.x, p.y}; }

inline void wireLine(const EditorContext& ctx, glm::vec3 a, glm::vec3 b, ImU32 col, float thickness = 1.5f)
{
    glm::vec2 sa, sb;
    if (client::projectSegment(ctx.view.viewProj, a, b, ctx.view.size, sa, sb)) ImGui::GetBackgroundDrawList()->AddLine(iv(sa), iv(sb), col, thickness);
}

// A wire box (12 edges) through `m` applied to the unit cube centred on the origin.
inline void wireBox(const EditorContext& ctx, const glm::mat4& m, ImU32 col, float thickness = 1.5f)
{
    static const int edges[12][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}, {4, 5}, {5, 7}, {7, 6}, {6, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    glm::vec3 c[8];
    for (int i = 0; i < 8; ++i) c[i] = glm::vec3(m * glm::vec4((i & 1) ? 0.5f : -0.5f, (i & 2) ? 0.5f : -0.5f, (i & 4) ? 0.5f : -0.5f, 1.0f));
    for (const auto& e : edges) wireLine(ctx, c[e[0]], c[e[1]], col, thickness);
}

// A wire quad (4 edges) through `m` applied to the unit XZ plane centred on the origin.
inline void wirePlane(const EditorContext& ctx, const glm::mat4& m, ImU32 col, float thickness = 1.5f)
{
    const glm::vec3 c[4] = {glm::vec3(m * glm::vec4(-0.5f, 0.0f, -0.5f, 1.0f)), glm::vec3(m * glm::vec4(0.5f, 0.0f, -0.5f, 1.0f)),
        glm::vec3(m * glm::vec4(0.5f, 0.0f, 0.5f, 1.0f)), glm::vec3(m * glm::vec4(-0.5f, 0.0f, 0.5f, 1.0f))};
    for (int i = 0; i < 4; ++i) wireLine(ctx, c[i], c[(i + 1) & 3], col, thickness);
}

inline void wirePrimitive(const EditorContext& ctx, model::Primitive p, const glm::mat4& m, ImU32 col, float thickness = 1.5f)
{
    if (p == model::Primitive::Plane) wirePlane(ctx, m, col, thickness);
    else if (p != model::Primitive::None) wireBox(ctx, m, col, thickness);
}

// An axis-aligned wire box between two corners (world metres).
inline void wireAabb(const EditorContext& ctx, glm::vec3 lo, glm::vec3 hi, ImU32 col, float thickness = 1.5f)
{
    const glm::vec3 c[8] = {{lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {lo.x, hi.y, lo.z}, {hi.x, hi.y, lo.z}, {lo.x, lo.y, hi.z}, {hi.x, lo.y, hi.z},
        {lo.x, hi.y, hi.z}, {hi.x, hi.y, hi.z}};
    static const int edges[12][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}, {4, 5}, {5, 7}, {7, 6}, {6, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& e : edges) wireLine(ctx, c[e[0]], c[e[1]], col, thickness);
}

inline void label(const EditorContext& ctx, glm::vec3 p, ImU32 col, const char* text)
{
    glm::vec2 s;
    if (client::projectToScreen(ctx.view.viewProj, p, ctx.view.size, s)) ImGui::GetBackgroundDrawList()->AddText(iv(s), col, text);
}

// A filled horizontal quad (y fixed) between two x/z corners.
inline void fillQuadY(const EditorContext& ctx, float y, glm::vec2 lo, glm::vec2 hi, ImU32 col)
{
    glm::vec2 s[4];
    const glm::vec3 c[4] = {{lo.x, y, lo.y}, {hi.x, y, lo.y}, {hi.x, y, hi.y}, {lo.x, y, hi.y}};
    for (int i = 0; i < 4; ++i)
        if (!client::projectToScreen(ctx.view.viewProj, c[i], ctx.view.size, s[i])) return;
    ImGui::GetBackgroundDrawList()->AddQuadFilled(iv(s[0]), iv(s[1]), iv(s[2]), iv(s[3]), col);
}

inline ImU32 rgbaToImGui(u32 c) { return IM_COL32((c >> 24) & 0xFF, (c >> 16) & 0xFF, (c >> 8) & 0xFF, 255); }

// Wire sphere (3 great circles) through `m` with given local radius.
inline void wireSphere(const EditorContext& ctx, const glm::mat4& m, float radius, ImU32 col, float thickness = 1.5f)
{
    constexpr int kSegs = 24;
    constexpr float kTwoPi = 6.28318530718f;
    auto ring = [&](int a, int b)
    {
        glm::vec3 prev(0.0f);
        for (int i = 0; i <= kSegs; ++i)
        {
            const float ang = kTwoPi * static_cast<float>(i) / static_cast<float>(kSegs);
            glm::vec3 p(0.0f);
            p[a] = std::cos(ang) * radius;
            p[b] = std::sin(ang) * radius;
            const glm::vec3 wp = glm::vec3(m * glm::vec4(p, 1.0f));
            if (i > 0) wireLine(ctx, prev, wp, col, thickness);
            prev = wp;
        }
    };
    ring(0, 2);
    ring(0, 1);
    ring(1, 2);
}

// Wire cylinder (top/bottom circles + 4 vertical ribs) along local Y through `m`.
inline void wireCylinder(const EditorContext& ctx, const glm::mat4& m, float radius, float height, ImU32 col, float thickness = 1.5f)
{
    constexpr int kSegs = 24;
    constexpr float kTwoPi = 6.28318530718f;
    const float hh = height * 0.5f;
    for (float y : {-hh, hh})
    {
        glm::vec3 prev(0.0f);
        for (int i = 0; i <= kSegs; ++i)
        {
            const float ang = kTwoPi * static_cast<float>(i) / static_cast<float>(kSegs);
            const glm::vec3 wp = glm::vec3(m * glm::vec4(std::cos(ang) * radius, y, std::sin(ang) * radius, 1.0f));
            if (i > 0) wireLine(ctx, prev, wp, col, thickness);
            prev = wp;
        }
    }
    for (int k = 0; k < 4; ++k)
    {
        const float ang = kTwoPi * static_cast<float>(k) / 4.0f;
        const float cx = std::cos(ang) * radius, cz = std::sin(ang) * radius;
        wireLine(ctx, glm::vec3(m * glm::vec4(cx, -hh, cz, 1.0f)), glm::vec3(m * glm::vec4(cx, hh, cz, 1.0f)), col, thickness);
    }
}

// Wire capsule (2 cap rings + 4 ribs + 4 hemisphere arcs) along local Y through `m`.
inline void wireCapsule(const EditorContext& ctx, const glm::mat4& m, float radius, float height, ImU32 col, float thickness = 1.5f)
{
    const float halfSeg = std::max(0.0f, height * 0.5f - radius);
    if (halfSeg <= 1e-4f)
    {
        wireSphere(ctx, m, radius, col, thickness);
        return;
    }
    constexpr int kSegs = 24;
    constexpr int kArc = 12;
    constexpr float kPi = 3.14159265359f;
    constexpr float kTwoPi = 6.28318530718f;
    for (float y : {-halfSeg, halfSeg})
    {
        glm::vec3 prev(0.0f);
        for (int i = 0; i <= kSegs; ++i)
        {
            const float ang = kTwoPi * static_cast<float>(i) / static_cast<float>(kSegs);
            const glm::vec3 wp = glm::vec3(m * glm::vec4(std::cos(ang) * radius, y, std::sin(ang) * radius, 1.0f));
            if (i > 0) wireLine(ctx, prev, wp, col, thickness);
            prev = wp;
        }
    }
    for (int k = 0; k < 4; ++k)
    {
        const float ang = kTwoPi * static_cast<float>(k) / 4.0f;
        const float cx = std::cos(ang) * radius, cz = std::sin(ang) * radius;
        wireLine(ctx, glm::vec3(m * glm::vec4(cx, -halfSeg, cz, 1.0f)), glm::vec3(m * glm::vec4(cx, halfSeg, cz, 1.0f)), col, thickness);
    }
    auto domeArc = [&](float cy, float sign, bool inX)
    {
        glm::vec3 prev(0.0f);
        for (int i = 0; i <= kArc; ++i)
        {
            const float ang = kPi * static_cast<float>(i) / static_cast<float>(kArc);
            const float c = std::cos(ang) * radius, s = std::sin(ang) * radius * sign;
            const glm::vec3 lp = inX ? glm::vec3(c, cy + s, 0.0f) : glm::vec3(0.0f, cy + s, c);
            const glm::vec3 wp = glm::vec3(m * glm::vec4(lp, 1.0f));
            if (i > 0) wireLine(ctx, prev, wp, col, thickness);
            prev = wp;
        }
    };
    domeArc(halfSeg, 1.0f, true);
    domeArc(halfSeg, 1.0f, false);
    domeArc(-halfSeg, -1.0f, true);
    domeArc(-halfSeg, -1.0f, false);
}

} // namespace bq::editor
