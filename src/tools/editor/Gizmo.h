#pragma once
// ImGuizmo-backed transform and bounding-box handles over the 3D view (Stage 7 Editor). Works on a
// world matrix: the caller turns the result back into its own transform or primitive bounds.
#include "ViewCamera.h"

#include <glm/gtc/quaternion.hpp>
#include <glm/vec4.hpp>

namespace bq::editor
{

enum class GizmoMode { Select, Move, Rotate, Scale, Bounds };

struct GizmoView
{
    glm::mat4 viewProj{1.0f};
    client::ViewCamera camera;
    glm::vec2 size{1.0f}; // window pixels
    glm::vec4 rect{0.0f}; // 3D viewport rect (x, y, w, h)
    glm::vec2 mouse{0.0f};
    bool mouseDown = false;    // left button held
    bool mouseClicked = false; // pressed this frame
    bool allowHover = true;    // false when an ImGui window owns the mouse
    int id = 0;                // unique ImGuizmo ID when multiple viewports draw gizmos
};

struct GizmoResult
{
    bool hovered = false;  // the mouse is over a handle (don't start a selection click)
    bool active = false;   // dragging
    bool changed = false;  // `matrix` changed this frame
    bool released = false; // a drag ended this frame (break undo merging)
};

class Gizmo
{
public:
    GizmoMode mode = GizmoMode::Move;
    bool localAxes = false;   // move / rotate along the object's axes instead of the world's
    bool snapEnabled = false; // snap transforms to the steps below
    float moveSnap = 0.05f;   // metres
    float rotateSnap = 15.0f; // degrees
    float scaleSnap = 0.1f;   // factor

    void beginFrame();
    GizmoResult manipulate(const GizmoView& v, glm::mat4& matrix);
    GizmoResult manipulate(const GizmoView& v, glm::mat4& matrix, GizmoMode overrideMode);
    GizmoResult manipulateBounds(const GizmoView& v, glm::mat4& matrix, const float localBounds[6], const float* boundsSnap = nullptr);
    void cancel();
    bool dragging() const;

private:
    GizmoResult run(const GizmoView& v, glm::mat4& matrix, int op, const float* localBounds, const float* boundsSnap);

    int m_usingId = -1;
    bool m_styleInit = false;
};

} // namespace bq::editor
