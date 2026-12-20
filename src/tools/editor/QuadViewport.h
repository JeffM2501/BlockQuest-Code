#pragma once
// Shared 4-pane quad viewport (Top, Perspective, Front, Side) for 3D editor tools.
#include "EditorTool.h"
#include "ViewCamera.h"

#include <glm/vec2.hpp>
#include <glm/vec4.hpp>
#include <imgui.h>

#include <array>

struct ImDrawList;

namespace bq::editor
{

enum class QuadKind
{
    Top,
    Perspective,
    Front,
    Side
};

struct QuadSlot
{
    QuadKind kind = QuadKind::Perspective;
    const char* title = "";
    glm::vec4 rect{0.0f};
};

// Manages the Top / Perspective / Front / Side cameras, navigation, sub-views, and grid/chrome
// for tools that support quad viewport mode.
class QuadViewport
{
public:
    bool enabled = false;
    int activeQuad = 1; // 0=Top, 1=Perspective, 2=Front, 3=Side
    int dragQuad = -1;

    void initOrthoCameras(const EditorTool& tool);
    void toggle(const EditorTool& tool);
    void frame(const EditorTool& tool, client::ViewCamera& cam);

    std::array<QuadSlot, 4> slots(const EditorContext& ctx) const;
    client::ViewCamera* camera(EditorContext& ctx, int q);
    int quadAt(const std::array<QuadSlot, 4>& slots, glm::vec2 pos) const;

    // Populates `view.subViews` for all visible quadrants.
    void buildSubViews(EditorContext& ctx, client::FrameView& view, const EditorTool& tool);

    // Handles active quadrant selection, wheel zoom, drag orbit/pan, WASD/QE fly, and F framing.
    // Returns the hovered quadrant index, or -1 if the mouse is outside the viewport.
    int handleNavigation(EditorContext& ctx, const std::array<QuadSlot, 4>& slots, const EditorTool& tool);

    // Returns a picking ray through `ctx.view.mouse` using the given quadrant's camera and lens.
    client::Ray rayForQuad(EditorContext& ctx, const std::array<QuadSlot, 4>& slots, int q);

    // Builds an EditorContext scoped to quadrant `q`.
    static EditorContext makeSubContext(const EditorContext& ctx, const QuadSlot& slot, client::ViewCamera* src, int q, int hoveredQuad);

    static void drawGrid(const EditorContext& subCtx, QuadKind kind);
    static void drawQuadTitle(ImDrawList* dl, const QuadSlot& slot, bool active);
    static void drawChrome(ImDrawList* dl, const EditorContext& ctx, const std::array<QuadSlot, 4>& slots, int activeQuad);

    // Renders all 4 quadrants: clips each quadrant, draws its grid, invokes `drawScene(subCtx, q)`,
    // draws its title pill, and draws the quad dividers and active quadrant border.
    template <typename DrawFn>
    void renderQuads(EditorContext& ctx, const std::array<QuadSlot, 4>& quadSlots, int hoveredQuad, DrawFn&& drawScene)
    {
        if (!m_orthoInit) return;
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        const glm::vec2 sz{std::max(1.0f, ctx.view.size.x), std::max(1.0f, ctx.view.size.y)};
        const float winAspect = sz.x / sz.y;

        for (int q = 0; q < 4; ++q)
        {
            const glm::vec4& qr = quadSlots[q].rect;
            if (qr.z < 2.0f || qr.w < 2.0f) continue;
            client::ViewCamera* src = camera(ctx, q);
            if (!src) continue;

            EditorContext subCtx = makeSubContext(ctx, quadSlots[q], src, q, hoveredQuad);
            subCtx.view.viewProj = subCtx.view.camera.viewProj(winAspect);

            dl->PushClipRect(ImVec2(qr.x, qr.y), ImVec2(qr.x + qr.z, qr.y + qr.w), true);
            drawGrid(subCtx, quadSlots[q].kind);
            drawScene(subCtx, q);
            drawQuadTitle(dl, quadSlots[q], q == activeQuad);
            dl->PopClipRect();
        }

        drawChrome(dl, ctx, quadSlots, activeQuad);
    }

private:
    bool m_orthoInit = false;
    client::ViewCamera m_orthoTop;
    client::ViewCamera m_orthoFront;
    client::ViewCamera m_orthoSide;
};

// Styled button for floating 3D viewport toolbars.
bool viewportToolbarButton(const char* label, bool active, const char* tooltip);
// Right-click context popup for Gizmo snap step presets (call right after the Snap button).
void drawSnapStepsPopup(Gizmo& g);

} // namespace bq::editor
