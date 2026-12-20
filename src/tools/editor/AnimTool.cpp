#include "AnimTool.h"

#include "EditorDraw.h"

#include "gpu/Renderer.h"

#include <glm/gtc/quaternion.hpp>
#include <glm/matrix.hpp>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <format>

namespace bq::editor
{

namespace
{

constexpr u64 kKeyGizmo = 0x414E0000, kKeyMove = 0x414D0000, kKeyEvent = 0x41450000, kKeyCurve = 0x41430000, kKeyValue = 0x41560000;
constexpr float kRowH = 20.0f, kNameW = 190.0f, kRulerH = 22.0f, kKeyR = 5.0f;
constexpr std::array<const char*, model::kEaseCount> kEaseLabels = {"Step", "Linear", "Ease in/out", "Cubic"};
constexpr std::array<const char*, 5> kEventNames = {"hit", "footstep", "cast_release", "vfx", "sfx"};
constexpr std::array<ImU32, 3> kAxisColors = {IM_COL32(235, 90, 90, 255), IM_COL32(110, 215, 110, 255), IM_COL32(100, 150, 245, 255)};

std::string str(std::string_view s) { return std::string(s); }

// A key's value as the three numbers the panels show: xyz, or XYZ euler degrees for rotations.
glm::vec3 shown(model::Channel c, const glm::vec4& v)
{
    if (c != model::Channel::Rotation) return glm::vec3(v);
    return glm::degrees(glm::eulerAngles(glm::quat(v.w, v.x, v.y, v.z)));
}
glm::vec4 fromShown(model::Channel c, const glm::vec3& s)
{
    if (c != model::Channel::Rotation) return glm::vec4(s, 0.0f);
    const glm::quat q(glm::radians(s));
    return {q.x, q.y, q.z, q.w};
}

ImU32 easeColor(model::Ease e)
{
    switch (e)
    {
        case model::Ease::Step: return IM_COL32(200, 200, 200, 255);
        case model::Ease::Linear: return IM_COL32(240, 200, 80, 255);
        case model::Ease::EaseInOut: return IM_COL32(120, 200, 250, 255);
        case model::Ease::Cubic: return IM_COL32(200, 140, 250, 255);
    }
    return IM_COL32_WHITE;
}

void diamond(ImDrawList* dl, ImVec2 c, float r, ImU32 fill, bool selected)
{
    const ImVec2 p[4] = {{c.x, c.y - r}, {c.x + r, c.y}, {c.x, c.y + r}, {c.x - r, c.y}};
    dl->AddConvexPolyFilled(p, 4, fill);
    dl->AddPolyline(p, 4, selected ? IM_COL32(255, 255, 255, 255) : IM_COL32(20, 20, 20, 255), ImDrawFlags_Closed, selected ? 2.0f : 1.0f);
}

} // namespace

// ---- files and model ----------------------------------------------------------------------------

std::filesystem::path AnimTool::suggestedPath(const vfs::WorkspacePaths& p) const
{
    return folder(p) / (m_modelId.empty() ? std::string("untitled") : m_modelId) / (doc.state().name + ".bqanim");
}

std::filesystem::path AnimTool::newFilePath(const vfs::WorkspacePaths& p, const std::string& name) const
{
    if (name.find('/') != std::string::npos || m_modelId.empty()) return folder(p) / (name + extension());
    return folder(p) / m_modelId / (name + extension());
}

std::string AnimTool::createFile(const std::filesystem::path& file, const std::filesystem::path& from)
{
    if (auto err = EditorTool::createFile(file, from); !err.empty()) return err;
    // As openFile: a clip in animations/<model>/ plays on that model.
    const std::string dir = file.parent_path().filename().string();
    if (dir != "animations" && dir != m_modelId) m_pendingModel = dir;
    time = 0.0f;
    return {};
}

void AnimTool::newDocument()
{
    doc.newClip("idle", 1.0f, true);
    time = 0.0f;
    playing = false;
    keySel.clear();
    m_selEvent = -1;
}

std::string AnimTool::openFile(const std::filesystem::path& file)
{
    std::vector<u8> bytes;
    if (!readFileBytes(file, bytes)) return "can't read " + file.string();
    if (auto err = doc.open(bytes); !err.empty()) return err;
    path = file;
    time = 0.0f;
    playing = false;
    keySel.clear();
    m_selEvent = -1;
    // animations/<model>/<clip>.bqanim plays on models/<model>.bqmodel.
    const std::string dir = file.parent_path().filename().string();
    if (dir != "animations" && dir != m_modelId) m_pendingModel = dir;
    return {};
}

std::string AnimTool::saveFile(const std::filesystem::path& file)
{
    if (auto err = model::validate(doc.state()); !err.empty()) return err;
    if (auto err = writeFileAtomic(file, doc.save()); !err.empty()) return err;
    doc.markSaved();
    path = file;
    return {};
}

void AnimTool::applyOptions(const CommandLine& cli)
{
    if (auto t = cli.get("time")) time = std::clamp(std::strtof(t->c_str(), nullptr), 0.0f, doc.state().length);
    // For screenshots of the views that otherwise need clicks.
    if (auto n = cli.get("select")) m_pendingSelect = *n;
    if (cli.has("curves")) m_curves = true;
    if (cli.has("onion")) m_onion = true;
    if (auto g = cli.get("gltf")) m_import.pendingFile = *g;
    if (auto a = cli.get("gltf-anim")) m_import.pendingAnim = *a;
}

void AnimTool::setModel(model::Model m, std::string id)
{
    m_model = std::move(m);
    m_modelId = std::move(id);
    selected = -1;
}

void AnimTool::loadPendingModel(EditorContext& ctx)
{
    if (!ctx.assets) return;
    m_assetsRoot = ctx.assets->paths.assetsRoot;
    if (m_pendingModel.empty() && m_modelId.empty()) m_pendingModel = "humanoid";
    if (m_pendingModel.empty()) return;
    const std::string id = std::exchange(m_pendingModel, {});
    std::vector<u8> bytes;
    if (!readFileBytes(m_assetsRoot / "models" / (id + ".bqmodel"), bytes)) return; // keep the current model
    auto r = model::readModel(bytes);
    if (r.model)
    {
        setModel(std::move(*r.model), id);
        if (!m_pendingSelect.empty()) selected = m_model.findNode(std::exchange(m_pendingSelect, {}));
        if (ctx.camera) frameCamera(*ctx.camera);
    }
    else if (ctx.status) ctx.status(id + ".bqmodel: " + r.error);
}

std::vector<std::string> AnimTool::assetFiles(const std::filesystem::path& dir, const char* ext) const
{
    std::vector<std::string> out;
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec)) return out;
    for (const auto& e : std::filesystem::recursive_directory_iterator(dir, ec))
        if (e.is_regular_file() && e.path().extension() == ext) out.push_back(std::filesystem::relative(e.path(), dir, ec).generic_string());
    std::sort(out.begin(), out.end());
    return out;
}

