#include "ModelTool.h"

#include "EditorDraw.h"

#include "bq/core/CommandLine.h"
#include "bq/core/Log.h"
#include "gpu/Renderer.h"

#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <format>
#include <fstream>

namespace bq::editor
{

namespace
{

constexpr std::array<const char*, 6> kFaceNames = {"+X (east)", "-X (west)", "+Y (top)", "-Y (bottom)", "+Z (south)", "-Z (north)"};
constexpr std::array<const char*, 9> kSocketNames = {"hand_r", "hand_l", "head", "neck", "chest", "back", "legs", "feet", "finger"};
constexpr u64 kKeyNode = 0x4E4F0000, kKeyPivot = 0x50560000, kKeySocket = 0x534B0000, kKeySlot = 0x534C0000;

using model::decompose;

ImVec4 toImVec(u32 c) { return {((c >> 24) & 0xFF) / 255.0f, ((c >> 16) & 0xFF) / 255.0f, ((c >> 8) & 0xFF) / 255.0f, (c & 0xFF) / 255.0f}; }
u32 fromFloat4(const float* f)
{
    auto b = [](float v)
    { return static_cast<u32>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return (b(f[0]) << 24) | (b(f[1]) << 16) | (b(f[2]) << 8) | b(f[3]);
}
bool colorEdit(const char* label, u32& c, bool alpha = false)
{
    const ImVec4 v = toImVec(c);
    float f[4] = {v.x, v.y, v.z, v.w};
    const bool changed = alpha ? ImGui::ColorEdit4(label, f, ImGuiColorEditFlags_AlphaBar) : ImGui::ColorEdit3(label, f);
    if (changed)
    {
        if (!alpha) f[3] = 1.0f;
        c = fromFloat4(f);
    }
    return changed;
}

void breakWhenDone(edit::ModelDocument& doc)
{
    if (ImGui::IsItemDeactivatedAfterEdit()) doc.breakMerge();
}

glm::vec3 nonZeroScale(const glm::vec3& s)
{
    auto clampAxis = [](float v)
    { return std::abs(v) < 1e-3f ? (v < 0.0f ? -1e-3f : 1e-3f) : v; };
    return {clampAxis(s.x), clampAxis(s.y), clampAxis(s.z)};
}

// Local-space AABB of all descendant primitives under `rootIdx` (empty nodes with children).
bool subtreeLocalBounds(const model::Model& m, const std::vector<glm::mat4>& mats, i32 rootIdx, glm::vec3& lo, glm::vec3& hi)
{
    const glm::mat4& rootMat = mats[static_cast<size_t>(rootIdx)];
    if (std::abs(glm::determinant(rootMat)) < 1e-8f) return false;
    const glm::mat4 invRoot = glm::inverse(rootMat);
    std::vector<bool> inSubtree(m.nodes.size(), false);
    inSubtree[static_cast<size_t>(rootIdx)] = true;
    bool any = false;
    for (size_t i = static_cast<size_t>(rootIdx); i < m.nodes.size(); ++i)
    {
        const i32 p = m.nodes[i].parent;
        if (i > static_cast<size_t>(rootIdx) && p >= 0 && inSubtree[static_cast<size_t>(p)]) inSubtree[i] = true;
        if (!inSubtree[i] || m.nodes[i].primitive == model::Primitive::None) continue;
        const glm::mat4 pm = invRoot * model::primitiveMatrix(m.nodes[i], mats[i]);
        const bool flat = m.nodes[i].primitive == model::Primitive::Plane;
        const int count = flat ? 4 : 8;
        for (int c = 0; c < count; ++c)
        {
            const glm::vec3 corner = flat ? glm::vec3((c & 1) ? 0.5f : -0.5f, 0.0f, (c & 2) ? 0.5f : -0.5f) :
                                            glm::vec3((c & 1) ? 0.5f : -0.5f, (c & 2) ? 0.5f : -0.5f, (c & 4) ? 0.5f : -0.5f);
            const glm::vec3 pt = glm::vec3(pm * glm::vec4(corner, 1.0f));
            lo = any ? glm::min(lo, pt) : pt;
            hi = any ? glm::max(hi, pt) : pt;
            any = true;
        }
    }
    return any;
}

} // namespace

// ---- textures -----------------------------------------------------------------------------------

void EditorTextures::load(const std::filesystem::path& dir)
{
    folder = dir;
    images.clear();
    unsaved.clear();
    std::error_code ec;
    if (std::filesystem::exists(dir, ec))
        for (const auto& e : std::filesystem::recursive_directory_iterator(dir, ec))
        {
            if (!e.is_regular_file() || e.path().extension() != ".png") continue;
            std::string id = std::filesystem::relative(e.path(), dir, ec).replace_extension().generic_string();
            if (id.starts_with("layers/")) continue; // appearance layers aren't packed into ModelAtlas
            std::vector<u8> bytes;
            std::string err;
            if (!readFileBytes(e.path(), bytes)) continue;
            if (auto img = decodePng(bytes, id, &err)) images[id] = std::move(*img);
            else BQ_LOG_WARN("editor", "{}: {}", e.path().string(), err);
        }
    dirty = true;
}

void EditorTextures::rebuild()
{
    std::vector<TileImage> list;
    for (const auto& [id, img] : images) list.push_back(img);
    std::string err;
    if (auto a = model::packModelTextures(std::move(list), 4096, &err)) atlas = std::move(*a);
    else BQ_LOG_WARN("editor", "model textures: {}", err);
    for (const auto& w : atlas.warnings) BQ_LOG_WARN("editor", "{}", w);
}

std::string EditorTextures::save(const std::string& id)
{
    auto it = images.find(id);
    if (it == images.end()) return "no texture '" + id + "'";
    const auto png = model::encodePng(it->second.width, it->second.height, it->second.rgba);
    if (auto err = writeFileAtomic(folder / (id + ".png"), png); !err.empty()) return err;
    unsaved.erase(id);
    return {};
}

// ---- files --------------------------------------------------------------------------------------

void ModelTool::resetSelection()
{
    selected = -1;
    selectedSocket = -1;
    m_nameFor = -1;
    m_eulerFor = -1;
    m_renamingNode = -1;
    m_renameFocus = false;
    m_openViewportCtx = false;
    m_ctxNode = -1;
    m_boundsDragging = false;
    m_boundsValid = false;
    m_boundsNode = -1;
    m_gear.clear();
}

void ModelTool::applyOptions(const CommandLine& cli)
{
    if (auto name = cli.get("select"))
    {
        selected = doc.state().findNode(*name);
        selectedSocket = -1;
    }
}

void ModelTool::newDocument()
{
    doc.newModel();
    path.clear();
    resetSelection();
}

std::string ModelTool::openFile(const std::filesystem::path& file)
{
    std::vector<u8> bytes;
    if (!readFileBytes(file, bytes)) return "can't read " + file.string();
    if (auto err = doc.open(bytes); !err.empty()) return err;
    path = file;
    resetSelection();
    return {};
}

std::string ModelTool::saveFile(const std::filesystem::path& file)
{
    if (auto err = model::validate(doc.state()); !err.empty()) return err;
    if (auto err = writeFileAtomic(file, doc.save()); !err.empty()) return err;
    doc.markSaved();
    path = file;
    return {};
}

bool ModelTool::focusBounds(glm::vec3& lo, glm::vec3& hi) const
{
    model::Model m = doc.state();
    model::computeBounds(m);
    lo = m.boundsMin;
    hi = m.boundsMax;
    if (glm::length(hi - lo) < 0.1f)
    {
        lo -= glm::vec3(0.5f);
        hi += glm::vec3(0.5f);
    }
    return true;
}

std::vector<std::string> ModelTool::modelFiles(const EditorContext& ctx) const
{
    std::vector<std::string> out;
    const auto dir = folder(ctx.assets->paths);
    std::error_code ec;
    if (std::filesystem::exists(dir, ec))
        for (const auto& e : std::filesystem::recursive_directory_iterator(dir, ec))
            if (e.is_regular_file() && e.path().extension() == ".bqmodel") out.push_back(std::filesystem::relative(e.path(), dir, ec).generic_string());
    std::sort(out.begin(), out.end());
    return out;
}

// ---- edits --------------------------------------------------------------------------------------

i32 ModelTool::pickNode(glm::vec3 origin, glm::vec3 dir) const
{
    std::vector<glm::mat4> mats;
    model::evaluate(doc.state(), nullptr, mats);
    return model::pickPrimitive(doc.state(), mats, origin, dir);
}

void ModelTool::movePivot(const glm::vec3& d)
{
    // The pivot moves by `d` (node-local); the shape, children and sockets stay where they are.
    if (selected < 0 || glm::length(d) < 1e-7f) return;
    const auto& cur = doc.state();
    const glm::mat4 local = model::toMatrix({cur.nodes[static_cast<size_t>(selected)].position, cur.nodes[static_cast<size_t>(selected)].rotation,
        cur.nodes[static_cast<size_t>(selected)].scale});
    auto& s = doc.edit("Move pivot", kKeyPivot + static_cast<u64>(selected));
    auto& n = s.nodes[static_cast<size_t>(selected)];
    n.position = glm::vec3(local * glm::vec4(d, 1.0f));
    n.offset -= d;
    for (auto& c : s.nodes)
        if (c.parent == selected) c.position -= d;
    for (auto& k : s.sockets)
        if (k.node == selected) k.position -= d;
}

void ModelTool::copyNode(EditorContext& ctx, i32 idx)
{
    auto clip = doc.copyNodes(idx);
    if (clip.empty()) return;
    const std::string name = clip.nodes.front().name;
    const size_t count = clip.nodes.size();
    m_clipboard = std::move(clip);
    if (ctx.status) ctx.status(count == 1 ? std::format("Copied '{}'", name) : std::format("Copied '{}' ({} nodes)", name, count));
}

void ModelTool::cutNode(EditorContext& ctx, i32 idx)
{
    if (idx <= 0 || idx >= static_cast<i32>(doc.state().nodes.size())) return;
    auto clip = doc.copyNodes(idx);
    if (clip.empty()) return;
    const std::string name = clip.nodes.front().name;
    const size_t count = clip.nodes.size();
    m_clipboard = std::move(clip);
    deleteNode(idx);
    if (ctx.status) ctx.status(count == 1 ? std::format("Cut '{}'", name) : std::format("Cut '{}' ({} nodes)", name, count));
}

void ModelTool::pasteNode(EditorContext& ctx, i32 parent)
{
    if (m_clipboard.empty()) return;
    const i32 pasted = doc.pasteNodes(m_clipboard, parent);
    if (pasted < 0)
    {
        if (ctx.status) ctx.status("Paste failed (model node limit reached)");
        return;
    }
    selected = pasted;
    selectedSocket = -1;
    if (ctx.status)
        ctx.status(m_clipboard.nodes.size() == 1 ? std::format("Pasted '{}'", doc.state().nodes[static_cast<size_t>(pasted)].name) :
                                                   std::format("Pasted '{}' ({} nodes)", doc.state().nodes[static_cast<size_t>(pasted)].name, m_clipboard.nodes.size()));
}

void ModelTool::deleteNode(i32 idx)
{
    if (idx <= 0 || idx >= static_cast<i32>(doc.state().nodes.size())) return;
    if (doc.removeNode(idx))
    {
        if (selected == idx || selected >= static_cast<i32>(doc.state().nodes.size())) selected = -1;
        if (m_renamingNode == idx || m_renamingNode >= static_cast<i32>(doc.state().nodes.size())) m_renamingNode = -1;
        selectedSocket = -1;
    }
}

void ModelTool::deleteSocket(size_t si)
{
    if (si >= doc.state().sockets.size()) return;
    m_gear.erase(doc.state().sockets[si].name);
    doc.removeSocket(si);
    selectedSocket = -1;
}

void ModelTool::startRename(i32 idx)
{
    if (idx < 0 || idx >= static_cast<i32>(doc.state().nodes.size())) return;
    selected = idx;
    selectedSocket = -1;
    m_renamingNode = idx;
    m_renameFocus = true;
    std::snprintf(m_renameBuf, sizeof(m_renameBuf), "%s", doc.state().nodes[static_cast<size_t>(idx)].name.c_str());
}

void ModelTool::frameNode(EditorContext& ctx, i32 idx) const
{
    if (!ctx.camera) return;
    const auto& m = doc.state();
    if (idx < 0 || idx >= static_cast<i32>(m.nodes.size())) return;
    std::vector<glm::mat4> mats;
    model::evaluate(m, nullptr, mats);

    bool any = false;
    glm::vec3 lo(0.0f), hi(0.0f);
    auto includePrim = [&](const model::ModelNode& n, const glm::mat4& nm)
    {
        if (n.primitive == model::Primitive::None) return;
        const glm::mat4 pm = model::primitiveMatrix(n, nm);
        const bool flat = n.primitive == model::Primitive::Plane;
        const int count = flat ? 4 : 8;
        for (int c = 0; c < count; ++c)
        {
            const glm::vec3 corner = flat ? glm::vec3((c & 1) ? 0.5f : -0.5f, 0.0f, (c & 2) ? 0.5f : -0.5f) :
                                            glm::vec3((c & 1) ? 0.5f : -0.5f, (c & 2) ? 0.5f : -0.5f, (c & 4) ? 0.5f : -0.5f);
            const glm::vec3 pt = glm::vec3(pm * glm::vec4(corner, 1.0f));
            lo = any ? glm::min(lo, pt) : pt;
            hi = any ? glm::max(hi, pt) : pt;
            any = true;
        }
    };

    if (m.nodes[static_cast<size_t>(idx)].primitive != model::Primitive::None)
    {
        includePrim(m.nodes[static_cast<size_t>(idx)], mats[static_cast<size_t>(idx)]);
    }
    else
    {
        std::vector<bool> inSub(m.nodes.size(), false);
        inSub[static_cast<size_t>(idx)] = true;
        for (size_t i = static_cast<size_t>(idx); i < m.nodes.size(); ++i)
        {
            const i32 p = m.nodes[i].parent;
            if (i > static_cast<size_t>(idx) && p >= 0 && inSub[static_cast<size_t>(p)]) inSub[i] = true;
            if (inSub[i]) includePrim(m.nodes[i], mats[i]);
        }
    }
    if (!any)
    {
        const glm::vec3 p = glm::vec3(mats[static_cast<size_t>(idx)][3]);
        lo = p - glm::vec3(0.25f);
        hi = p + glm::vec3(0.25f);
    }
    ctx.camera->frame(lo, hi);
}

void ModelTool::shortcuts(EditorContext& ctx)
{
    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) return;
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C, false) && selected >= 0) copyNode(ctx, selected);
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_X, false) && selected > 0) cutNode(ctx, selected);
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V, false) && !m_clipboard.empty())
    {
        const i32 parent = selected >= 0 ? selected : (doc.state().nodes.empty() ? -1 : 0);
        pasteNode(ctx, parent);
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false) && selected >= 0)
    {
        const i32 dup = doc.duplicate(selected);
        if (dup >= 0)
        {
            selected = dup;
            selectedSocket = -1;
        }
    }
    if (!io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F2, false) && selected >= 0) startRename(selected);
    if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) && !io.WantCaptureKeyboard)
    {
        if (selectedSocket >= 0) deleteSocket(static_cast<size_t>(selectedSocket));
        else if (selected > 0) deleteNode(selected);
    }
    if (!io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_P, false)) pivotMode = !pivotMode;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        if (m_renamingNode >= 0) m_renamingNode = -1;
        else
        {
            selected = -1;
            selectedSocket = -1;
        }
    }
}

