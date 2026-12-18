#include "Gizmo.h"

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <imgui.h>
#include <ImGuizmo.h>

#include <algorithm>

namespace bq::editor
{

void Gizmo::beginFrame()
{
    ImGuizmo::BeginFrame();
    if (!m_styleInit)
    {
        m_styleInit = true;
        ImGuizmo::Style& s = ImGuizmo::GetStyle();
        s.TranslationLineThickness = 3.0f;
        s.TranslationLineArrowSize = 7.0f;
        s.RotationLineThickness = 2.5f;
        s.RotationOuterLineThickness = 3.0f;
        s.ScaleLineThickness = 3.0f;
        s.ScaleLineCircleSize = 6.5f;
        s.CenterCircleSize = 6.0f;
        ImGuizmo::SetGizmoSizeClipSpace(0.14f);
    }
}

void Gizmo::cancel()
{
    if (m_usingId >= 0 || ImGuizmo::IsUsingAny())
    {
        ImGuizmo::Enable(false);
        ImGuizmo::Enable(true);
    }
    m_usingId = -1;
}

bool Gizmo::dragging() const
{
    return m_usingId >= 0 || ImGuizmo::IsUsingAny();
}

GizmoResult Gizmo::manipulate(const GizmoView& v, glm::mat4& matrix)
{
    return manipulate(v, matrix, mode);
}

GizmoResult Gizmo::manipulate(const GizmoView& v, glm::mat4& matrix, GizmoMode overrideMode)
{
    ImGuizmo::OPERATION op;
    switch (overrideMode)
    {
        case GizmoMode::Move: op = ImGuizmo::TRANSLATE; break;
        case GizmoMode::Rotate: op = ImGuizmo::ROTATE; break;
        case GizmoMode::Scale: op = ImGuizmo::SCALE; break;
        case GizmoMode::Select:
        case GizmoMode::Bounds:
        default:
        {
            GizmoResult res;
            if (m_usingId >= 0)
            {
                cancel();
                res.released = true;
            }
            return res;
        }
    }
    return run(v, matrix, static_cast<int>(op), nullptr, nullptr);
}

GizmoResult Gizmo::manipulateBounds(const GizmoView& v, glm::mat4& matrix, const float localBounds[6], const float* boundsSnap)
{
    return run(v, matrix, static_cast<int>(ImGuizmo::BOUNDS), localBounds, snapEnabled ? boundsSnap : nullptr);
}

GizmoResult Gizmo::run(const GizmoView& v, glm::mat4& matrix, int opInt, const float* localBounds, const float* boundsSnap)
{
    GizmoResult res;
    const auto op = static_cast<ImGuizmo::OPERATION>(opInt);
    const glm::vec4 rect = (v.rect.z > 1.0f && v.rect.w > 1.0f) ? v.rect : glm::vec4(0.0f, 0.0f, std::max(1.0f, v.size.x), std::max(1.0f, v.size.y));
    const float aspect = rect.z / rect.w;
    ImGuizmo::PushID(v.id);
    struct PopId
    {
        ~PopId() { ImGuizmo::PopID(); }
    } popId;
    const glm::mat4 viewMat = v.camera.view();
    // ImGuizmo expects standard near-to-far clip depth for its behind-camera check.
    glm::mat4 projMat;
    if (v.camera.orthographic)
    {
        const float halfH = v.camera.orthoHeight * 0.5f;
        const float halfW = halfH * aspect;
        projMat = glm::orthoRH_ZO(-halfW, halfW, -halfH, halfH, v.camera.nearPlane, v.camera.farPlane);
    }
    else
    {
        projMat = glm::perspectiveRH_ZO(glm::radians(v.camera.fovDegrees), aspect, v.camera.nearPlane, v.camera.farPlane);
    }

    const bool usingOther = ImGuizmo::IsUsingAny() && !ImGuizmo::IsUsing();
    const bool usingBefore = (m_usingId == v.id) || ImGuizmo::IsUsing();
    const glm::vec4 clip = projMat * viewMat * matrix[3];
    if (clip.z < 0.002f && !usingBefore)
    {
        if (m_usingId == v.id)
        {
            res.released = true;
            m_usingId = -1;
        }
        return res;
    }

    ImGuizmo::SetOrthographic(v.camera.orthographic);
    ImGuizmo::SetRect(rect.x, rect.y, rect.z, rect.w);

    // Block activating handles when clicking over an ImGui window or Alt-orbiting, without greying out on hover.
    const bool blockActivate = (!v.allowHover || ImGui::GetIO().KeyAlt || usingOther) && !usingBefore;
    ImGuizmo::Enable(!blockActivate || !ImGui::IsMouseDown(ImGuiMouseButton_Left));

    const ImGuizmo::MODE space = (localAxes || op == ImGuizmo::SCALE || op == ImGuizmo::BOUNDS) ? ImGuizmo::LOCAL : ImGuizmo::WORLD;
    float snapVals[3] = {0.0f, 0.0f, 0.0f};
    const float* snapPtr = nullptr;
    if (snapEnabled)
    {
        if (op == ImGuizmo::TRANSLATE && moveSnap > 0.0f)
        {
            snapVals[0] = snapVals[1] = snapVals[2] = moveSnap;
            snapPtr = snapVals;
        }
        else if (op == ImGuizmo::ROTATE && rotateSnap > 0.0f)
        {
            snapVals[0] = rotateSnap;
            snapPtr = snapVals;
        }
        else if (op == ImGuizmo::SCALE && scaleSnap > 0.0f)
        {
            snapVals[0] = snapVals[1] = snapVals[2] = scaleSnap;
            snapPtr = snapVals;
        }
    }

    glm::mat4 next = matrix;
    const bool manipulated = ImGuizmo::Manipulate(
        glm::value_ptr(viewMat), glm::value_ptr(projMat), op, space, glm::value_ptr(next), nullptr, snapPtr, localBounds, boundsSnap);
    ImGuizmo::Enable(true);

    const bool usingNow = ImGuizmo::IsUsing();
    res.active = usingNow;
    res.hovered = !usingOther && (usingNow || (v.allowHover && ImGuizmo::GetHoveredHandleType() != ImGuizmo::MT_NONE));
    res.released = (m_usingId == v.id) && !usingNow;
    if (usingNow) m_usingId = v.id;
    else if (m_usingId == v.id) m_usingId = -1;

    if (manipulated && next != matrix)
    {
        matrix = next;
        res.changed = true;
    }
    return res;
}

} // namespace bq::editor