bool AnimTool::focusBounds(glm::vec3& lo, glm::vec3& hi) const
{
    if (m_model.nodes.empty()) return false;
    lo = m_model.boundsMin;
    hi = m_model.boundsMax;
    return glm::any(glm::lessThan(lo, hi));
}

// ---- playback and posing ------------------------------------------------------------------------

float AnimTool::snap(float t) const { return fps > 0.0f ? std::round(t * fps) / fps : t; }

void AnimTool::advance(float dt)
{
    const auto& c = doc.state();
    if (!playing) return;
    time += dt * speed;
    if (time > c.length)
    {
        if (c.loop) time = std::fmod(time, c.length);
        else
        {
            time = c.length;
            playing = false;
        }
    }
}

void AnimTool::poseAt(float t, model::Pose& out) const
{
    const auto& c = doc.state();
    const auto binding = model::bindClip(c, m_model);
    if (!m_layered || m_baseClip.tracks.empty())
    {
        model::samplePose(c, binding, m_model, t, out);
        return;
    }
    // The base clip loops under this clip, which plays only on the mask's nodes: the game's blend.
    model::samplePose(m_baseClip, model::bindClip(m_baseClip, m_model), m_model, std::fmod(t, m_baseClip.length), out);
    model::Pose layer;
    model::samplePose(c, binding, m_model, t, layer);
    std::vector<u8> mask;
    if (const auto* set = m_model.findSet(m_maskSet))
    {
        mask.assign(m_model.nodes.size(), 0);
        for (u16 n : set->nodes)
            if (n < mask.size()) mask[n] = 1;
    }
    model::blendPoses(out, layer, 1.0f, mask);
}

bool AnimTool::keySelected()
{
    if (selected < 0 || static_cast<size_t>(selected) >= m_model.nodes.size()) return false;
    model::Pose pose;
    poseAt(time, pose);
    const i32 nodes[1] = {selected};
    return doc.keyPose(m_model, pose, nodes, snap(time));
}

// ---- key selection ------------------------------------------------------------------------------

std::vector<edit::KeyRef> AnimTool::selectedRefs() const
{
    std::vector<edit::KeyRef> out;
    const auto& c = doc.state();
    for (const auto& s : keySel)
    {
        if (s.track >= c.tracks.size()) continue;
        const auto& keys = c.tracks[s.track].keys;
        for (size_t k = 0; k < keys.size(); ++k)
            if (std::abs(keys[k].time - s.time) < edit::kKeyTimeEpsilon * 2.0f)
            {
                out.push_back({s.track, k});
                break;
            }
    }
    return out;
}

bool AnimTool::isSelected(size_t track, float t) const
{
    return std::any_of(keySel.begin(), keySel.end(), [&](const KeySel& s)
    { return s.track == track && std::abs(s.time - t) < edit::kKeyTimeEpsilon * 2.0f; });
}

void AnimTool::selectKey(size_t track, float t, bool add)
{
    if (!add) keySel.clear();
    if (!isSelected(track, t)) keySel.push_back({track, t});
}

void AnimTool::dropMissingSelection()
{
    // After undo, a delete or a track removal some selected keys no longer exist.
    const auto refs = selectedRefs();
    if (refs.size() == keySel.size()) return;
    std::vector<KeySel> kept;
    for (const auto& r : refs) kept.push_back({r.track, doc.state().tracks[r.track].keys[r.key].time});
    keySel = std::move(kept);
}

void AnimTool::shortcuts(EditorContext&)
{
    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) return;
    const float frame = fps > 0.0f ? 1.0f / fps : 1.0f / 30.0f;
    if (ImGui::IsKeyPressed(ImGuiKey_Space, false))
    {
        if (!playing && time >= doc.state().length - 1e-4f) time = 0.0f;
        playing = !playing;
    }
    if (!io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_K, false)) keySelected();
    if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) && !keySel.empty())
    {
        const auto refs = selectedRefs();
        doc.deleteKeys(refs);
        keySel.clear();
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C, false) && !keySel.empty()) m_clipboard = doc.copyKeys(selectedRefs());
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V, false) && !m_clipboard.empty()) doc.pasteKeys(m_clipboard, snap(time));
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) time = std::max(0.0f, snap(time - frame));
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) time = std::min(doc.state().length, snap(time + frame));
    if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) time = 0.0f;
    if (ImGui::IsKeyPressed(ImGuiKey_End, false)) time = doc.state().length;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    {
        keySel.clear();
        selected = -1;
        m_selEvent = -1;
    }
}

// ---- viewport -----------------------------------------------------------------------------------

void AnimTool::buildScene(EditorContext& ctx, client::FrameView& view)
{
    m_draw.clear();
    if (!m_model.nodes.empty())
    {
        model::Pose pose;
        poseAt(time, pose);
        std::vector<glm::mat4> mats;
        model::evaluate(m_model, &pose, mats);
        model::appendModel(m_draw, m_model, mats, glm::mat4(1.0f), m_model.slotColors, ctx.textures ? &ctx.textures->atlas : nullptr);
        m_import.appendSkeleton(m_draw, *this);
        view.models = &m_draw;
    }
    if (m_quad.enabled) m_quad.buildSubViews(ctx, view, *this);
}

