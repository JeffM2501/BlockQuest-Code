#include "QuadViewport.h"

#include "EditorDraw.h"
#include "Gizmo.h"

#include "gpu/Renderer.h"

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace bq::editor
{

void QuadViewport::initOrthoCameras(const EditorTool& tool)
{
    auto setup = [](client::ViewCamera& cam, float yaw, float pitch, glm::vec3 upHint)
    {
        cam = client::ViewCamera{};
        cam.orthographic = true;
        cam.yaw = yaw;
        cam.pitch = pitch;
        cam.upHint = upHint;
        cam.distance = 200.0f;
        cam.nearPlane = 0.1f;
        cam.farPlane = 1000.0f;
        cam.orthoHeight = 3.2f;
        cam.target = {0.0f, 0.9f, 0.0f};
    };
    setup(m_orthoTop, 0.0f, -glm::half_pi<float>(), {0.0f, 0.0f, -1.0f});
    setup(m_orthoFront, glm::pi<float>(), 0.0f, {0.0f, 1.0f, 0.0f});
    setup(m_orthoSide, -glm::half_pi<float>(), 0.0f, {0.0f, 1.0f, 0.0f});

    glm::vec3 lo, hi;
    if (tool.focusBounds(lo, hi))
    {
        m_orthoTop.frame(lo, hi);
        m_orthoFront.frame(lo, hi);
        m_orthoSide.frame(lo, hi);
    }
    m_orthoInit = true;
}

void QuadViewport::toggle(const EditorTool& tool)
{
    enabled = !enabled;
    dragQuad = -1;
    if (enabled && !m_orthoInit) initOrthoCameras(tool);
}

void QuadViewport::frame(const EditorTool& tool, client::ViewCamera& cam)
{
    glm::vec3 lo, hi;
    if (!tool.focusBounds(lo, hi)) return;
    cam.frame(lo, hi);
    if (enabled)
    {
        if (!m_orthoInit) initOrthoCameras(tool);
        m_orthoTop.frame(lo, hi);
        m_orthoFront.frame(lo, hi);
        m_orthoSide.frame(lo, hi);
    }
}

std::array<QuadSlot, 4> QuadViewport::slots(const EditorContext& ctx) const
{
    const glm::vec4 r =
        (ctx.viewRect.z > 1.0f && ctx.viewRect.w > 1.0f) ? ctx.viewRect : glm::vec4(0.0f, 0.0f, std::max(1.0f, ctx.view.size.x), std::max(1.0f, ctx.view.size.y));
    const float hw = std::floor(r.z * 0.5f);
    const float hh = std::floor(r.w * 0.5f);
    return {{
        {QuadKind::Top, "Top (Ortho)", {r.x, r.y, hw, hh}},
        {QuadKind::Perspective, "Perspective", {r.x + hw, r.y, r.z - hw, hh}},
        {QuadKind::Front, "Front (Ortho)", {r.x, r.y + hh, hw, r.w - hh}},
        {QuadKind::Side, "Side (Ortho)", {r.x + hw, r.y + hh, r.z - hw, r.w - hh}},
    }};
}

client::ViewCamera* QuadViewport::camera(EditorContext& ctx, int q)
{
    switch (q)
    {
        case 0: return &m_orthoTop;
        case 1: return ctx.camera;
        case 2: return &m_orthoFront;
        case 3: return &m_orthoSide;
        default: return ctx.camera;
    }
}

int QuadViewport::quadAt(const std::array<QuadSlot, 4>& quadSlots, glm::vec2 pos) const
{
    for (int i = 0; i < 4; ++i)
    {
        const glm::vec4& r = quadSlots[i].rect;
        if (pos.x >= r.x && pos.x < r.x + r.z && pos.y >= r.y && pos.y < r.y + r.w) return i;
    }
    return -1;
}

void QuadViewport::buildSubViews(EditorContext& ctx, client::FrameView& view, const EditorTool& tool)
{
    if (!m_orthoInit) initOrthoCameras(tool);
    const auto quadSlots = slots(ctx);
    view.subViews.reserve(4);
    for (int q = 0; q < 4; ++q)
    {
        const client::ViewCamera* src = camera(ctx, q);
        if (!src || quadSlots[q].rect.z < 1.0f || quadSlots[q].rect.w < 1.0f) continue;
        client::ViewCamera cam = *src;
        cam.lens = {0.0f, 0.0f, 1.0f, 1.0f};
        const float aspect = quadSlots[q].rect.z / quadSlots[q].rect.w;
        client::SubView sv;
        sv.rect = quadSlots[q].rect;
        sv.viewProj = cam.viewProj(aspect);
        const glm::mat4 skyProj = glm::perspectiveRH_ZO(glm::radians(cam.fovDegrees), aspect, cam.farPlane, cam.nearPlane);
        sv.skyInvViewProj = glm::inverse(skyProj * glm::lookAtRH(glm::vec3(0.0f), cam.forward(), cam.upHint));
        sv.cameraPos = cam.eye();
        view.subViews.push_back(sv);
    }
}

int QuadViewport::handleNavigation(EditorContext& ctx, const std::array<QuadSlot, 4>& quadSlots, const EditorTool& tool)
{
    if (!m_orthoInit) initOrthoCameras(tool);
    const ImGuiIO& io = ImGui::GetIO();
    const int hoveredQuad = ctx.viewportMouse ? quadAt(quadSlots, ctx.view.mouse) : -1;

    if (hoveredQuad >= 0 && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Middle) ||
                                ImGui::IsMouseClicked(ImGuiMouseButton_Right) || io.MouseWheel != 0.0f))
        activeQuad = hoveredQuad;

    const bool anyNavDown =
        ImGui::IsMouseDown(ImGuiMouseButton_Middle) || ImGui::IsMouseDown(ImGuiMouseButton_Right) || (ImGui::IsMouseDown(ImGuiMouseButton_Left) && io.KeyAlt);
    if (dragQuad < 0 && anyNavDown && hoveredQuad >= 0 && (!ctx.gizmo || !ctx.gizmo->dragging())) dragQuad = hoveredQuad;
    if (!anyNavDown) dragQuad = -1;

    // Zoom in the hovered quadrant.
    if (hoveredQuad >= 0 && io.MouseWheel != 0.0f)
        if (client::ViewCamera* cam = camera(ctx, hoveredQuad)) cam->zoom(io.MouseWheel);

    // Drag navigation: perspective orbits/pans; orthographic views only pan (no rotate).
    if (dragQuad >= 0 && (!ctx.gizmo || !ctx.gizmo->dragging()) && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f))
    {
        if (client::ViewCamera* cam = camera(ctx, dragQuad))
        {
            const float qh = std::max(1.0f, quadSlots[dragQuad].rect.w);
            if (quadSlots[dragQuad].kind == QuadKind::Perspective)
            {
                if (ImGui::IsMouseDown(ImGuiMouseButton_Right) || (ImGui::IsMouseDown(ImGuiMouseButton_Left) && io.KeyAlt))
                    cam->orbit(io.MouseDelta.x * 0.008f, -io.MouseDelta.y * 0.008f);
                else if (ImGui::IsMouseDown(ImGuiMouseButton_Middle))
                    cam->pan(io.MouseDelta.x / qh, io.MouseDelta.y / qh);
            }
            else if (ImGui::IsMouseDown(ImGuiMouseButton_Middle) || ImGui::IsMouseDown(ImGuiMouseButton_Right) ||
                (ImGui::IsMouseDown(ImGuiMouseButton_Left) && io.KeyAlt))
            {
                cam->pan(io.MouseDelta.x / qh, io.MouseDelta.y / qh);
            }
        }
    }

    // Fly (WASD/QE) in the perspective quadrant when holding RMB.
    if (dragQuad == 1 && ImGui::IsMouseDown(ImGuiMouseButton_Right) && !io.WantTextInput && ctx.camera)
    {
        glm::vec3 move(0.0f);
        if (ImGui::IsKeyDown(ImGuiKey_W)) move.z += 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_S)) move.z -= 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_D)) move.x += 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_A)) move.x -= 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_E)) move.y += 1.0f;
        if (ImGui::IsKeyDown(ImGuiKey_Q)) move.y -= 1.0f;
        if (move != glm::vec3(0.0f))
        {
            const float speed = std::max(2.0f, ctx.camera->distance) * (io.KeyShift ? 3.0f : 1.0f);
            ctx.camera->fly(glm::normalize(move) * speed * io.DeltaTime);
        }
    }

    // F frames the hovered/active quadrant.
    if (!io.WantTextInput && !io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false))
    {
        const int targetQ = hoveredQuad >= 0 ? hoveredQuad : activeQuad;
        glm::vec3 lo, hi;
        if (tool.focusBounds(lo, hi))
            if (client::ViewCamera* cam = camera(ctx, targetQ)) cam->frame(lo, hi);
    }

    return hoveredQuad;
}

