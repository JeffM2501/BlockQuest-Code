#pragma once
// Move / rotate / scale handles drawn with ImGui over the 3D view (Stage 7 Editor). Works on a
// world matrix: the caller turns the result back into its own transform.
#include "ViewCamera.h"

#include <glm/gtc/quaternion.hpp>

namespace bq::editor
{

enum class GizmoMode { Move, Rotate, Scale };

struct GizmoView
{
    glm::mat4 viewProj{1.0f};
    client::ViewCamera camera;
    glm::vec2 size{1.0f};  // viewport pixels
    glm::vec2 mouse{0.0f};
    bool mouseDown = false;   // left button held
    bool mouseClicked = false; // pressed this frame
    bool allowHover = true;   // false when ImGui owns the mouse
};

struct GizmoResult
{
    bool hovered = false; // the mouse is over a handle (don't start a selection click)
    bool active = false;  // dragging
    bool changed = false; // `matrix` changed this frame
    bool released = false; // a drag ended this frame (break undo merging)
};

class Gizmo
{
public:
    GizmoMode mode = GizmoMode::Move;
    bool localAxes = false; // move along the object's axes instead of the world's
    float moveSnap = 0.0f;  // metres; 0 = free
    float rotateSnap = 0.0f; // degrees
    float scaleSnap = 0.0f;

    GizmoResult manipulate(const GizmoView& v, glm::mat4& matrix);
    bool dragging() const { return m_axis >= 0; }

private:
    int m_axis = -1; // 0..2 while dragging
    glm::mat4 m_start{1.0f};
    glm::vec3 m_origin{0.0f}, m_dir{0.0f}, m_startVec{0.0f};
    float m_startT = 0.0f, m_size = 1.0f;
};

} // namespace bq::editor