void AnimTool::drawViewportToolbar(EditorContext& ctx)
{
    if (!ctx.gizmo) return;
    const glm::vec4 rect =
        (ctx.viewRect.z > 1.0f && ctx.viewRect.w > 1.0f) ? ctx.viewRect : glm::vec4(0.0f, 0.0f, ctx.view.size.x, ctx.view.size.y);
    ImGui::SetNextWindowPos(ImVec2(rect.x + rect.z * 0.5f, rect.y + 10.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.86f);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoNav;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 4.0f));

    if (ImGui::Begin("##anim_viewport_toolbar", nullptr, flags))
    {
        Gizmo& g = *ctx.gizmo;
        if (viewportToolbarButton("Select", g.mode == GizmoMode::Select, "Select tool (Q)\nPick nodes in the 3D view without a transform gizmo"))
            g.mode = GizmoMode::Select;
        ImGui::SameLine();
        if (viewportToolbarButton("Translate", g.mode == GizmoMode::Move, "Translate tool (W)\nMove the selected node and key its position"))
            g.mode = GizmoMode::Move;
        ImGui::SameLine();
        if (viewportToolbarButton("Rotate", g.mode == GizmoMode::Rotate, "Rotate tool (E)\nRotate the selected node and key its rotation"))
            g.mode = GizmoMode::Rotate;
        ImGui::SameLine();
        if (viewportToolbarButton("Scale", g.mode == GizmoMode::Scale, "Scale tool (R)\nScale the selected node and key its scale"))
            g.mode = GizmoMode::Scale;

        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();

        const bool spaceEditable = g.mode == GizmoMode::Move || g.mode == GizmoMode::Rotate;
        ImGui::BeginDisabled(!spaceEditable);
        const char* spaceLabel = (!spaceEditable && g.mode != GizmoMode::Select) ? "Local##space" : (g.localAxes ? "Local##space" : "World##space");
        if (viewportToolbarButton(spaceLabel, g.localAxes && spaceEditable, "Coordinate space: World / Local (X)\nApplies to Translate and Rotate (Scale is always Local)"))
            g.localAxes = !g.localAxes;
        ImGui::EndDisabled();

        ImGui::SameLine();
        const std::string snapTip = std::format("Snap transforms (right-click for steps)\nMove: {:.2f} m   Rotate: {:.0f} deg   Scale: {:.2f}",
            g.moveSnap, g.rotateSnap, g.scaleSnap);
        if (viewportToolbarButton("Snap", g.snapEnabled, snapTip.c_str())) g.snapEnabled = !g.snapEnabled;
        drawSnapStepsPopup(g);

        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();
        if (viewportToolbarButton("Quad", m_quad.enabled, "Quad viewport mode\nShow Top, Perspective, Front, and Side views"))
            m_quad.toggle(*this);
    }
    ImGui::End();
    ImGui::PopStyleVar(5);
}

void AnimTool::drawViewportScene(EditorContext& ctx, const std::vector<glm::mat4>& mats, int gizmoId)
{
    // Onion skins: the pose a step before (blue) and after (orange) as wireframes.
    if (m_onion)
        for (int side = -1; side <= 1; side += 2)
        {
            const float t = std::clamp(time + static_cast<float>(side) * m_onionStep, 0.0f, doc.state().length);
            model::Pose op;
            poseAt(t, op);
            std::vector<glm::mat4> om;
            model::evaluate(m_model, &op, om);
            const ImU32 col = side < 0 ? IM_COL32(90, 150, 255, 150) : IM_COL32(255, 160, 60, 150);
            for (size_t i = 0; i < m_model.nodes.size(); ++i)
                if (m_model.nodes[i].primitive != model::Primitive::None)
                    wirePrimitive(ctx, m_model.nodes[i].primitive, model::primitiveMatrix(m_model.nodes[i], om[i]), col, 1.0f);
        }

    if (selected >= 0)
    {
        const auto& n = m_model.nodes[static_cast<size_t>(selected)];
        if (n.primitive != model::Primitive::None)
            wirePrimitive(ctx, n.primitive, model::primitiveMatrix(n, mats[static_cast<size_t>(selected)]), IM_COL32(255, 220, 60, 255), 2.0f);
        label(ctx, glm::vec3(mats[static_cast<size_t>(selected)][3]), IM_COL32(255, 255, 255, 230), n.name.c_str());
    }

    GizmoResult r;
    if (ctx.gizmo && selected >= 0 && !playing)
    {
        // Posing with the gizmo sets a key at the playhead on the channel it changes.
        GizmoView gv = ctx.view;
        gv.id = gizmoId;
        glm::mat4 world = mats[static_cast<size_t>(selected)];
        r = ctx.gizmo->manipulate(gv, world);
        if (r.changed)
        {
            const i32 parent = m_model.nodes[static_cast<size_t>(selected)].parent;
            const glm::mat4 local = parent >= 0 ? glm::inverse(mats[static_cast<size_t>(parent)]) * world : world;
            const auto t = model::decompose(local);
            const model::Channel ch = ctx.gizmo->mode == GizmoMode::Move ? model::Channel::Position :
                ctx.gizmo->mode == GizmoMode::Rotate                     ? model::Channel::Rotation :
                                                                           model::Channel::Scale;
            const auto rest = model::restPose(m_model)[static_cast<size_t>(selected)];
            const std::string& node = m_model.nodes[static_cast<size_t>(selected)].name;
            const float kt = snap(time);
            model::Ease ease = model::Ease::Linear;
            if (const i32 ti = doc.findTrack(node, ch); ti >= 0)
                for (const auto& k : doc.state().tracks[static_cast<size_t>(ti)].keys)
                    if (std::abs(k.time - kt) < edit::kKeyTimeEpsilon) ease = k.ease;
            doc.setKey(node, ch, kt, model::relativeValue(ch, rest, t), ease, kKeyGizmo + static_cast<u64>(selected) * 4 + static_cast<u64>(ch));
        }
        if (r.released) doc.breakMerge();
    }
    else if (ctx.gizmo && !m_quad.enabled) ctx.gizmo->cancel();

    if (ctx.view.mouseClicked && ctx.viewportMouse && !r.hovered && !r.active && !ImGui::GetIO().KeyAlt)
    {
        const client::Ray ray = ctx.view.camera.ray(ctx.view.mouse, ctx.view.size);
        selected = model::pickPrimitive(m_model, mats, ray.origin, ray.dir);
    }
}

void AnimTool::drawViewport(EditorContext& ctx)
{
    if (selected >= static_cast<i32>(m_model.nodes.size())) selected = -1;

    std::vector<glm::mat4> mats;
    if (!m_model.nodes.empty())
    {
        model::Pose pose;
        poseAt(time, pose);
        model::evaluate(m_model, &pose, mats);
    }

    if (!m_quad.enabled)
    {
        drawViewportToolbar(ctx);
        if (!m_model.nodes.empty()) drawViewportScene(ctx, mats, 0);
        return;
    }

    const auto quadSlots = m_quad.slots(ctx);
    const int hoveredQuad = m_quad.handleNavigation(ctx, quadSlots, *this);
    drawViewportToolbar(ctx);

    m_quad.renderQuads(ctx, quadSlots, hoveredQuad, [&](EditorContext& subCtx, int q)
    {
        if (!m_model.nodes.empty()) drawViewportScene(subCtx, mats, q);
    });
}

// ---- panels -------------------------------------------------------------------------------------