client::Ray QuadViewport::rayForQuad(EditorContext& ctx, const std::array<QuadSlot, 4>& quadSlots, int q)
{
    if (q < 0 || q >= 4) return {};
    client::ViewCamera* src = camera(ctx, q);
    if (!src) return {};
    const glm::vec4& qr = quadSlots[q].rect;
    const glm::vec2 sz{std::max(1.0f, ctx.view.size.x), std::max(1.0f, ctx.view.size.y)};
    client::ViewCamera cam = *src;
    cam.lens = {(qr.x + qr.z * 0.5f) / sz.x * 2.0f - 1.0f, 1.0f - (qr.y + qr.w * 0.5f) / sz.y * 2.0f, qr.z / sz.x, qr.w / sz.y};
    return cam.ray(ctx.view.mouse, ctx.view.size);
}

EditorContext QuadViewport::makeSubContext(const EditorContext& ctx, const QuadSlot& slot, client::ViewCamera* src, int q, int hoveredQuad)
{
    const glm::vec2 sz{std::max(1.0f, ctx.view.size.x), std::max(1.0f, ctx.view.size.y)};
    const glm::vec4& qr = slot.rect;

    client::ViewCamera cam = *src;
    cam.lens = {(qr.x + qr.z * 0.5f) / sz.x * 2.0f - 1.0f, 1.0f - (qr.y + qr.w * 0.5f) / sz.y * 2.0f, qr.z / sz.x, qr.w / sz.y};

    EditorContext subCtx = ctx;
    subCtx.camera = src;
    subCtx.viewRect = qr;
    subCtx.view.camera = cam;
    subCtx.view.rect = qr;
    subCtx.view.id = q;
    subCtx.viewportMouse = ctx.viewportMouse && (q == hoveredQuad);
    subCtx.view.allowHover = subCtx.viewportMouse;
    subCtx.view.mouseDown = ImGui::IsMouseDown(ImGuiMouseButton_Left) && ((ctx.gizmo && ctx.gizmo->dragging()) || subCtx.viewportMouse);
    subCtx.view.mouseClicked = ctx.view.mouseClicked && subCtx.viewportMouse;
    return subCtx;
}