// ---- viewport -----------------------------------------------------------------------------------

void ModelTool::buildScene(EditorContext& ctx, client::FrameView& view)
{
    const auto& m = doc.state();
    m_draw.clear();
    std::vector<glm::mat4> mats;
    model::evaluate(m, nullptr, mats);
    const model::ModelAtlas* atlas = ctx.textures ? &ctx.textures->atlas : nullptr;
    model::appendModel(m_draw, m, mats, glm::mat4(1.0f), m.slotColors, atlas);
    for (const auto& [socketName, gear] : m_gear)
        if (const auto* s = m.findSocket(socketName))
        {
            std::vector<glm::mat4> gm;
            model::evaluate(gear.model, nullptr, gm);
            model::appendModel(m_draw, gear.model, gm, model::socketMatrix(*s, mats), gear.model.slotColors, atlas);
        }
    view.models = &m_draw;
}

void ModelTool::drawViewportToolbar(EditorContext& ctx)
{
    if (!ctx.gizmo) return;
    const glm::vec4 rect = (ctx.viewRect.z > 1.0f && ctx.viewRect.w > 1.0f) ? ctx.viewRect : glm::vec4(0.0f, 0.0f, ctx.view.size.x, ctx.view.size.y);
    ImGui::SetNextWindowPos(ImVec2(rect.x + rect.z * 0.5f, rect.y + 10.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.86f);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoNav;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 4.0f));

    if (ImGui::Begin("##model_viewport_toolbar", nullptr, flags))
    {
        auto toolButton = [](const char* label, bool active, const char* tooltip)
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
        };

        Gizmo& g = *ctx.gizmo;
        if (toolButton("Select", g.mode == GizmoMode::Select, "Select tool (Q)\nPick shapes in the 3D view without a transform gizmo"))
            g.mode = GizmoMode::Select;
        ImGui::SameLine();
        if (toolButton("Translate", g.mode == GizmoMode::Move, "Translate tool (W)\nMove the selected node or socket")) g.mode = GizmoMode::Move;
        ImGui::SameLine();
        if (toolButton("Rotate", g.mode == GizmoMode::Rotate, "Rotate tool (E)\nRotate the selected node or socket")) g.mode = GizmoMode::Rotate;
        ImGui::SameLine();
        if (toolButton("Scale", g.mode == GizmoMode::Scale, "Scale tool (R)\nScale the selected node around its pivot")) g.mode = GizmoMode::Scale;
        ImGui::SameLine();
        if (toolButton("Bounds", g.mode == GizmoMode::Bounds, "Bounding Box tool (B)\nDrag box faces or corners to resize the selected node and its children"))
            g.mode = GizmoMode::Bounds;

        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();

        const bool spaceEditable = g.mode == GizmoMode::Move || g.mode == GizmoMode::Rotate;
        ImGui::BeginDisabled(!spaceEditable);
        const char* spaceLabel = (!spaceEditable && g.mode != GizmoMode::Select) ? "Local##space" : (g.localAxes ? "Local##space" : "World##space");
        if (toolButton(spaceLabel, g.localAxes && spaceEditable, "Coordinate space: World / Local (X)\nApplies to Translate and Rotate (Scale and Bounds are always Local)"))
            g.localAxes = !g.localAxes;
        ImGui::EndDisabled();

        ImGui::SameLine();
        if (toolButton("Pivot", pivotMode, "Pivot mode (P)\nMove the node's pivot without moving its shape, children, or sockets"))
        {
            pivotMode = !pivotMode;
            if (pivotMode && (g.mode == GizmoMode::Select || g.mode == GizmoMode::Bounds)) g.mode = GizmoMode::Move;
        }

        ImGui::SameLine();
        const std::string snapTip = std::format("Snap transforms (right-click for steps)\nMove / Bounds: {:.2f} m   Rotate: {:.0f} deg   Scale: {:.2f}",
            g.moveSnap, g.rotateSnap, g.scaleSnap);
        if (toolButton("Snap", g.snapEnabled, snapTip.c_str())) g.snapEnabled = !g.snapEnabled;
        if (ImGui::BeginPopupContextItem("snap_steps"))
        {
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

        // Viewport right-click context popup (hosted by the toolbar window so it never spawns a debug window).
        if (m_openViewportCtx)
        {
            ImGui::OpenPopup("##model_viewport_ctx");
            m_openViewportCtx = false;
        }
        if (ImGui::BeginPopup("##model_viewport_ctx"))
        {
            if (m_ctxNode >= 0 && m_ctxNode < static_cast<i32>(doc.state().nodes.size())) drawNodeContextMenu(ctx, m_ctxNode);
            else drawEmptyContextMenu(ctx);
            ImGui::EndPopup();
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(5);
}

void ModelTool::drawViewport(EditorContext& ctx)
{
    shortcuts(ctx);

    // Short right-click (no orbit drag or WASD fly) in the 3D view opens the node or viewport context menu.
    const ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && ctx.viewportMouse && (!ctx.gizmo || !ctx.gizmo->dragging()))
    {
        m_rmbArmed = true;
        m_rmbDownPos = {io.MousePos.x, io.MousePos.y};
    }
    if (m_rmbArmed)
    {
        const glm::vec2 cur{io.MousePos.x, io.MousePos.y};
        if (glm::length(cur - m_rmbDownPos) > 4.0f || ImGui::IsKeyDown(ImGuiKey_W) || ImGui::IsKeyDown(ImGuiKey_A) || ImGui::IsKeyDown(ImGuiKey_S) ||
            ImGui::IsKeyDown(ImGuiKey_D) || ImGui::IsKeyDown(ImGuiKey_Q) || ImGui::IsKeyDown(ImGuiKey_E))
            m_rmbArmed = false;
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Right))
    {
        if (m_rmbArmed && ctx.viewportMouse && ctx.camera)
        {
            const client::Ray ray = ctx.camera->ray(ctx.view.mouse, ctx.view.size);
            const i32 hit = pickNode(ray.origin, ray.dir);
            if (hit >= 0)
            {
                selected = hit;
                selectedSocket = -1;
            }
            m_ctxNode = hit;
            m_openViewportCtx = true;
        }
        m_rmbArmed = false;
    }

    drawViewportToolbar(ctx);
    const auto& m = doc.state();
    if (selected >= static_cast<i32>(m.nodes.size())) selected = -1;
    if (selectedSocket >= static_cast<int>(m.sockets.size())) selectedSocket = -1;
    if (m_renamingNode >= static_cast<i32>(m.nodes.size())) m_renamingNode = -1;
    std::vector<glm::mat4> mats;
    model::evaluate(m, nullptr, mats);

    if (m_showHeight)
    {
        const glm::vec3 base(-0.9f, 0.0f, 0.0f);
        wireLine(ctx, base, base + glm::vec3(0, 1.8f, 0), IM_COL32(255, 255, 255, 140), 2.0f);
        for (int i = 0; i <= 18; i += 5)
            wireLine(ctx, base + glm::vec3(-0.05f, i * 0.1f, 0), base + glm::vec3(0.05f, i * 0.1f, 0), IM_COL32(255, 255, 255, 140));
        wireLine(ctx, base + glm::vec3(-0.1f, 1.8f, 0), base + glm::vec3(0.1f, 1.8f, 0), IM_COL32(255, 255, 255, 200), 2.0f);
        label(ctx, base + glm::vec3(0.08f, 1.8f, 0), IM_COL32(255, 255, 255, 200), "1.8 m (player)");
    }

    // Sockets: small axes and their names.
    for (size_t i = 0; i < m.sockets.size(); ++i)
    {
        const glm::mat4 sm = model::socketMatrix(m.sockets[i], mats);
        const glm::vec3 o = glm::vec3(sm[3]);
        const bool sel = static_cast<int>(i) == selectedSocket;
        const float len = sel ? 0.18f : 0.1f;
        wireLine(ctx, o, o + glm::normalize(glm::vec3(sm[0])) * len, IM_COL32(230, 70, 70, 230), 2.0f);
        wireLine(ctx, o, o + glm::normalize(glm::vec3(sm[1])) * len, IM_COL32(90, 210, 90, 230), 2.0f);
        wireLine(ctx, o, o + glm::normalize(glm::vec3(sm[2])) * len, IM_COL32(80, 130, 240, 230), 2.0f);
        label(ctx, o, sel ? IM_COL32(255, 255, 120, 255) : IM_COL32(200, 220, 255, 200), m.sockets[i].name.c_str());
    }

    // The selected node: its shape and its pivot.
    if (selected >= 0)
    {
        const auto& n = m.nodes[static_cast<size_t>(selected)];
        if (n.primitive != model::Primitive::None)
            wirePrimitive(ctx, n.primitive, model::primitiveMatrix(n, mats[static_cast<size_t>(selected)]), IM_COL32(255, 220, 60, 255), 2.0f);
        const glm::vec3 p = glm::vec3(mats[static_cast<size_t>(selected)][3]);
        wireAabb(ctx, p - glm::vec3(0.02f), p + glm::vec3(0.02f), IM_COL32(255, 255, 255, 255), 2.0f);
        if (pivotMode) label(ctx, p, IM_COL32(255, 255, 255, 255), "pivot");
    }

    if (!ctx.gizmo) return;
    const GizmoMode mode = ctx.gizmo->mode;
    if (mode != GizmoMode::Bounds || selected < 0 || selected != m_boundsNode || selectedSocket >= 0 || pivotMode) m_boundsDragging = false;

    GizmoResult r;
    if (mode == GizmoMode::Select)
    {
        ctx.gizmo->cancel();
    }
    else if (selectedSocket >= 0)
    {
        if (mode == GizmoMode::Move || mode == GizmoMode::Rotate)
        {
            const auto& s = m.sockets[static_cast<size_t>(selectedSocket)];
            glm::mat4 w = model::socketMatrix(s, mats);
            r = ctx.gizmo->manipulate(ctx.view, w, mode);
            if (r.changed)
            {
                const auto t = decompose(glm::inverse(mats[static_cast<size_t>(s.node)]) * w);
                model::Socket ns = s;
                if (mode == GizmoMode::Move) ns.position = t.position;
                else if (mode == GizmoMode::Rotate) ns.rotation = t.rotation;
                doc.setSocket(static_cast<size_t>(selectedSocket), ns, kKeySocket + static_cast<u64>(selectedSocket));
            }
        }
        else ctx.gizmo->cancel();
    }
    else if (selected >= 0)
    {
        const auto& node = m.nodes[static_cast<size_t>(selected)];
        const glm::mat4 nodeMat = mats[static_cast<size_t>(selected)];
        if (pivotMode)
        {
            glm::mat4 world = nodeMat;
            r = ctx.gizmo->manipulate(ctx.view, world, GizmoMode::Move);
            if (r.changed && std::abs(glm::determinant(nodeMat)) > 1e-8f) movePivot(glm::vec3(glm::inverse(nodeMat) * world[3]));
        }
        else if (mode == GizmoMode::Bounds)
        {
            static constexpr float kUnitBounds[6] = {-0.5f, -0.5f, -0.5f, 0.5f, 0.5f, 0.5f};
            if (std::abs(glm::determinant(nodeMat)) > 1e-8f)
            {
                if (!m_boundsDragging)
                {
                    glm::vec3 lo(0.0f), hi(0.0f);
                    m_boundsValid = subtreeLocalBounds(m, mats, selected, lo, hi);
                    m_boundsNode = selected;
                    if (m_boundsValid)
                    {
                        const glm::vec3 rawExt = hi - lo;
                        for (int a = 0; a < 3; ++a) m_boundsFlat[a] = rawExt[a] < 1e-4f;
                        const glm::vec3 center = (lo + hi) * 0.5f;
                        const glm::vec3 ext = glm::max(rawExt, glm::vec3(0.01f));
                        m_boundsBase = glm::scale(glm::translate(glm::mat4(1.0f), center), ext);
                        const glm::mat4 boxWorld0 = nodeMat * m_boundsBase;
                        const glm::vec3 worldExt(std::max(1e-4f, glm::length(glm::vec3(boxWorld0[0]))), std::max(1e-4f, glm::length(glm::vec3(boxWorld0[1]))),
                            std::max(1e-4f, glm::length(glm::vec3(boxWorld0[2]))));
                        m_boundsSnapScale = {ctx.gizmo->moveSnap / worldExt.x, ctx.gizmo->moveSnap / worldExt.y, ctx.gizmo->moveSnap / worldExt.z};
                    }
                }
                if (m_boundsValid)
                {
                    glm::mat4 boxWorld = nodeMat * m_boundsBase;
                    r = ctx.gizmo->manipulateBounds(ctx.view, boxWorld, kUnitBounds, &m_boundsSnapScale.x);
                    m_boundsDragging = r.active;
                    if (r.changed)
                    {
                        const glm::mat4 newNodeWorld = boxWorld * glm::inverse(m_boundsBase);
                        const i32 parent = node.parent;
                        const glm::mat4 local = parent >= 0 ? glm::inverse(mats[static_cast<size_t>(parent)]) * newNodeWorld : newNodeWorld;
                        const auto t = decompose(local);
                        model::ModelNode updated = node;
                        updated.position = t.position;
                        updated.scale = nonZeroScale(t.scale);
                        for (int a = 0; a < 3; ++a)
                            if (m_boundsFlat[a]) updated.scale[a] = node.scale[a];
                        doc.setNode(selected, updated, kKeyNode + static_cast<u64>(selected));
                    }
                }
                else ctx.gizmo->cancel();
            }
            else ctx.gizmo->cancel();
        }
        else
        {
            glm::mat4 world = nodeMat;
            r = ctx.gizmo->manipulate(ctx.view, world, mode);
            if (r.changed)
            {
                const i32 parent = node.parent;
                const glm::mat4 local = parent >= 0 ? glm::inverse(mats[static_cast<size_t>(parent)]) * world : world;
                const auto t = decompose(local);
                model::ModelNode updated = node;
                if (mode == GizmoMode::Move) updated.position = t.position;
                else if (mode == GizmoMode::Rotate) updated.rotation = t.rotation;
                else if (mode == GizmoMode::Scale) updated.scale = nonZeroScale(t.scale);
                doc.setNode(selected, updated, kKeyNode + static_cast<u64>(selected));
            }
        }
    }
    else ctx.gizmo->cancel();

    if (r.released) doc.breakMerge();

    // Click a shape to select it.
    if (ctx.view.mouseClicked && ctx.viewportMouse && !r.hovered && !r.active && ctx.camera && !ImGui::GetIO().KeyAlt)
    {
        const client::Ray ray = ctx.camera->ray(ctx.view.mouse, ctx.view.size);
        const i32 hit = pickNode(ray.origin, ray.dir);
        selected = hit;
        selectedSocket = -1;
    }
}