void AnimTool::drawPanels(EditorContext& ctx)
{
    loadPendingModel(ctx);
    advance(ImGui::GetIO().DeltaTime);
    shortcuts(ctx);
    dropMissingSelection();
    if (m_selEvent >= static_cast<int>(doc.state().events.size())) m_selEvent = -1;
    drawClipPanel(ctx);
    drawKeyPanel(ctx);
    drawEventsPanel(ctx);
    drawTimeline(ctx);
    m_import.draw(ctx, *this);
}

void AnimTool::drawClipPanel(EditorContext& ctx)
{
    const auto& c = doc.state();
    if (ImGui::Begin("Clip"))
    {
        if (m_nameRev != doc.revision())
        {
            std::snprintf(m_nameBuf, sizeof(m_nameBuf), "%s", c.name.c_str());
            m_nameRev = doc.revision();
        }
        ImGui::InputText("Name", m_nameBuf, sizeof(m_nameBuf));
        if (ImGui::IsItemDeactivatedAfterEdit() && m_nameBuf[0]) doc.rename(m_nameBuf);

        static bool stretch = false;
        float len = c.length;
        ImGui::DragFloat("Length (s)", &len, 0.01f, 0.05f, 60.0f, "%.2f");
        if (ImGui::IsItemDeactivatedAfterEdit() || (ImGui::IsItemEdited() && !ImGui::IsItemActive())) doc.setLength(std::max(0.05f, len), stretch);
        ImGui::SameLine();
        ImGui::Checkbox("stretch keys", &stretch);
        bool loop = c.loop;
        if (ImGui::Checkbox("Loops", &loop)) doc.setLoop(loop);
        ImGui::SliderFloat("Snap (fps)", &fps, 0.0f, 60.0f, fps > 0.0f ? "%.0f" : "free");
        ImGui::Text("%zu tracks, %zu events", c.tracks.size(), c.events.size());

        ImGui::SeparatorText("Model");
        if (ImGui::BeginCombo("Plays on", m_modelId.empty() ? "(none)" : m_modelId.c_str()))
        {
            for (const auto& f : assetFiles(m_assetsRoot / "models", ".bqmodel"))
            {
                const std::string id = f.substr(0, f.size() - 8);
                if (ImGui::Selectable(id.c_str(), id == m_modelId)) m_pendingModel = id;
            }
            ImGui::EndCombo();
        }
        ImGui::TextDisabled("Clips bind by node name, so any model with these names plays them.");
        if (ImGui::Button("Import from glTF...")) m_import.open = true;
        ImGui::SameLine();
        ImGui::TextDisabled("retarget a .glb's animations onto this model");
        const auto binding = model::bindClip(c, m_model);
        if (binding.missing.empty()) ImGui::TextColored(ImVec4(0.5f, 0.85f, 0.5f, 1.0f), "Every track finds its node on %s.", m_modelId.c_str());
        else
        {
            ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "%s lacks %zu node(s) (their tracks are ignored):", m_modelId.c_str(), binding.missing.size());
            for (const auto& n : binding.missing) ImGui::BulletText("%s", n.c_str());
        }

        ImGui::SeparatorText("Preview");
        ImGui::Checkbox("Onion skins", &m_onion);
        if (m_onion)
        {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(100.0f);
            ImGui::DragFloat("step (s)", &m_onionStep, 0.01f, 0.02f, 1.0f, "%.2f");
        }
        ImGui::DragFloat("Speed", &speed, 0.01f, 0.05f, 4.0f, "%.2fx");
        ImGui::Checkbox("Layer over a base clip", &m_layered);
        if (m_layered)
        {
            if (ImGui::BeginCombo("Base clip", m_baseFile.empty() ? "(pick one)" : m_baseFile.c_str()))
            {
                for (const auto& f : assetFiles(m_assetsRoot / "animations", ".bqanim"))
                    if (ImGui::Selectable(f.c_str(), f == m_baseFile))
                    {
                        std::vector<u8> bytes;
                        readFileBytes(m_assetsRoot / "animations" / f, bytes);
                        auto r = model::readClip(bytes);
                        if (r.clip)
                        {
                            m_baseFile = f;
                            m_baseClip = std::move(*r.clip);
                        }
                        else if (ctx.status) ctx.status(f + ": " + r.error);
                    }
                ImGui::EndCombo();
            }
            if (ImGui::BeginCombo("Mask", m_maskSet.empty() ? "(all nodes)" : m_maskSet.c_str()))
            {
                if (ImGui::Selectable("(all nodes)", m_maskSet.empty())) m_maskSet.clear();
                for (const auto& s : m_model.sets)
                    if (ImGui::Selectable(s.name.c_str(), s.name == m_maskSet)) m_maskSet = s.name;
                ImGui::EndCombo();
            }
            ImGui::TextDisabled("This clip plays on the mask's nodes over the base, as the game layers an attack over a run.");
        }
    }
    ImGui::End();
}