void QuadViewport::drawGrid(const EditorContext& subCtx, QuadKind kind)
{
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const glm::mat4& vp = subCtx.view.viewProj;
    const glm::vec2& sz = subCtx.view.size;
    constexpr int kHalf = 16;

    for (int i = -kHalf; i <= kHalf; ++i)
    {
        const float f = static_cast<float>(i);
        const ImU32 col = i == 0 ? IM_COL32(255, 255, 255, 70) : (i % 4 == 0 ? IM_COL32(255, 255, 255, 45) : IM_COL32(255, 255, 255, 22));
        glm::vec3 a0(0.0f), b0(0.0f), a1(0.0f), b1(0.0f);
        if (kind == QuadKind::Top || kind == QuadKind::Perspective)
        {
            a0 = {f, 0.0f, -kHalf};
            b0 = {f, 0.0f, kHalf};
            a1 = {-kHalf, 0.0f, f};
            b1 = {kHalf, 0.0f, f};
        }
        else if (kind == QuadKind::Front)
        {
            a0 = {f, -kHalf, 0.0f};
            b0 = {f, kHalf, 0.0f};
            a1 = {-kHalf, f, 0.0f};
            b1 = {kHalf, f, 0.0f};
        }
        else
        {
            a0 = {0.0f, f, -kHalf};
            b0 = {0.0f, f, kHalf};
            a1 = {0.0f, -kHalf, f};
            b1 = {0.0f, kHalf, f};
        }
        glm::vec2 sa, sb;
        if (client::projectSegment(vp, a0, b0, sz, sa, sb)) dl->AddLine(iv(sa), iv(sb), col);
        if (client::projectSegment(vp, a1, b1, sz, sa, sb)) dl->AddLine(iv(sa), iv(sb), col);
    }

    auto axisLine = [&](glm::vec3 dir, ImU32 col)
    {
        glm::vec2 sa, sb;
        if (client::projectSegment(vp, glm::vec3(0.0f), dir * 2.0f, sz, sa, sb)) dl->AddLine(iv(sa), iv(sb), col, 2.0f);
    };
    if (kind != QuadKind::Side) axisLine({1, 0, 0}, IM_COL32(230, 70, 70, 200));
    if (kind != QuadKind::Top) axisLine({0, 1, 0}, IM_COL32(90, 210, 90, 200));
    if (kind != QuadKind::Front) axisLine({0, 0, 1}, IM_COL32(80, 130, 240, 200));
}