// ---- panels -------------------------------------------------------------------------------------

void ModelTool::drawPanels(EditorContext& ctx)
{
    const auto& m = doc.state();
    if (selected >= static_cast<i32>(m.nodes.size())) selected = -1;
    if (selectedSocket >= static_cast<int>(m.sockets.size())) selectedSocket = -1;
    drawOutliner(ctx);
    drawNode(ctx);
    drawSockets(ctx);
    drawSets(ctx);
    drawModelPanel(ctx);
    drawTextures(ctx);
    drawPainter(ctx);
}

bool ModelTool::drawAddPrimitiveItems(i32 parent)
{
    constexpr std::array<std::pair<const char*, model::Primitive>, 6> prims = {{{"Box", model::Primitive::Box}, {"Wedge", model::Primitive::Wedge},
        {"Cylinder", model::Primitive::Cylinder}, {"Sphere", model::Primitive::Sphere}, {"Plane", model::Primitive::Plane},
        {"Empty (pivot only)", model::Primitive::None}}};
    for (const auto& [label, p] : prims)
        if (ImGui::MenuItem(label))
        {
            const i32 n = doc.addNode(parent, p, p == model::Primitive::None ? "node" : model::primitiveName(p));
            if (n >= 0)
            {
                selected = n;
                selectedSocket = -1;
                return true;
            }
        }
    return false;
}