void AnimTool::drawKeyPanel(EditorContext&)
{
    if (ImGui::Begin("Key"))
    {
        const auto refs = selectedRefs();
        const auto& c = doc.state();
        if (refs.empty())
        {
            ImGui::TextDisabled("Select keys in the timeline. K keys the selected node at the playhead;");
            ImGui::TextDisabled("moving it with the gizmo keys the channel it changes.");
            if (selected >= 0 && static_cast<size_t>(selected) < m_model.nodes.size())
            {
                ImGui::Text("Node: %s", m_model.nodes[static_cast<size_t>(selected)].name.c_str());
                if (ImGui::Button("Key node (K)")) keySelected();
            }
        }
        else if (refs.size() == 1)
        {
            const auto& t = c.tracks[refs[0].track];
            const auto& k = t.keys[refs[0].key];
            ImGui::Text("%s  %s", t.node.c_str(), str(model::channelName(t.channel)).c_str());
            float kt = k.time;
            if (ImGui::DragFloat("Time (s)", &kt, 0.005f, 0.0f, c.length, "%.3f"))
            {
                const float d = std::clamp(kt, 0.0f, c.length) - k.time;
                doc.moveKeys(refs, d, kKeyMove);
                keySel = {{refs[0].track, std::clamp(kt, 0.0f, c.length)}};
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) doc.breakMerge();
            glm::vec3 v = shown(t.channel, k.value);
            const char* label = t.channel == model::Channel::Rotation ? "Rotation (deg)" : t.channel == model::Channel::Position ? "Offset (m)" :
                                                                                                                                   "Scale";
            if (ImGui::DragFloat3(label, &v.x, t.channel == model::Channel::Rotation ? 0.5f : 0.005f))
                doc.setKey(t.node, t.channel, k.time, fromShown(t.channel, v), k.ease, kKeyValue + refs[0].track);
            if (ImGui::IsItemDeactivatedAfterEdit()) doc.breakMerge();
            int ease = static_cast<int>(k.ease);
            if (ImGui::Combo("Easing", &ease, kEaseLabels.data(), static_cast<int>(kEaseLabels.size()))) doc.setEase(refs, static_cast<model::Ease>(ease));
            ImGui::TextDisabled("Values are relative to the node's rest pose.");
        }
        else
        {
            ImGui::Text("%zu keys selected", refs.size());
            int ease = -1;
            for (const auto& r : refs)
            {
                const int e = static_cast<int>(c.tracks[r.track].keys[r.key].ease);
                ease = ease == -1 || ease == e ? e : -2;
            }
            const char* preview = ease >= 0 ? kEaseLabels[static_cast<size_t>(ease)] : "(mixed)";
            if (ImGui::BeginCombo("Easing", preview))
            {
                for (size_t i = 0; i < kEaseLabels.size(); ++i)
                    if (ImGui::Selectable(kEaseLabels[i], static_cast<int>(i) == ease)) doc.setEase(refs, static_cast<model::Ease>(i));
                ImGui::EndCombo();
            }
        }
        if (!refs.empty())
        {
            if (ImGui::Button("Copy (Ctrl+C)")) m_clipboard = doc.copyKeys(refs);
            ImGui::SameLine();
            if (ImGui::Button("Delete (Del)"))
            {
                doc.deleteKeys(refs);
                keySel.clear();
            }
        }
        if (!m_clipboard.empty())
        {
            if (!refs.empty()) ImGui::SameLine();
            if (ImGui::Button("Paste at playhead (Ctrl+V)")) doc.pasteKeys(m_clipboard, snap(time));
        }
    }
    ImGui::End();
}

void AnimTool::drawEventsPanel(EditorContext&)
{
    const auto& c = doc.state();
    if (ImGui::Begin("Events"))
    {
        ImGui::SetNextItemWidth(140.0f);
        if (ImGui::BeginCombo("##newevent", m_newEvent))
        {
            for (const char* n : kEventNames)
                if (ImGui::Selectable(n)) std::snprintf(m_newEvent, sizeof(m_newEvent), "%s", n);
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("Add at playhead"))
        {
            doc.addEvent({snap(time), m_newEvent, {}});
            for (size_t i = 0; i < doc.state().events.size(); ++i)
                if (std::abs(doc.state().events[i].time - snap(time)) < 1e-4f && doc.state().events[i].name == m_newEvent) m_selEvent = static_cast<int>(i);
        }
        ImGui::TextDisabled("hit lines up the swing, footstep, cast_release, vfx / sfx with an id in the tag.");
        for (size_t i = 0; i < c.events.size(); ++i)
        {
            const auto& e = c.events[i];
            const std::string text = std::format("{:.2f} s  {}{}{}###ev{}", e.time, e.name, e.tag.empty() ? "" : "  ", e.tag, i);
            if (ImGui::Selectable(text.c_str(), static_cast<int>(i) == m_selEvent))
            {
                m_selEvent = static_cast<int>(i);
                time = e.time;
            }
        }
        if (m_selEvent >= 0)
        {
            ImGui::Separator();
            model::ClipEvent e = c.events[static_cast<size_t>(m_selEvent)];
            bool changed = ImGui::DragFloat("Time (s)", &e.time, 0.005f, 0.0f, c.length, "%.3f");
            char name[32], tag[64];
            std::snprintf(name, sizeof(name), "%s", e.name.c_str());
            std::snprintf(tag, sizeof(tag), "%s", e.tag.c_str());
            if (ImGui::InputText("Name", name, sizeof(name)))
            {
                e.name = name;
                changed = true;
            }
            if (ImGui::InputText("Tag", tag, sizeof(tag)))
            {
                e.tag = tag;
                changed = true;
            }
            if (changed)
            {
                e.time = std::clamp(e.time, 0.0f, c.length);
                doc.setEvent(static_cast<size_t>(m_selEvent), e, kKeyEvent + static_cast<u64>(m_selEvent));
                // Events stay sorted by time: follow this one.
                for (size_t i = 0; i < doc.state().events.size(); ++i)
                    if (doc.state().events[i] == e) m_selEvent = static_cast<int>(i);
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) doc.breakMerge();
            if (ImGui::Button("Delete event"))
            {
                doc.removeEvent(static_cast<size_t>(m_selEvent));
                m_selEvent = -1;
            }
        }
    }
    ImGui::End();
}

// ---- timeline -----------------------------------------------------------------------------------

