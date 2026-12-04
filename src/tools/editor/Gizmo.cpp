#include "Gizmo.h"

#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace bq::editor
{

namespace
{

constexpr float kPi = 3.14159265f;
constexpr float kPickPixels = 7.0f;
const ImU32 kAxisColor[3] = {IM_COL32(230, 70, 70, 255), IM_COL32(90, 210, 90, 255), IM_COL32(80, 130, 240, 255)};
constexpr ImU32 kActiveColor = IM_COL32(255, 220, 60, 255);

ImVec2 iv(glm::vec2 p) { return {p.x, p.y}; }

float distToSegment(glm::vec2 p, glm::vec2 a, glm::vec2 b)
{
    const glm::vec2 ab = b - a;
    const float t = std::clamp(glm::dot(p - a, ab) / std::max(1e-6f, glm::dot(ab, ab)), 0.0f, 1.0f);
    return glm::length(p - (a + ab * t));
}

// Parameter along the line (o, d) closest to the ray.
float closestOnLine(const client::Ray& r, glm::vec3 o, glm::vec3 d)
{
    const glm::vec3 w = o - r.origin;
    const float b = glm::dot(d, r.dir), dd = glm::dot(w, d), e = glm::dot(w, r.dir);
    const float denom = 1.0f - b * b;
    if (std::abs(denom) < 1e-5f) return 0.0f;
    return (b * e - dd) / denom;
}

bool rayPlane(const client::Ray& r, glm::vec3 p, glm::vec3 n, glm::vec3& hit)
{
    const float den = glm::dot(n, r.dir);
    if (std::abs(den) < 1e-5f) return false;
    const float t = glm::dot(p - r.origin, n) / den;
    if (t < 0.0f) return false;
    hit = r.origin + r.dir * t;
    return true;
}

float snapTo(float v, float step) { return step > 0.0f ? std::round(v / step) * step : v; }

} // namespace

GizmoResult Gizmo::manipulate(const GizmoView& v, glm::mat4& matrix)
{
    GizmoResult res;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const glm::vec3 pos = glm::vec3(matrix[3]);
    const float dist = glm::length(v.camera.eye() - pos);
    const float size = std::max(0.01f, dist * 0.16f); // constant on screen
    glm::vec3 axes[3];
    for (int i = 0; i < 3; ++i)
    {
        const bool local = mode != GizmoMode::Move || localAxes;
        const glm::vec3 a = local ? glm::vec3(matrix[i]) : glm::vec3(i == 0, i == 1, i == 2);
        axes[i] = glm::length(a) > 1e-6f ? glm::normalize(a) : glm::vec3(i == 0, i == 1, i == 2);
    }
    const client::Ray ray = v.camera.ray(v.mouse, v.size);

    // Hover: the closest handle within a few pixels.
    int hover = -1;
    if (m_axis < 0 && v.allowHover)
    {
        float best = kPickPixels;
        for (int i = 0; i < 3; ++i)
        {
            float d = 1e9f;
            if (mode == GizmoMode::Rotate)
            {
                const glm::vec3 u = glm::normalize(glm::cross(axes[i], std::abs(axes[i].y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)));
                const glm::vec3 w = glm::cross(axes[i], u);
                glm::vec2 prev{}, cur{};
                bool hasPrev = false;
                for (int s = 0; s <= 48; ++s)
                {
                    const float t = static_cast<float>(s) / 48.0f * 2.0f * kPi;
                    const bool ok = client::projectToScreen(v.viewProj, pos + (u * std::cos(t) + w * std::sin(t)) * size, v.size, cur);
                    if (ok && hasPrev) d = std::min(d, distToSegment(v.mouse, prev, cur));
                    prev = cur;
                    hasPrev = ok;
                }
            }
            else
            {
                glm::vec2 a, b;
                if (client::projectSegment(v.viewProj, pos, pos + axes[i] * size, v.size, a, b)) d = distToSegment(v.mouse, a, b);
            }
            if (d < best)
            {
                best = d;
                hover = i;
            }
        }
    }
    res.hovered = hover >= 0;

    // Start a drag.
    if (m_axis < 0 && hover >= 0 && v.mouseClicked)
    {
        m_axis = hover;
        m_start = matrix;
        m_origin = pos;
        m_dir = axes[hover];
        m_size = size;
        if (mode == GizmoMode::Rotate)
        {
            glm::vec3 hit;
            m_startVec = rayPlane(ray, pos, m_dir, hit) ? hit - pos : glm::vec3(0.0f);
        }
        else m_startT = closestOnLine(ray, m_origin, m_dir);
    }

    // Drag.
    if (m_axis >= 0)
    {
        res.active = true;
        if (!v.mouseDown)
        {
            m_axis = -1;
            res.released = true;
            res.active = false;
        }
        else
        {
            glm::mat4 next = m_start;
            if (mode == GizmoMode::Move)
            {
                const float t = snapTo(closestOnLine(ray, m_origin, m_dir) - m_startT, moveSnap);
                next = glm::translate(glm::mat4(1.0f), m_dir * t) * m_start;
            }
            else if (mode == GizmoMode::Scale)
            {
                const float f = std::max(0.01f, 1.0f + snapTo((closestOnLine(ray, m_origin, m_dir) - m_startT) / m_size, scaleSnap));
                glm::vec3 s(1.0f);
                s[m_axis] = f;
                next = glm::scale(m_start, s);
            }
            else
            {
                glm::vec3 hit;
                if (rayPlane(ray, m_origin, m_dir, hit) && glm::length(m_startVec) > 1e-5f)
                {
                    const glm::vec3 a = glm::normalize(m_startVec), b = glm::normalize(hit - m_origin);
                    float angle = std::atan2(glm::dot(glm::cross(a, b), m_dir), glm::dot(a, b));
                    angle = glm::radians(snapTo(glm::degrees(angle), rotateSnap));
                    next = glm::translate(glm::mat4(1.0f), m_origin) * glm::rotate(glm::mat4(1.0f), angle, m_dir) * glm::translate(glm::mat4(1.0f), -m_origin) * m_start;
                }
            }
            if (next != matrix)
            {
                matrix = next;
                res.changed = true;
            }
        }
    }

    // Draw.
    for (int i = 0; i < 3; ++i)
    {
        const ImU32 col = (m_axis == i || (m_axis < 0 && hover == i)) ? kActiveColor : kAxisColor[i];
        const glm::vec3 p = glm::vec3(matrix[3]);
        if (mode == GizmoMode::Rotate)
        {
            const glm::vec3 u = glm::normalize(glm::cross(axes[i], std::abs(axes[i].y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)));
            const glm::vec3 w = glm::cross(axes[i], u);
            for (int s = 0; s < 48; ++s)
            {
                const float t0 = static_cast<float>(s) / 48.0f * 2.0f * kPi, t1 = static_cast<float>(s + 1) / 48.0f * 2.0f * kPi;
                glm::vec2 a, b;
                if (client::projectSegment(v.viewProj, p + (u * std::cos(t0) + w * std::sin(t0)) * size, p + (u * std::cos(t1) + w * std::sin(t1)) * size, v.size, a, b))
                    dl->AddLine(iv(a), iv(b), col, 2.5f);
            }
        }
        else
        {
            glm::vec2 a, b;
            if (!client::projectSegment(v.viewProj, p, p + axes[i] * size, v.size, a, b)) continue;
            dl->AddLine(iv(a), iv(b), col, 3.0f);
            if (mode == GizmoMode::Move) dl->AddCircleFilled(iv(b), 6.0f, col);
            else dl->AddRectFilled(ImVec2(b.x - 5, b.y - 5), ImVec2(b.x + 5, b.y + 5), col);
        }
    }
    return res;
}

} // namespace bq::editor