void ModelTool::drawNodeContextMenu(EditorContext& ctx, i32 idx)
{
    const auto& m = doc.state();
    if (idx < 0 || idx >= static_cast<i32>(m.nodes.size())) return;
    const model::ModelNode n = m.nodes[static_cast<size_t>(idx)];
    const bool canDelete = idx > 0;

    ImGui::TextDisabled("%s", n.name.c_str());
    ImGui::Separator();

    if (ImGui::BeginMenu("Add Child"))
    {
        drawAddPrimitiveItems(idx);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Add Sibling"))
    {
        drawAddPrimitiveItems(n.parent);
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Add Socket"))
    {
        const std::string sockName = doc.uniqueSocketName(m_newSocket[0] ? m_newSocket : "socket");
        if (doc.addSocket({sockName, idx, glm::vec3(0.0f), glm::quat(1.0f, 0.0f, 0.0f, 0.0f)}))
        {
            selected = idx;
            selectedSocket = static_cast<int>(doc.state().sockets.size()) - 1;
        }
    }

    ImGui::Separator();
    if (ImGui::MenuItem("Cut", "Ctrl+X", false, canDelete)) cutNode(ctx, idx);
    if (ImGui::MenuItem("Copy", "Ctrl+C")) copyNode(ctx, idx);
    if (ImGui::MenuItem("Paste as Child", "Ctrl+V", false, !m_clipboard.empty())) pasteNode(ctx, idx);
    if (ImGui::MenuItem("Paste as Sibling", nullptr, false, !m_clipboard.empty())) pasteNode(ctx, n.parent);

    ImGui::Separator();
    if (ImGui::MenuItem("Duplicate", "Ctrl+D"))
    {
        const i32 dup = doc.duplicate(idx);
        if (dup >= 0)
        {
            selected = dup;
            selectedSocket = -1;
        }
    }
    if (ImGui::MenuItem("Mirror X"))
    {
        const i32 mir = doc.mirror(idx);
        if (mir >= 0)
        {
            selected = mir;
            selectedSocket = -1;
        }
    }

    ImGui::Separator();
    if (ImGui::MenuItem("Rename", "F2")) startRename(idx);
    if (ImGui::MenuItem("Frame in View", "F", false, ctx.camera != nullptr)) frameNode(ctx, idx);
    const bool hasOffset = n.primitive != model::Primitive::None && glm::length(n.offset) > 1e-5f;
    if (ImGui::MenuItem("Center Pivot on Shape", nullptr, false, hasOffset))
    {
        selected = idx;
        selectedSocket = -1;
        movePivot(n.offset);
        doc.breakMerge();
    }
    const bool hasTransform = glm::length(n.position) > 1e-5f || std::abs(glm::dot(n.rotation, glm::quat(1.0f, 0.0f, 0.0f, 0.0f))) < 0.99999f ||
        glm::length(n.scale - glm::vec3(1.0f)) > 1e-5f;
    if (ImGui::MenuItem("Reset Transform", nullptr, false, hasTransform))
    {
        model::ModelNode reset = n;
        reset.position = glm::vec3(0.0f);
        reset.rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        reset.scale = glm::vec3(1.0f);
        doc.setNode(idx, reset);
        m_eulerFor = -1;
    }
    if (n.parent >= 0 && m.nodes[static_cast<size_t>(n.parent)].parent >= 0)
    {
        const i32 grandParent = m.nodes[static_cast<size_t>(n.parent)].parent;
        if (ImGui::MenuItem("Move Up a Level"))
        {
            const std::string moved = n.name;
            if (doc.reparent(idx, grandParent)) selected = doc.state().findNode(moved);
        }
    }
    if (ImGui::MenuItem("Make Root", nullptr, false, n.parent >= 0))
    {
        const std::string moved = n.name;
        if (doc.reparent(idx, -1)) selected = doc.state().findNode(moved);
    }

    ImGui::Separator();
    if (ImGui::MenuItem("Delete", "Del", false, canDelete)) deleteNode(idx);
}

void ModelTool::drawSocketContextMenu(EditorContext& ctx, size_t si)
{
    const auto& m = doc.state();
    if (si >= m.sockets.size()) return;
    const model::Socket s = m.sockets[si];
    ImGui::TextDisabled("[socket] %s", s.name.c_str());
    ImGui::Separator();
    if (ImGui::MenuItem("Frame in View", nullptr, false, ctx.camera != nullptr))
    {
        std::vector<glm::mat4> mats;
        model::evaluate(m, nullptr, mats);
        const glm::vec3 o = glm::vec3(model::socketMatrix(s, mats)[3]);
        ctx.camera->frame(o - glm::vec3(0.35f), o + glm::vec3(0.35f));
    }
    if (ImGui::MenuItem("Duplicate"))
    {
        model::Socket copy = s;
        copy.name = doc.uniqueSocketName(s.name);
        if (doc.addSocket(copy))
        {
            selected = copy.node;
            selectedSocket = static_cast<int>(doc.state().sockets.size()) - 1;
        }
    }
    const bool hasTransform = glm::length(s.position) > 1e-5f || std::abs(glm::dot(s.rotation, glm::quat(1.0f, 0.0f, 0.0f, 0.0f))) < 0.99999f;
    if (ImGui::MenuItem("Reset Transform", nullptr, false, hasTransform))
    {
        model::Socket reset = s;
        reset.position = glm::vec3(0.0f);
        reset.rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        doc.setSocket(si, reset);
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Delete Socket", "Del")) deleteSocket(si);
}

void ModelTool::drawEmptyContextMenu(EditorContext& ctx)
{
    const i32 targetParent = selected >= 0 ? selected : (doc.state().nodes.empty() ? -1 : 0);
    if (ImGui::BeginMenu("Add Node"))
    {
        drawAddPrimitiveItems(targetParent);
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Paste", "Ctrl+V", false, !m_clipboard.empty())) pasteNode(ctx, targetParent);
    if (selected >= 0 || selectedSocket >= 0)
    {
        ImGui::Separator();
        if (ImGui::MenuItem("Deselect", "Esc"))
        {
            selected = -1;
            selectedSocket = -1;
        }
    }
    if (ctx.camera)
    {
        ImGui::Separator();
        if (ImGui::MenuItem("Frame Model", "F"))
        {
            glm::vec3 lo, hi;
            if (focusBounds(lo, hi)) ctx.camera->frame(lo, hi);
        }
    }
}

void ModelTool::drawTreeNode(EditorContext& ctx, const std::vector<std::vector<i32>>& children, i32 i, bool& mutated)
{
    if (mutated || i < 0 || i >= static_cast<i32>(doc.state().nodes.size())) return;
    const u64 revBefore = doc.revision();
    const auto& n = doc.state().nodes[static_cast<size_t>(i)];
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
    const auto& sockets = doc.state().sockets;
    const bool hasSockets = std::any_of(sockets.begin(), sockets.end(), [i](const model::Socket& s)
    { return s.node == i; });
    if (children[static_cast<size_t>(i)].empty() && !hasSockets) flags |= ImGuiTreeNodeFlags_Leaf;
    if (i == selected && selectedSocket < 0) flags |= ImGuiTreeNodeFlags_Selected;

    bool open = false;
    if (i == m_renamingNode)
    {
        ImGui::PushID(i + 1);
        ImGui::SetNextItemWidth(-1.0f);
        if (m_renameFocus)
        {
            ImGui::SetKeyboardFocusHere();
            m_renameFocus = false;
        }
        const bool enter = ImGui::InputText("##rename", m_renameBuf, sizeof(m_renameBuf), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        const bool deactivated = ImGui::IsItemDeactivatedAfterEdit();
        const bool cancelled = ImGui::IsKeyPressed(ImGuiKey_Escape) || (!ImGui::IsItemActive() && ImGui::IsMouseClicked(ImGuiMouseButton_Left));
        if (enter || deactivated)
        {
            if (m_renameBuf[0] && n.name != m_renameBuf && !doc.rename(i, m_renameBuf))
                if (ctx.status) ctx.status(std::format("'{}' is taken or empty", m_renameBuf));
            m_renamingNode = -1;
        }
        else if (cancelled) m_renamingNode = -1;
        ImGui::PopID();
        open = true;
        // Indent children under the inline rename box so the tree doesn't jump during renaming.
        ImGui::TreePush(reinterpret_cast<void*>(static_cast<intptr_t>(i + 1)));
    }
    else
    {
        const std::string text = n.primitive == model::Primitive::None ? n.name : std::format("{}  ({})", n.name, model::primitiveName(n.primitive));
        open = ImGui::TreeNodeEx(reinterpret_cast<void*>(static_cast<intptr_t>(i + 1)), flags, "%s", text.c_str());
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
        {
            selected = i;
            selectedSocket = -1;
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) startRename(i);
        if (ImGui::BeginDragDropSource())
        {
            ImGui::SetDragDropPayload("BQ_NODE", &i, sizeof(i));
            ImGui::Text("Move %s", n.name.c_str());
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("BQ_NODE"))
            {
                const i32 src = *static_cast<const i32*>(p->Data);
                const std::string moved = doc.state().nodes[static_cast<size_t>(src)].name;
                if (doc.reparent(src, i))
                {
                    selected = doc.state().findNode(moved);
                    mutated = true;
                }
            }
            ImGui::EndDragDropTarget();
        }
        if (ImGui::BeginPopupContextItem())
        {
            if (ImGui::IsWindowAppearing())
            {
                selected = i;
                selectedSocket = -1;
            }
            drawNodeContextMenu(ctx, i);
            ImGui::EndPopup();
        }
    }

    if (doc.revision() != revBefore) mutated = true;
    if (open)
    {
        if (!mutated)
        {
            // Sockets hang off their node so they can be picked and edited from the tree.
            const auto& curSockets = doc.state().sockets;
            for (size_t si = 0; si < curSockets.size(); ++si)
            {
                if (curSockets[si].node != i) continue;
                ImGui::PushID(static_cast<int>(si) + 100000);
                const std::string label = std::format("[socket] {}", curSockets[si].name);
                if (ImGui::TreeNodeEx("socket", ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth | (selectedSocket == static_cast<int>(si) ? ImGuiTreeNodeFlags_Selected : 0), "%s", label.c_str()))
                {
                }
                if (ImGui::IsItemClicked())
                {
                    selectedSocket = static_cast<int>(si);
                    selected = i;
                }
                if (ImGui::BeginPopupContextItem())
                {
                    if (ImGui::IsWindowAppearing())
                    {
                        selectedSocket = static_cast<int>(si);
                        selected = i;
                    }
                    drawSocketContextMenu(ctx, si);
                    ImGui::EndPopup();
                }
                ImGui::PopID();
                if (doc.revision() != revBefore)
                {
                    mutated = true;
                    break;
                }
            }
        }
        if (!mutated)
            for (i32 c : children[static_cast<size_t>(i)])
            {
                drawTreeNode(ctx, children, c, mutated);
                if (mutated) break;
            }
        ImGui::TreePop();
    }
}

void ModelTool::drawOutliner(EditorContext& ctx)
{
    if (ImGui::Begin("Outliner"))
    {
        if (ImGui::Button("Add...")) ImGui::OpenPopup("add_node");
        if (ImGui::BeginPopup("add_node"))
        {
            drawAddPrimitiveItems(selected >= 0 ? selected : 0);
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(selected < 0);
        if (ImGui::Button("Duplicate"))
        {
            const i32 dup = doc.duplicate(selected);
            if (dup >= 0)
            {
                selected = dup;
                selectedSocket = -1;
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Mirror X"))
        {
            const i32 mir = doc.mirror(selected);
            if (mir >= 0)
            {
                selected = mir;
                selectedSocket = -1;
            }
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(selected <= 0);
        if (ImGui::Button("Delete")) deleteNode(selected);
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        ImGui::TextDisabled("Drag to re-parent; right-click for actions.");
        ImGui::Separator();

        const auto& cur = doc.state();
        std::vector<std::vector<i32>> children(cur.nodes.size());
        std::vector<i32> roots;
        for (size_t i = 0; i < cur.nodes.size(); ++i)
        {
            if (cur.nodes[i].parent >= 0) children[static_cast<size_t>(cur.nodes[i].parent)].push_back(static_cast<i32>(i));
            else roots.push_back(static_cast<i32>(i));
        }
        bool mutated = false;
        for (i32 r : roots)
        {
            drawTreeNode(ctx, children, r, mutated);
            if (mutated) break;
        }
        ImGui::Selectable("(drop here: make a root)", false, ImGuiSelectableFlags_Disabled);
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("BQ_NODE")) doc.reparent(*static_cast<const i32*>(p->Data), -1);
            ImGui::EndDragDropTarget();
        }
        if (ImGui::BeginPopupContextWindow("##outliner_bg_ctx", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
        {
            drawEmptyContextMenu(ctx);
            ImGui::EndPopup();
        }
    }
    ImGui::End();
}

void ModelTool::drawNode(EditorContext& ctx)
{
    if (ImGui::Begin("Node"))
    {
        if (selected < 0)
        {
            ImGui::TextDisabled("Select a node in the Outliner or click a shape.");
            ImGui::End();
            return;
        }
        const auto& m = doc.state();
        model::ModelNode n = m.nodes[static_cast<size_t>(selected)];
        const u64 key = kKeyNode + static_cast<u64>(selected) * 64;

        if (m_nameFor != selected || !ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows))
        {
            std::snprintf(m_nameBuf, sizeof(m_nameBuf), "%s", n.name.c_str());
            m_nameFor = selected;
        }
        ImGui::InputText("Name", m_nameBuf, sizeof(m_nameBuf));
        if (ImGui::IsItemDeactivatedAfterEdit() && n.name != m_nameBuf)
        {
            if (!doc.rename(selected, m_nameBuf)) ctx.status(std::format("'{}' is taken or empty", m_nameBuf));
        }
        ImGui::Text("Parent: %s", n.parent >= 0 ? m.nodes[static_cast<size_t>(n.parent)].name.c_str() : "(root)");

        ImGui::SeparatorText("Pivot (relative to the parent)");
        bool changed = false;
        if (ImGui::DragFloat3("Position", &n.position.x, 0.005f, -100.0f, 100.0f, "%.3f")) changed = true;
        breakWhenDone(doc);
        if (m_eulerFor != selected || m_eulerRev != doc.revision())
        {
            m_euler = glm::degrees(glm::eulerAngles(n.rotation));
            m_eulerFor = selected;
        }
        if (ImGui::DragFloat3("Rotation", &m_euler.x, 0.5f, -360.0f, 360.0f, "%.1f deg"))
        {
            n.rotation = glm::normalize(glm::quat(glm::radians(m_euler)));
            changed = true;
        }
        breakWhenDone(doc);
        if (ImGui::DragFloat3("Scale", &n.scale.x, 0.005f, -100.0f, 100.0f, "%.3f")) changed = true;
        breakWhenDone(doc);
        ImGui::Checkbox("Move the pivot only (P)", &pivotMode);
        if (ImGui::SmallButton("Reset transform"))
        {
            n.position = glm::vec3(0.0f);
            n.rotation = glm::quat(1, 0, 0, 0);
            n.scale = glm::vec3(1.0f);
            changed = true;
            m_eulerFor = -1;
        }

        ImGui::SeparatorText("Shape");
        int prim = static_cast<int>(n.primitive);
        if (ImGui::Combo("Primitive", &prim, "None\0Box\0Wedge\0Cylinder\0Sphere\0Plane\0"))
        {
            const auto next = static_cast<model::Primitive>(prim);
            if (next == model::Primitive::Plane) n.size.y = 0.0f;
            else if (n.primitive == model::Primitive::Plane && n.size.y < 1e-4f) n.size.y = 0.25f;
            n.primitive = next;
            changed = true;
        }
        if (n.primitive != model::Primitive::None)
        {
            if (n.primitive == model::Primitive::Plane)
            {
                float xz[2] = {n.size.x, n.size.z};
                if (ImGui::DragFloat2("Size (W, D)", xz, 0.005f, 0.0f, 100.0f, "%.3f"))
                {
                    n.size = {xz[0], 0.0f, xz[1]};
                    changed = true;
                }
            }
            else if (ImGui::DragFloat3("Size", &n.size.x, 0.005f, 0.0f, 100.0f, "%.3f"))
                changed = true;
            breakWhenDone(doc);
            if (ImGui::DragFloat3("Offset", &n.offset.x, 0.005f, -100.0f, 100.0f, "%.3f")) changed = true;
            breakWhenDone(doc);
            ImGui::TextDisabled("Offset: the shape's centre from the pivot.");
            if (n.primitive == model::Primitive::Cylinder || n.primitive == model::Primitive::Sphere)
            {
                int seg = n.segments;
                if (ImGui::SliderInt("Segments", &seg, 3, 64))
                {
                    n.segments = static_cast<u8>(seg);
                    changed = true;
                }
                breakWhenDone(doc);
            }
            ImGui::SeparatorText("Colour");
            int slot = static_cast<int>(n.slot);
            if (ImGui::Combo("Colour from", &slot, "Fixed (face colours)\0Skin\0Primary\0Accent\0Material (crafted)\0"))
            {
                n.slot = static_cast<model::MaterialSlot>(slot);
                changed = true;
            }
            if (n.slot == model::MaterialSlot::Fixed)
            {
                u32 all = n.faceColor[2];
                if (colorEdit("All faces", all))
                {
                    n.faceColor.fill(all);
                    changed = true;
                }
                breakWhenDone(doc);
            }
            else ImGui::TextDisabled("Previewed with the Model panel's slot colour.");
        }
        if (changed)
        {
            doc.setNode(selected, n, key);
            m_eulerRev = doc.revision();
        }
        if (n.primitive != model::Primitive::None) drawFaces(ctx, n);
    }
    ImGui::End();
}

void ModelTool::drawFaces(EditorContext& ctx, model::ModelNode& n)
{
    if (!ImGui::CollapsingHeader("Faces: colours and textures")) return;
    const auto& m = doc.state();
    const u64 key = kKeyNode + static_cast<u64>(selected) * 64 + 8;
    const bool isPlane = n.primitive == model::Primitive::Plane;
    if (isPlane) ImGui::TextDisabled("Transparent pixels (alpha < 50%%) cut out. Back mirrors Front unless set.");
    const std::array<size_t, 2> planeFaces = {2, 3};
    const std::array<size_t, 6> allFaces = {0, 1, 2, 3, 4, 5};
    const size_t* faces = isPlane ? planeFaces.data() : allFaces.data();
    const size_t faceCount = isPlane ? planeFaces.size() : allFaces.size();
    for (size_t fi = 0; fi < faceCount; ++fi)
    {
        const size_t f = faces[fi];
        ImGui::PushID(static_cast<int>(f));
        const char* heading = isPlane ? (f == 2 ? "Front (+Y)" : "Back (-Y)") : kFaceNames[f];
        ImGui::SeparatorText(heading);
        bool changed = false;
        if (n.slot == model::MaterialSlot::Fixed && colorEdit("Colour", n.faceColor[f])) changed = true;
        breakWhenDone(doc);
        auto& t = n.faceTexture[f];
        const bool mirrorBack = isPlane && f == 3 && t.texture < 0 && n.faceTexture[2].texture >= 0;
        const std::string current = t.texture >= 0 && static_cast<size_t>(t.texture) < m.textures.size() ? m.textures[static_cast<size_t>(t.texture)] :
                                                                                                           (mirrorBack ? "(same as front)" : "(none)");
        if (ImGui::BeginCombo("Texture", current.c_str()))
        {
            if (ImGui::Selectable(isPlane && f == 3 && n.faceTexture[2].texture >= 0 ? "(same as front)" : "(none)", t.texture < 0))
            {
                t.texture = -1;
                changed = true;
            }
            if (ctx.textures)
                for (const auto& [id, img] : ctx.textures->images)
                    if (ImGui::Selectable(id.c_str(), t.texture >= 0 && id == current))
                    {
                        const i32 idx = doc.addTexture(id);
                        t.texture = static_cast<i16>(idx);
                        changed = true;
                    }
            ImGui::EndCombo();
        }
        if (t.texture >= 0)
        {
            int rot = t.rotation;
            if (ImGui::SliderInt("Quarter turns", &rot, 0, 3))
            {
                t.rotation = static_cast<u8>(rot);
                changed = true;
            }
            if (ImGui::DragFloat4("UV offset, scale", &t.uv.x, 0.01f, -4.0f, 4.0f, "%.3f")) changed = true;
            breakWhenDone(doc);
            if (ImGui::SmallButton("Flip H"))
            {
                t.uv.x += t.uv.z;
                t.uv.z = -t.uv.z;
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Flip V"))
            {
                t.uv.y += t.uv.w;
                t.uv.w = -t.uv.w;
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Reset UV"))
            {
                t.rotation = 0;
                t.uv = {0, 0, 1, 1};
                changed = true;
            }
            if (!isPlane)
            {
                ImGui::SameLine();
                if (ImGui::SmallButton("Use on all faces"))
                {
                    const model::FaceTexture copy = t;
                    n.faceTexture.fill(copy);
                    changed = true;
                }
            }
        }
        if (changed) doc.setNode(selected, n, key + f);
        ImGui::PopID();
    }
}

void ModelTool::drawSockets(EditorContext& ctx)
{
    if (ImGui::Begin("Sockets"))
    {
        const auto& m = doc.state();
        ImGui::SetNextItemWidth(120);
        if (ImGui::BeginCombo("##std", "standard"))
        {
            for (const char* s : kSocketNames)
                if (ImGui::Selectable(s)) std::snprintf(m_newSocket, sizeof(m_newSocket), "%s", s);
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120);
        ImGui::InputText("##name", m_newSocket, sizeof(m_newSocket));
        ImGui::SameLine();
        ImGui::BeginDisabled(selected < 0 || m.findSocket(m_newSocket) != nullptr || !m_newSocket[0]);
        if (ImGui::Button("Add on node"))
        {
            if (doc.addSocket({m_newSocket, selected, glm::vec3(0.0f), glm::quat(1, 0, 0, 0)})) selectedSocket = static_cast<int>(doc.state().sockets.size()) - 1;
        }
        ImGui::EndDisabled();
        ImGui::Separator();
        for (size_t i = 0; i < m.sockets.size(); ++i)
        {
            const auto& s = m.sockets[i];
            if (ImGui::Selectable(std::format("{}  on {}##s{}", s.name, m.nodes[static_cast<size_t>(s.node)].name, i).c_str(), selectedSocket == static_cast<int>(i)))
            {
                selectedSocket = static_cast<int>(i);
                selected = s.node;
            }
        }
        if (selectedSocket >= 0)
        {
            const size_t si = static_cast<size_t>(selectedSocket);
            model::Socket s = m.sockets[si];
            ImGui::SeparatorText(s.name.c_str());
            ImGui::TextDisabled("The gizmo moves the socket while it's selected (Esc to drop).");
            bool changed = ImGui::DragFloat3("Position", &s.position.x, 0.005f, -10.0f, 10.0f, "%.3f");
            breakWhenDone(doc);
            glm::vec3 e = glm::degrees(glm::eulerAngles(s.rotation));
            if (ImGui::DragFloat3("Rotation", &e.x, 0.5f, -360.0f, 360.0f, "%.1f deg"))
            {
                s.rotation = glm::normalize(glm::quat(glm::radians(e)));
                changed = true;
            }
            breakWhenDone(doc);
            if (changed) doc.setSocket(si, s, kKeySocket + si * 4 + 1);

            const auto it = m_gear.find(s.name);
            if (ImGui::BeginCombo("Preview gear", it == m_gear.end() ? "(none)" : it->second.file.c_str()))
            {
                if (ImGui::Selectable("(none)")) m_gear.erase(s.name);
                for (const auto& f : modelFiles(ctx))
                    if (ImGui::Selectable(f.c_str()))
                    {
                        std::vector<u8> bytes;
                        readFileBytes(folder(ctx.assets->paths) / f, bytes);
                        auto r = model::readModel(bytes);
                        if (r.model) m_gear[s.name] = {f, std::move(*r.model)};
                        else ctx.status(f + ": " + r.error);
                    }
                ImGui::EndCombo();
            }
            if (ImGui::Button("Delete socket"))
            {
                m_gear.erase(s.name);
                doc.removeSocket(si);
                selectedSocket = -1;
            }
        }
    }
    ImGui::End();
}

void ModelTool::drawSets(EditorContext&)
{
    if (ImGui::Begin("Node sets"))
    {
        const auto& m = doc.state();
        ImGui::TextDisabled("Animation layer masks (upper_body, lower_body) and first_person.");
        ImGui::SetNextItemWidth(140);
        ImGui::InputText("##set", m_newSet, sizeof(m_newSet));
        ImGui::SameLine();
        ImGui::BeginDisabled(selected < 0 || !m_newSet[0]);
        if (ImGui::Button("From node + children"))
        {
            model::NodeSet set{m_newSet, {}};
            std::vector<bool> in(m.nodes.size(), false);
            for (size_t i = 0; i < m.nodes.size(); ++i)
            {
                const i32 p = m.nodes[i].parent;
                in[i] = static_cast<i32>(i) == selected || (p >= 0 && in[static_cast<size_t>(p)]);
                if (in[i]) set.nodes.push_back(static_cast<u16>(i));
            }
            doc.setNodeSet(set);
        }
        ImGui::EndDisabled();
        for (const auto& set : m.sets)
        {
            ImGui::PushID(set.name.c_str());
            const bool open = ImGui::TreeNode(std::format("{} ({} nodes)", set.name, set.nodes.size()).c_str());
            ImGui::SameLine();
            if (selected >= 0)
            {
                const bool has = std::find(set.nodes.begin(), set.nodes.end(), static_cast<u16>(selected)) != set.nodes.end();
                if (ImGui::SmallButton(has ? "remove selected" : "add selected"))
                {
                    model::NodeSet s = set;
                    if (has) std::erase(s.nodes, static_cast<u16>(selected));
                    else s.nodes.push_back(static_cast<u16>(selected));
                    doc.setNodeSet(s);
                }
                ImGui::SameLine();
            }
            const bool remove = ImGui::SmallButton("delete");
            if (open)
            {
                for (u16 n : set.nodes) ImGui::BulletText("%s", n < m.nodes.size() ? m.nodes[n].name.c_str() : "?");
                ImGui::TreePop();
            }
            ImGui::PopID();
            if (remove)
            {
                doc.removeNodeSet(set.name);
                break;
            }
        }
    }
    ImGui::End();
}

void ModelTool::drawModelPanel(EditorContext&)
{
    if (ImGui::Begin("Model"))
    {
        const auto& m = doc.state();
        size_t parts = 0;
        for (const auto& n : m.nodes)
            if (n.primitive != model::Primitive::None) ++parts;
        model::Model b = m;
        model::computeBounds(b);
        const glm::vec3 e = b.boundsMax - b.boundsMin;
        ImGui::Text("%zu nodes (%zu shapes), %zu sockets, %zu sets", m.nodes.size(), parts, m.sockets.size(), m.sets.size());
        ImGui::Text("size %.2f x %.2f x %.2f m", e.x, e.y, e.z);
        ImGui::SeparatorText("Slot preview colours");
        ImGui::TextDisabled("In game these come from the character or the crafted material.");
        constexpr std::array<const char*, 4> names = {"Skin", "Primary", "Accent", "Material"};
        for (size_t i = 1; i < model::kMaterialSlotCount; ++i)
        {
            u32 c = m.slotColors[i];
            if (colorEdit(names[i - 1], c)) doc.edit("Slot colour", kKeySlot + i).slotColors[i] = c;
            breakWhenDone(doc);
        }
        ImGui::Checkbox("Show the 1.8 m player marker", &m_showHeight);
        if (!m.textures.empty())
        {
            ImGui::SeparatorText("Textures used");
            for (const auto& t : m.textures) ImGui::BulletText("%s", t.c_str());
        }
    }
    ImGui::End();
}

void ModelTool::drawTextures(EditorContext& ctx)
{
    if (!ctx.textures) return;
    auto& tex = *ctx.textures;
    if (ImGui::Begin("Textures"))
    {
        ImGui::TextDisabled("assets/textures/models: 16 x 16 or 32 x 32 PNGs (alpha < 50%% cuts out).");
        ImGui::SetNextItemWidth(130);
        ImGui::InputTextWithHint("##new", "new texture id", m_newTexName, sizeof(m_newTexName));
        ImGui::SameLine();
        ImGui::RadioButton("16", &m_newTexSize, 16);
        ImGui::SameLine();
        ImGui::RadioButton("32", &m_newTexSize, 32);
        ImGui::SameLine();
        ImGui::BeginDisabled(!m_newTexName[0] || tex.images.contains(m_newTexName));
        if (ImGui::Button("New"))
        {
            const u8 fill = m_newTexTransparent ? 0u : 255u;
            TileImage img{m_newTexName, m_newTexSize, m_newTexSize, std::vector<u8>(static_cast<size_t>(m_newTexSize * m_newTexSize * 4), fill)};
            tex.images[img.id] = img;
            tex.unsaved.insert(img.id);
            tex.dirty = true;
            m_paintId = img.id;
            m_paintUndo.clear();
            m_newTexName[0] = 0;
        }
        ImGui::EndDisabled();
        ImGui::Checkbox("Start transparent", &m_newTexTransparent);
        ImGui::SameLine();
        if (ImGui::SmallButton("Reload from disk"))
        {
            tex.load(tex.folder);
            m_paintUndo.clear();
            ctx.status(std::format("Reloaded {} model textures", tex.images.size()));
        }
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##texfilter", "filter textures", m_texFilter, sizeof(m_texFilter));
        ImGui::Separator();
        std::string flt = m_texFilter;
        for (char& c : flt) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        for (const auto& [id, img] : tex.images)
        {
            if (!flt.empty())
            {
                std::string low = id;
                for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (low.find(flt) == std::string::npos) continue;
            }
            if (ImGui::Selectable(std::format("{}{}  ({} px)", id, tex.unsaved.contains(id) ? " *" : "", img.width).c_str(), id == m_paintId))
            {
                m_paintId = id;
                m_paintUndo.clear();
            }
        }
    }
    ImGui::End();
}

void ModelTool::drawPainter(EditorContext& ctx)
{
    if (!ctx.textures || m_paintId.empty()) return;
    auto& tex = *ctx.textures;
    auto it = tex.images.find(m_paintId);
    if (it == tex.images.end())
    {
        m_paintId.clear();
        return;
    }
    TileImage& img = it->second;
    bool open = true;
    if (ImGui::Begin("Pixel painter", &open))
    {
        ImGui::Text("%s  (%d x %d)%s", m_paintId.c_str(), img.width, img.height, tex.unsaved.contains(m_paintId) ? "  unsaved" : "");
        colorEdit("Colour", m_paintColor, true);
        ImGui::RadioButton("Pencil", &m_paintTool, 0);
        ImGui::SameLine();
        ImGui::RadioButton("Fill", &m_paintTool, 1);
        ImGui::SameLine();
        ImGui::RadioButton("Eraser", &m_paintTool, 2);
        ImGui::SameLine();
        ImGui::TextDisabled("RMB: pick");
        for (size_t i = 0; i < m_recent.size(); ++i)
        {
            if (i) ImGui::SameLine();
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::ColorButton("##r", toImVec(m_recent[i]), ImGuiColorEditFlags_AlphaPreview, ImVec2(18, 18))) m_paintColor = m_recent[i];
            ImGui::PopID();
        }

        const float avail = std::max(64.0f, std::min(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y - 58.0f));
        const float cell = std::floor(avail / static_cast<float>(img.width));
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const ImVec2 canvas(cell * static_cast<float>(img.width), cell * static_cast<float>(img.height));
        ImGui::InvisibleButton("canvas", canvas, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        for (i32 y = 0; y < img.height; ++y)
            for (i32 x = 0; x < img.width; ++x)
            {
                const ImVec2 a(origin.x + static_cast<float>(x) * cell, origin.y + static_cast<float>(y) * cell);
                const ImVec2 b(a.x + cell, a.y + cell);
                const u8* p = &img.rgba[static_cast<size_t>((y * img.width + x) * 4)];
                if (p[3] < 255) dl->AddRectFilled(a, b, ((x + y) & 1) ? IM_COL32(90, 90, 90, 255) : IM_COL32(140, 140, 140, 255));
                dl->AddRectFilled(a, b, IM_COL32(p[0], p[1], p[2], p[3]));
            }
        dl->AddRect(origin, ImVec2(origin.x + canvas.x, origin.y + canvas.y), IM_COL32(255, 255, 255, 120));

        if (ImGui::IsItemHovered())
        {
            const ImVec2 mp = ImGui::GetIO().MousePos;
            const i32 x = static_cast<i32>((mp.x - origin.x) / cell), y = static_cast<i32>((mp.y - origin.y) / cell);
            if (x >= 0 && y >= 0 && x < img.width && y < img.height)
            {
                u8* p = &img.rgba[static_cast<size_t>((y * img.width + x) * 4)];
                const u8 want[4] = {static_cast<u8>(m_paintColor >> 24), static_cast<u8>(m_paintColor >> 16), static_cast<u8>(m_paintColor >> 8),
                    static_cast<u8>(m_paintColor)};
                const u8 clearPx[4] = {0, 0, 0, 0};
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) m_paintColor = (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | p[3];
                else if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
                {
                    if (!m_stroke)
                    {
                        m_paintUndo.push_back(img.rgba);
                        if (m_paintUndo.size() > 32) m_paintUndo.erase(m_paintUndo.begin());
                        m_stroke = true;
                        if (m_paintTool != 2)
                        {
                            std::erase(m_recent, m_paintColor);
                            m_recent.insert(m_recent.begin(), m_paintColor);
                            if (m_recent.size() > 10) m_recent.pop_back();
                        }
                    }
                    bool changed = false;
                    if (m_paintTool == 0 && std::memcmp(p, want, 4) != 0)
                    {
                        std::memcpy(p, want, 4);
                        changed = true;
                    }
                    else if (m_paintTool == 2 && std::memcmp(p, clearPx, 4) != 0)
                    {
                        std::memcpy(p, clearPx, 4);
                        changed = true;
                    }
                    else if (m_paintTool == 1 && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && std::memcmp(p, want, 4) != 0)
                    {
                        // 4-connected flood fill of the clicked colour.
                        u8 from[4];
                        std::memcpy(from, p, 4);
                        std::vector<std::pair<i32, i32>> stack = {{x, y}};
                        while (!stack.empty())
                        {
                            auto [cx, cy] = stack.back();
                            stack.pop_back();
                            if (cx < 0 || cy < 0 || cx >= img.width || cy >= img.height) continue;
                            u8* q = &img.rgba[static_cast<size_t>((cy * img.width + cx) * 4)];
                            if (std::memcmp(q, from, 4) != 0) continue;
                            std::memcpy(q, want, 4);
                            stack.insert(stack.end(), {{cx + 1, cy}, {cx - 1, cy}, {cx, cy + 1}, {cx, cy - 1}});
                        }
                        changed = true;
                    }
                    if (changed)
                    {
                        tex.unsaved.insert(m_paintId);
                        tex.dirty = true;
                    }
                }
            }
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_stroke = false;

        ImGui::BeginDisabled(m_paintUndo.empty());
        if (ImGui::Button("Undo stroke"))
        {
            img.rgba = m_paintUndo.back();
            m_paintUndo.pop_back();
            tex.unsaved.insert(m_paintId);
            tex.dirty = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Clear transparent"))
        {
            m_paintUndo.push_back(img.rgba);
            if (m_paintUndo.size() > 32) m_paintUndo.erase(m_paintUndo.begin());
            std::fill(img.rgba.begin(), img.rgba.end(), 0);
            tex.unsaved.insert(m_paintId);
            tex.dirty = true;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!tex.unsaved.contains(m_paintId));
        if (ImGui::Button("Save texture"))
        {
            const auto err = tex.save(m_paintId);
            ctx.status(err.empty() ? "Saved textures/models/" + m_paintId + ".png" : err);
        }
        ImGui::EndDisabled();
        if (selected >= 0 && doc.state().nodes[static_cast<size_t>(selected)].primitive != model::Primitive::None)
        {
            ImGui::SameLine();
            if (ImGui::Button("Apply to selected"))
            {
                const i32 idx = doc.addTexture(m_paintId);
                model::ModelNode n = doc.state().nodes[static_cast<size_t>(selected)];
                if (n.primitive == model::Primitive::Plane)
                {
                    n.faceTexture[2].texture = static_cast<i16>(idx);
                    n.faceTexture[3].texture = -1; // mirror front onto back
                }
                else
                {
                    for (auto& ft : n.faceTexture) ft.texture = static_cast<i16>(idx);
                }
                doc.setNode(selected, n);
            }
        }
        ImGui::TextDisabled("Alpha < 50%% cuts out on models. (Textures aren't part of model undo.)");
    }
    ImGui::End();
    if (!open) m_paintId.clear();
}

} // namespace bq::editor