void AnimTool::drawTimeline(EditorContext& ctx)
{
    const auto& c = doc.state();
    if (ImGui::Begin("Timeline"))
    {
        if (ImGui::Button(playing ? "Pause" : "Play"))
        {
            if (!playing && time >= c.length - 1e-4f) time = 0.0f;
            playing = !playing;
        }
        ImGui::SameLine();
        if (ImGui::Button("|<")) time = 0.0f;
        ImGui::SameLine();
        if (ImGui::Button(">|")) time = c.length;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90.0f);
        ImGui::DragFloat("##time", &time, 0.005f, 0.0f, c.length, "%.3f s");
        time = std::clamp(time, 0.0f, c.length);
        ImGui::SameLine();
        ImGui::TextDisabled("frame %d", fps > 0.0f ? static_cast<int>(std::round(time * fps)) : 0);
        ImGui::SameLine();
        if (ImGui::RadioButton("Dope sheet", !m_curves)) m_curves = false;
        ImGui::SameLine();
        if (ImGui::RadioButton("Curves", m_curves)) m_curves = true;
        ImGui::SameLine();
        ImGui::TextDisabled("Space play, K key, Del, Ctrl+C/V, arrows step, drag keys, right click: easing");

        const float width = ImGui::GetContentRegionAvail().x;
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float left = origin.x + kNameW;
        const float pps = std::max(1.0f, (width - kNameW - 12.0f) / std::max(c.length, 0.01f));
        ImDrawList* dl = ImGui::GetWindowDrawList();

        // Ruler: ticks, labels, the playhead; click or drag to scrub.
        ImGui::InvisibleButton("##ruler", ImVec2(width, kRulerH));
        const bool rulerActive = ImGui::IsItemActive();
        dl->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + kRulerH), IM_COL32(35, 38, 44, 255));
        float step = 0.05f;
        while (step * pps < 45.0f) step *= 2.0f;
        for (float t = 0.0f; t <= c.length + 1e-4f; t += step)
        {
            const float x = left + t * pps;
            dl->AddLine(ImVec2(x, origin.y + kRulerH * 0.55f), ImVec2(x, origin.y + kRulerH), IM_COL32(150, 150, 160, 255));
            dl->AddText(ImVec2(x + 2.0f, origin.y + 2.0f), IM_COL32(170, 170, 180, 255), std::format("{:.2f}", t).c_str());
        }
        if (fps > 0.0f && pps / fps > 6.0f)
            for (float t = 0.0f; t <= c.length + 1e-4f; t += 1.0f / fps)
                dl->AddLine(ImVec2(left + t * pps, origin.y + kRulerH * 0.8f), ImVec2(left + t * pps, origin.y + kRulerH), IM_COL32(110, 110, 120, 255));
        if (rulerActive)
        {
            time = std::clamp(snap((ImGui::GetIO().MousePos.x - left) / pps), 0.0f, c.length);
            playing = false;
        }

        // The playhead: on the ruler in this window's draw list, and over the rows in the rows
        // child's own list (drawn last there, so it sits on the keys but under other windows).
        const float px = left + time * pps;
        const ImU32 playhead = IM_COL32(255, 80, 80, 255);
        dl->AddLine(ImVec2(px, origin.y), ImVec2(px, origin.y + kRulerH), playhead, 2.0f);
        ImGui::BeginChild("##tlrows", ImVec2(0, 0), ImGuiChildFlags_None);
        if (m_curves) drawCurves(ctx, left, pps);
        else drawDopeSheet(ctx, left, pps);
        const ImVec2 rowsPos = ImGui::GetWindowPos();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(px, rowsPos.y), ImVec2(px, rowsPos.y + ImGui::GetWindowHeight()), playhead, 2.0f);
        ImGui::EndChild();
    }
    ImGui::End();
}

