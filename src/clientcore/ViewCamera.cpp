#include "ViewCamera.h"

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <cmath>

namespace bq::client
{

glm::vec3 ViewCamera::forward() const
{
    return glm::normalize(glm::vec3(std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch)));
}

glm::vec3 ViewCamera::right() const { return glm::normalize(glm::cross(forward(), upHint)); }

void ViewCamera::orbit(float dYaw, float dPitch)
{
    if (orthographic) return;
    yaw += dYaw;
    pitch = std::clamp(pitch + dPitch, -1.55f, 1.55f);
}

void ViewCamera::pan(float dx, float dy)
{
    const float h = orthographic ? orthoHeight : 2.0f * distance * std::tan(glm::radians(fovDegrees) * 0.5f);
    const glm::vec3 up = glm::normalize(glm::cross(right(), forward()));
    target += (-right() * dx + up * dy) * h;
}

void ViewCamera::zoom(float steps)
{
    if (orthographic) orthoHeight = std::clamp(orthoHeight * std::pow(0.85f, steps), 0.2f, 200.0f);
    else distance = std::clamp(distance * std::pow(0.85f, steps), 0.1f, 1500.0f);
}

void ViewCamera::fly(const glm::vec3& m)
{
    const glm::vec3 up = glm::normalize(glm::cross(right(), forward()));
    target += right() * m.x + up * m.y + forward() * m.z;
}

void ViewCamera::frame(const glm::vec3& lo, const glm::vec3& hi)
{
    target = (lo + hi) * 0.5f;
    const float radius = std::max(0.25f, glm::length(hi - lo) * 0.5f);
    if (orthographic) orthoHeight = radius * 2.4f;
    else distance = radius / std::sin(glm::radians(fovDegrees) * 0.5f) * 1.1f;
}

glm::mat4 ViewCamera::view() const { return glm::lookAtRH(eye(), target, upHint); }

glm::mat4 ViewCamera::projection(float aspect) const
{
    const float sx = std::max(lens.z, 0.05f), sy = std::max(lens.w, 0.05f);
    glm::mat4 p;
    if (orthographic)
    {
        const float halfH = orthoHeight * 0.5f;
        const float halfW = halfH * (aspect * sx / sy);
        p = glm::orthoRH_ZO(-halfW, halfW, -halfH, halfH, farPlane, nearPlane); // reversed Z
    }
    else
    {
        p = glm::perspectiveRH_ZO(glm::radians(fovDegrees), aspect * sx / sy, farPlane, nearPlane); // reversed Z
    }
    glm::mat4 shift(1.0f); // scale and move clip space x / y into the lens rectangle
    shift[0][0] = sx;
    shift[1][1] = sy;
    shift[3][0] = lens.x;
    shift[3][1] = lens.y;
    return shift * p;
}

Ray ViewCamera::ray(glm::vec2 pixel, glm::vec2 size) const
{
    const float aspect = size.y > 0.0f ? size.x / size.y : 1.0f;
    const glm::mat4 inv = glm::inverse(viewProj(aspect));
    const glm::vec2 ndc{pixel.x / std::max(1.0f, size.x) * 2.0f - 1.0f, 1.0f - pixel.y / std::max(1.0f, size.y) * 2.0f};
    glm::vec4 n = inv * glm::vec4(ndc, 1.0f, 1.0f); // reversed Z: 1 is the near plane
    glm::vec4 f = inv * glm::vec4(ndc, 0.5f, 1.0f);
    n /= n.w;
    f /= f.w;
    return {glm::vec3(n), glm::normalize(glm::vec3(f - n))};
}

bool projectToScreen(const glm::mat4& viewProj, const glm::vec3& p, glm::vec2 size, glm::vec2& out)
{
    const glm::vec4 c = viewProj * glm::vec4(p, 1.0f);
    if (c.w <= 1e-4f) return false;
    out = {(c.x / c.w * 0.5f + 0.5f) * size.x, (0.5f - c.y / c.w * 0.5f) * size.y};
    return true;
}

bool projectSegment(const glm::mat4& viewProj, glm::vec3 a, glm::vec3 b, glm::vec2 size, glm::vec2& outA, glm::vec2& outB)
{
    glm::vec4 ca = viewProj * glm::vec4(a, 1.0f), cb = viewProj * glm::vec4(b, 1.0f);
    constexpr float kMinW = 1e-3f;
    if (ca.w < kMinW && cb.w < kMinW) return false;
    if (ca.w < kMinW) ca = glm::mix(ca, cb, (kMinW - ca.w) / (cb.w - ca.w));
    else if (cb.w < kMinW) cb = glm::mix(cb, ca, (kMinW - cb.w) / (ca.w - cb.w));
    outA = {(ca.x / ca.w * 0.5f + 0.5f) * size.x, (0.5f - ca.y / ca.w * 0.5f) * size.y};
    outB = {(cb.x / cb.w * 0.5f + 0.5f) * size.x, (0.5f - cb.y / cb.w * 0.5f) * size.y};
    return true;
}

} // namespace bq::client
