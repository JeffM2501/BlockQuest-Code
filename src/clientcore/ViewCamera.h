#pragma once
// An editor-style camera (Stage 7): orbit around a target, pan, zoom, and fly. Pure maths, so the
// Editor and any client tool share it. Reversed-Z projection to match the Renderer.
#include "bq/core/Types.h"

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace bq::client
{

struct Ray
{
    glm::vec3 origin{0.0f};
    glm::vec3 dir{0.0f, 0.0f, -1.0f};
};

class ViewCamera
{
public:
    glm::vec3 target{0.0f, 1.0f, 0.0f};
    float yaw = 0.6f;    // radians around +y; 0 looks toward -z
    float pitch = -0.45f; // radians; negative looks down
    float distance = 8.0f;
    float fovDegrees = 60.0f;
    float nearPlane = 0.02f, farPlane = 2000.0f;
    bool orthographic = false;
    float orthoHeight = 4.0f; // world metres across the full window height (scaled by lens.w)
    glm::vec3 upHint{0.0f, 1.0f, 0.0f};
    // Where the view sits in the window: centre (NDC) and size (fraction of the window). The
    // Editor shows the 3D view between docked panels, so it centres the projection there; rays
    // and projected overlays follow because they go through viewProj().
    glm::vec4 lens{0.0f, 0.0f, 1.0f, 1.0f};

    glm::vec3 forward() const;
    glm::vec3 right() const;
    glm::vec3 eye() const { return target - forward() * distance; }

    void orbit(float dYaw, float dPitch);
    // Moves the target in the view plane by a screen fraction of the view (keeps the point under
    // the cursor roughly under it).
    void pan(float dxFraction, float dyFraction);
    void zoom(float wheelSteps);
    // Moves eye and target together (WASD fly), metres in camera space (x right, y up, z forward).
    void fly(const glm::vec3& move);
    // Looks at a box from the current direction, far enough to fit it.
    void frame(const glm::vec3& lo, const glm::vec3& hi);

    glm::mat4 view() const;
    glm::mat4 projection(float aspect) const;
    glm::mat4 viewProj(float aspect) const { return projection(aspect) * view(); }
    // Ray through a pixel of a `size` viewport (origin top-left).
    Ray ray(glm::vec2 pixel, glm::vec2 size) const;
};

// World point to pixel; false when behind the camera.
bool projectToScreen(const glm::mat4& viewProj, const glm::vec3& p, glm::vec2 size, glm::vec2& out);
// Clips a world segment to the part in front of the camera and projects it; false if none is.
bool projectSegment(const glm::mat4& viewProj, glm::vec3 a, glm::vec3 b, glm::vec2 size, glm::vec2& outA, glm::vec2& outB);

} // namespace bq::client