void AnimTool::drawDopeSheet(EditorContext&, float left, float pps)
{
    const auto& c = doc.state();
    struct Row
    {
        enum Kind
        {
            Events,
            Node,
            Track
        } kind;
        std::string node;
        i32 track = -1;
        bool missing = false;
    };
    std::vector<Row> rows;
    rows.push_back({Row::Events, {}, -1});
    std::vector<bool> placed(c.tracks.size(), false);
    auto addNode = [&](const std::string& node, bool missing)
    {
        rows.push_back({Row::Node, node, -1, missing});
        for (size_t t = 0; t < c.tracks.size(); ++t)
            if (c.tracks[t].node == node)
            {
                placed[t] = true;
                if (!m_collapsed.contains(node)) rows.push_back({Row::Track, node, static_cast<i32>(t), missing});
            }
    };
    for (size_t i = 0; i < m_model.nodes.size(); ++i)
    {
        const std::string& n = m_model.nodes[i].name;
        const bool hasTracks = std::any_of(c.tracks.begin(), c.tracks.end(), [&](const model::Track& t)
        { return t.node == n; });
        if (hasTracks || static_cast<i32>(i) == selected) addNode(n, false);
    }
    for (size_t t = 0; t < c.tracks.size(); ++t)
        if (!placed[t]) addNode(c.tracks[t].node, true);

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = std::max(ImGui::GetContentRegionAvail().y, kRowH * static_cast<float>(rows.size()));
    ImGui::InvisibleButton("##sheet", ImVec2(width, height), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImGuiIO& io = ImGui::GetIO();
    const glm::vec2 mouse(io.MousePos.x, io.MousePos.y);
    const float mouseT = (mouse.x - left) / pps;
    const int mouseRow = static_cast<int>((mouse.y - origin.y) / kRowH);
    const bool add = io.KeyCtrl || io.KeyShift;

    // Keys a row shows: a track's keys, or every key time of a node's tracks.
    auto rowKeyTimes = [&](const Row& r)
    {
        std::vector<float> ts;
        if (r.kind == Row::Track)
            for (const auto& k : c.tracks[static_cast<size_t>(r.track)].keys) ts.push_back(k.time);
        else if (r.kind == Row::Node)
            for (const auto& t : c.tracks)
                if (t.node == r.node)
                    for (const auto& k : t.keys)
                        if (std::none_of(ts.begin(), ts.end(), [&](float x)
                        { return std::abs(x - k.time) < 1e-4f; })) ts.push_back(k.time);
        return ts;
    };
    auto selectNodeKeysAt = [&](const std::string& node, float t, bool addTo)
    {
        if (!addTo) keySel.clear();
        for (size_t i = 0; i < c.tracks.size(); ++i)
            if (c.tracks[i].node == node)
                for (const auto& k : c.tracks[i].keys)
                    if (std::abs(k.time - t) < 1e-4f && !isSelected(i, k.time)) keySel.push_back({i, k.time});
    };

    for (size_t ri = 0; ri < rows.size(); ++ri)
    {
        const Row& r = rows[ri];
        const float y0 = origin.y + static_cast<float>(ri) * kRowH, yc = y0 + kRowH * 0.5f;
        const bool nodeSel = r.kind != Row::Events && selected >= 0 && static_cast<size_t>(selected) < m_model.nodes.size() &&
            m_model.nodes[static_cast<size_t>(selected)].name == r.node;
        dl->AddRectFilled(ImVec2(origin.x, y0), ImVec2(origin.x + width, y0 + kRowH - 1.0f),
            r.kind == Row::Node ? (nodeSel ? IM_COL32(70, 64, 40, 255) : IM_COL32(44, 48, 56, 255)) : (ri % 2 ? IM_COL32(30, 32, 37, 255) : IM_COL32(34, 36, 42, 255)));
        std::string text;
        ImU32 col = IM_COL32(210, 210, 220, 255);
        if (r.kind == Row::Events) text = "Events", col = IM_COL32(255, 210, 120, 255);
        else if (r.kind == Row::Node) text = std::format("{} {}{}", m_collapsed.contains(r.node) ? ">" : "v", r.node, r.missing ? "  (not on model)" : "");
        else text = "    " + str(model::channelName(c.tracks[static_cast<size_t>(r.track)].channel));
        if (r.missing) col = IM_COL32(255, 140, 90, 255);
        dl->AddText(ImVec2(origin.x + 6.0f, y0 + 3.0f), col, text.c_str());
        dl->AddLine(ImVec2(left, y0), ImVec2(left, y0 + kRowH), IM_COL32(60, 60, 70, 255));
        dl->AddLine(ImVec2(left + c.length * pps, y0), ImVec2(left + c.length * pps, y0 + kRowH), IM_COL32(90, 90, 100, 255));

        if (r.kind == Row::Events)
            for (size_t e = 0; e < c.events.size(); ++e)
            {
                const float x = left + c.events[e].time * pps;
                const bool sel = static_cast<int>(e) == m_selEvent;
                dl->AddTriangleFilled(ImVec2(x - 5, y0 + 3), ImVec2(x + 5, y0 + 3), ImVec2(x, y0 + kRowH - 3), sel ? IM_COL32(255, 255, 255, 255) : IM_COL32(255, 200, 90, 255));
                dl->AddText(ImVec2(x + 6.0f, y0 + 3.0f), IM_COL32(230, 200, 140, 255), c.events[e].name.c_str());
            }
        else if (r.kind == Row::Track)
        {
            const auto& keys = c.tracks[static_cast<size_t>(r.track)].keys;
            for (size_t k = 0; k + 1 < keys.size(); ++k)
                dl->AddLine(ImVec2(left + keys[k].time * pps, yc), ImVec2(left + keys[k + 1].time * pps, yc), IM_COL32(90, 90, 100, 255), 2.0f);
            for (const auto& k : keys)
                diamond(dl, ImVec2(left + k.time * pps, yc), kKeyR, easeColor(k.ease), isSelected(static_cast<size_t>(r.track), k.time));
        }
        else
            for (float t : rowKeyTimes(r)) diamond(dl, ImVec2(left + t * pps, yc), kKeyR - 1.0f, IM_COL32(170, 170, 180, 255), false);
    }

    // ---- input ----
    auto keyAtMouse = [&](const Row& r, float& keyT)
    {
        for (float t : rowKeyTimes(r))
            if (std::abs(left + t * pps - mouse.x) <= kKeyR + 2.0f)
            {
                keyT = t;
                return true;
            }
        return false;
    };
    const bool inRows = mouseRow >= 0 && mouseRow < static_cast<int>(rows.size());
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        if (!inRows)
        {
            if (!add) keySel.clear();
        }
        else if (mouse.x < left)
        {
            const Row& r = rows[static_cast<size_t>(mouseRow)];
            if (r.kind == Row::Node && mouse.x < origin.x + 18.0f) // the v / > arrow
            {
                if (m_collapsed.contains(r.node)) m_collapsed.erase(r.node);
                else m_collapsed.insert(r.node);
            }
            if (r.kind != Row::Events) selected = m_model.findNode(r.node);
        }
        else
        {
            const Row& r = rows[static_cast<size_t>(mouseRow)];
            float keyT = 0.0f;
            if (r.kind == Row::Events)
            {
                m_selEvent = -1;
                for (size_t e = 0; e < c.events.size(); ++e)
                    if (std::abs(left + c.events[e].time * pps - mouse.x) <= 6.0f) m_selEvent = static_cast<int>(e);
                if (m_selEvent >= 0)
                {
                    m_dragEvent = true;
                    m_dragStart = c.events[static_cast<size_t>(m_selEvent)].time - mouseT;
                }
                else if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                    doc.addEvent({std::clamp(snap(mouseT), 0.0f, c.length), m_newEvent, {}});
            }
            else if (keyAtMouse(r, keyT))
            {
                const bool already = r.kind == Row::Track ? isSelected(static_cast<size_t>(r.track), keyT) : false;
                if (r.kind == Row::Track)
                {
                    if (!already || add) selectKey(static_cast<size_t>(r.track), keyT, add);
                }
                else selectNodeKeysAt(r.node, keyT, add);
                selected = m_model.findNode(r.node);
                m_dragKeys = true;
                m_dragStart = mouseT;
                m_dragApplied = 0.0f;
            }
            else
            {
                if (!add) keySel.clear();
                m_boxSelect = true;
                m_boxFrom = mouse;
                time = std::clamp(snap(mouseT), 0.0f, c.length); // clicking empty space also moves the playhead
                playing = false;
            }
        }
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && inRows && mouse.x >= left)
    {
        const Row& r = rows[static_cast<size_t>(mouseRow)];
        float keyT = 0.0f;
        if (r.kind != Row::Events && keyAtMouse(r, keyT))
        {
            if (r.kind == Row::Track && !isSelected(static_cast<size_t>(r.track), keyT)) selectKey(static_cast<size_t>(r.track), keyT, false);
            if (r.kind == Row::Node) selectNodeKeysAt(r.node, keyT, false);
            ImGui::OpenPopup("##keymenu");
        }
    }
    if (ImGui::BeginPopup("##keymenu"))
    {
        const auto refs = selectedRefs();
        ImGui::TextDisabled("%zu key(s)", refs.size());
        for (size_t i = 0; i < kEaseLabels.size(); ++i)
            if (ImGui::MenuItem(kEaseLabels[i])) doc.setEase(refs, static_cast<model::Ease>(i));
        ImGui::Separator();
        if (ImGui::MenuItem("Copy", "Ctrl+C")) m_clipboard = doc.copyKeys(refs);
        if (ImGui::MenuItem("Delete", "Del"))
        {
            doc.deleteKeys(refs);
            keySel.clear();
        }
        ImGui::EndPopup();
    }

    if (m_dragKeys && ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        float total = mouseT - m_dragStart;
        if (fps > 0.0f) total = std::round(total * fps) / fps;
        const float delta = total - m_dragApplied;
        if (std::abs(delta) > 1e-6f)
        {
            const auto refs = selectedRefs();
            doc.moveKeys(refs, delta, kKeyMove);
            for (auto& s : keySel) s.time = std::clamp(s.time + delta, 0.0f, c.length);
            m_dragApplied = total;
        }
    }
    if (m_dragEvent && ImGui::IsMouseDown(ImGuiMouseButton_Left) && m_selEvent >= 0)
    {
        model::ClipEvent e = c.events[static_cast<size_t>(m_selEvent)];
        const float t = std::clamp(snap(mouseT + m_dragStart), 0.0f, c.length);
        if (std::abs(t - e.time) > 1e-6f)
        {
            e.time = t;
            doc.setEvent(static_cast<size_t>(m_selEvent), e, kKeyEvent + 0xFFFF);
            for (size_t i = 0; i < doc.state().events.size(); ++i)
                if (doc.state().events[i] == e) m_selEvent = static_cast<int>(i);
        }
    }
    if (m_boxSelect)
    {
        dl->AddRect(iv(m_boxFrom), iv(mouse), IM_COL32(255, 255, 255, 160));
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            const glm::vec2 lo = glm::min(m_boxFrom, mouse), hi = glm::max(m_boxFrom, mouse);
            if (hi.x - lo.x > 3.0f || hi.y - lo.y > 3.0f)
                for (size_t ri = 0; ri < rows.size(); ++ri)
                {
                    const float yc = origin.y + (static_cast<float>(ri) + 0.5f) * kRowH;
                    if (yc < lo.y || yc > hi.y || rows[ri].kind == Row::Events) continue;
                    for (float t : rowKeyTimes(rows[ri]))
                    {
                        const float x = left + t * pps;
                        if (x < lo.x || x > hi.x) continue;
                        if (rows[ri].kind == Row::Track) selectKey(static_cast<size_t>(rows[ri].track), t, true);
                        else selectNodeKeysAt(rows[ri].node, t, true);
                    }
                }
            m_boxSelect = false;
        }
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && (m_dragKeys || m_dragEvent))
    {
        doc.breakMerge();
        m_dragKeys = m_dragEvent = false;
    }
}