void QuadViewport::drawQuadTitle(ImDrawList* dl, const QuadSlot& slot, bool active)
{
    const ImVec2 ts = ImGui::CalcTextSize(slot.title);
    const ImVec2 p0(slot.rect.x + 8.0f, slot.rect.y + 8.0f);
    const ImVec2 p1(p0.x + ts.x + 12.0f, p0.y + ts.y + 6.0f);
    dl->AddRectFilled(p0, p1, active ? IM_COL32(36, 76, 130, 200) : IM_COL32(22, 24, 30, 185), 4.0f);
    dl->AddText(ImVec2(p0.x + 6.0f, p0.y + 3.0f), IM_COL32(235, 240, 250, 240), slot.title);
}

void QuadViewport::drawChrome(ImDrawList* dl, const EditorContext& ctx, const std::array<QuadSlot, 4>& quadSlots, int activeQuad)
{
    const glm::vec2 sz{std::max(1.0f, ctx.view.size.x), std::max(1.0f, ctx.view.size.y)};
    const glm::vec4 full = (ctx.viewRect.z > 1.0f && ctx.viewRect.w > 1.0f) ? ctx.viewRect : glm::vec4(0.0f, 0.0f, sz.x, sz.y);
    const float sx = quadSlots[0].rect.x + quadSlots[0].rect.z;
    const float sy = quadSlots[0].rect.y + quadSlots[0].rect.w;
    dl->AddLine(ImVec2(sx, full.y), ImVec2(sx, full.y + full.w), IM_COL32(255, 255, 255, 70), 2.0f);
    dl->AddLine(ImVec2(full.x, sy), ImVec2(full.x + full.z, sy), IM_COL32(255, 255, 255, 70), 2.0f);
    const glm::vec4& ar = quadSlots[activeQuad].rect;
    dl->AddRect(ImVec2(ar.x + 1.0f, ar.y + 1.0f), ImVec2(ar.x + ar.z - 1.0f, ar.y + ar.w - 1.0f), IM_COL32(80, 150, 240, 140), 0.0f, 0, 1.5f);
}

bool viewportToolbarButton(const char* label, bool active, const char* tooltip)
{
    if (active)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.50f, 0.84f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.30f, 0.57f, 0.92f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.20f, 0.44f, 0.76f, 1.0f));
    }
    else
    {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.20f, 0.24f, 0.90f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.26f, 0.30f, 0.36f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.22f, 0.26f, 0.32f, 1.0f));
    }
    const bool pressed = ImGui::Button(label);
    ImGui::PopStyleColor(3);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", tooltip);
    return pressed;
}

void drawSnapStepsPopup(Gizmo& g)
{
    if (!ImGui::BeginPopupContextItem("snap_steps")) return;
    ImGui::TextDisabled("Snap steps");
    ImGui::Separator();
    constexpr std::array<float, 5> kMoveSteps = {0.01f, 0.05f, 0.10f, 0.25f, 0.50f};
    if (ImGui::BeginMenu("Move / Bounds (m)"))
    {
        for (float s : kMoveSteps)
            if (ImGui::MenuItem(std::format("{:.2f} m", s).c_str(), nullptr, std::abs(g.moveSnap - s) < 1e-4f)) g.moveSnap = s;
        ImGui::EndMenu();
    }
    constexpr std::array<float, 5> kRotSteps = {5.0f, 15.0f, 30.0f, 45.0f, 90.0f};
    if (ImGui::BeginMenu("Rotate (deg)"))
    {
        for (float s : kRotSteps)
            if (ImGui::MenuItem(std::format("{:.0f} deg", s).c_str(), nullptr, std::abs(g.rotateSnap - s) < 1e-3f)) g.rotateSnap = s;
        ImGui::EndMenu();
    }
    constexpr std::array<float, 4> kScaleSteps = {0.05f, 0.10f, 0.25f, 0.50f};
    if (ImGui::BeginMenu("Scale"))
    {
        for (float s : kScaleSteps)
            if (ImGui::MenuItem(std::format("{:.2f}", s).c_str(), nullptr, std::abs(g.scaleSnap - s) < 1e-4f)) g.scaleSnap = s;
        ImGui::EndMenu();
    }
    ImGui::EndPopup();
}

} // namespace bq::editor