void AnimTool::drawCurves(EditorContext&, float left, float pps)
{
    const auto& c = doc.state();
    // The track to show: the first selected key's, else the selected node's rotation (or any).
    i32 track = -1;
    if (!keySel.empty() && keySel[0].track < c.tracks.size()) track = static_cast<i32>(keySel[0].track);
    if (track < 0 && selected >= 0 && static_cast<size_t>(selected) < m_model.nodes.size())
    {
        const std::string& n = m_model.nodes[static_cast<size_t>(selected)].name;
        track = doc.findTrack(n, model::Channel::Rotation);
        if (track < 0) track = doc.findTrack(n, model::Channel::Position);
        if (track < 0) track = doc.findTrack(n, model::Channel::Scale);
    }
    if (track < 0)
    {
        ImGui::TextDisabled("Select a key or a node with tracks to see its curves.");
        return;
    }
    const auto& t = c.tracks[static_cast<size_t>(track)];
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = std::max(120.0f, ImGui::GetContentRegionAvail().y);
    ImGui::InvisibleButton("##curves", ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), IM_COL32(28, 30, 35, 255));

    // Value range over the sampled curve and the keys, fixed while a key is dragged.
    static float lo = 0.0f, hi = 1.0f;
    if (m_curveDrag < 0)
    {
        lo = 1e30f;
        hi = -1e30f;
        for (int i = 0; i <= 64; ++i)
        {
            const glm::vec3 v = shown(t.channel, model::sampleTrack(t, c.length * static_cast<float>(i) / 64.0f));
            lo = std::min({lo, v.x, v.y, v.z});
            hi = std::max({hi, v.x, v.y, v.z});
        }
        const float pad = std::max(0.1f, (hi - lo) * 0.15f);
        lo -= pad;
        hi += pad;
    }
    const float top = origin.y + 8.0f, bottom = origin.y + height - 8.0f;
    auto yOf = [&](float v)
    { return bottom - (v - lo) / (hi - lo) * (bottom - top); };
    auto vOf = [&](float y)
    { return lo + (bottom - y) / (bottom - top) * (hi - lo); };
    if (lo < 0.0f && hi > 0.0f) dl->AddLine(ImVec2(left, yOf(0.0f)), ImVec2(left + c.length * pps, yOf(0.0f)), IM_COL32(80, 80, 90, 255));
    dl->AddText(ImVec2(origin.x + 6.0f, origin.y + 4.0f), IM_COL32(210, 210, 220, 255),
        std::format("{}  {}{}", t.node, model::channelName(t.channel), t.channel == model::Channel::Rotation ? " (degrees)" : "").c_str());
    dl->AddText(ImVec2(origin.x + 6.0f, origin.y + 22.0f), IM_COL32(150, 150, 160, 255), std::format("top {:.2f}", hi).c_str());
    dl->AddText(ImVec2(origin.x + 6.0f, bottom - 14.0f), IM_COL32(150, 150, 160, 255), std::format("bottom {:.2f}", lo).c_str());
    const char* axisNames[3] = {"x", "y", "z"};
    for (int a = 0; a < 3; ++a) dl->AddText(ImVec2(origin.x + 6.0f + 14.0f * static_cast<float>(a), origin.y + 40.0f), kAxisColors[static_cast<size_t>(a)], axisNames[a]);

    for (int a = 0; a < 3; ++a)
    {
        ImVec2 prev;
        for (float x = 0.0f; x <= c.length * pps + 0.5f; x += 3.0f)
        {
            const ImVec2 p(left + x, yOf(shown(t.channel, model::sampleTrack(t, x / pps))[a]));
            if (x > 0.0f) dl->AddLine(prev, p, kAxisColors[static_cast<size_t>(a)], 1.5f);
            prev = p;
        }
    }
    const ImGuiIO& io = ImGui::GetIO();
    for (size_t k = 0; k < t.keys.size(); ++k)
    {
        const glm::vec3 v = shown(t.channel, t.keys[k].value);
        for (int a = 0; a < 3; ++a)
        {
            const ImVec2 p(left + t.keys[k].time * pps, yOf(v[a]));
            const bool sel = isSelected(static_cast<size_t>(track), t.keys[k].time);
            dl->AddCircleFilled(p, sel ? 5.0f : 4.0f, kAxisColors[static_cast<size_t>(a)]);
            if (sel) dl->AddCircle(p, 6.0f, IM_COL32_WHITE);
            if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && std::abs(io.MousePos.x - p.x) < 6.0f && std::abs(io.MousePos.y - p.y) < 6.0f)
            {
                m_curveDrag = static_cast<int>(k);
                m_curveAxis = a;
                selectKey(static_cast<size_t>(track), t.keys[k].time, io.KeyCtrl || io.KeyShift);
            }
        }
    }
    ImGui::TextDisabled("Drag a key's point up or down to change that component.");
    if (m_curveDrag >= 0 && static_cast<size_t>(m_curveDrag) < t.keys.size() && ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        const auto& k = t.keys[static_cast<size_t>(m_curveDrag)];
        glm::vec3 v = shown(t.channel, k.value);
        v[m_curveAxis] = vOf(io.MousePos.y);
        doc.setKey(t.node, t.channel, k.time, fromShown(t.channel, v), k.ease, kKeyCurve + static_cast<u64>(track));
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && m_curveDrag >= 0)
    {
        doc.breakMerge();
        m_curveDrag = m_curveAxis = -1;
    }
}

} // namespace bq::editor
