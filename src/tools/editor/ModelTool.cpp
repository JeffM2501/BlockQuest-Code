#include "ModelTool.h"

#include "EditorDraw.h"

#include "bq/core/CommandLine.h"
#include "bq/core/Log.h"
#include "gpu/Renderer.h"

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>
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

bool containsCaseInsensitive(std::string_view haystack, std::string_view needle)
{
    if (needle.empty()) return true;
    auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
        [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });
    return it != haystack.end();
}

void drawTexturePreview(ImDrawList* dl, ImVec2 origin, float size, const TileImage* img)
{
    const ImVec2 end(origin.x + size, origin.y + size);
    if (img && img->width > 0 && img->height > 0 && !img->rgba.empty())
    {
        const float half = size * 0.5f;
        const ImU32 c0 = IM_COL32(70, 72, 78, 255);
        const ImU32 c1 = IM_COL32(95, 98, 106, 255);
        dl->AddRectFilled(origin, ImVec2(origin.x + half, origin.y + half), c0);
        dl->AddRectFilled(ImVec2(origin.x + half, origin.y), ImVec2(end.x, origin.y + half), c1);
        dl->AddRectFilled(ImVec2(origin.x, origin.y + half), ImVec2(origin.x + half, end.y), c1);
        dl->AddRectFilled(ImVec2(origin.x + half, origin.y + half), end, c0);

        const float cellX = size / static_cast<float>(img->width);
        const float cellY = size / static_cast<float>(img->height);
        for (i32 y = 0; y < img->height; ++y)
        {
            for (i32 x = 0; x < img->width; ++x)
            {
                const u8* p = &img->rgba[static_cast<size_t>((y * img->width + x) * 4)];
                if (p[3] == 0) continue;
                const ImVec2 a(origin.x + static_cast<float>(x) * cellX, origin.y + static_cast<float>(y) * cellY);
                const ImVec2 b(origin.x + static_cast<float>(x + 1) * cellX, origin.y + static_cast<float>(y + 1) * cellY);
                dl->AddRectFilled(a, b, IM_COL32(p[0], p[1], p[2], p[3]));
            }
        }
    }
    dl->AddRect(origin, end, IM_COL32(255, 255, 255, 80));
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

void EditorTextures::load(const std::filesystem::path& dir, const std::filesystem::path& blocksDir)
{
    folder = dir;
    blocksFolder = blocksDir;
    images.clear();
    unsaved.clear();
    auto scan = [&](const std::filesystem::path& root, std::string_view prefix, std::string_view skipPrefix)
    {
        std::error_code ec;
        if (root.empty() || !std::filesystem::exists(root, ec)) return;
        for (const auto& e : std::filesystem::recursive_directory_iterator(root, ec))
        {
            if (!e.is_regular_file() || e.path().extension() != ".png") continue;
            std::string rel = std::filesystem::relative(e.path(), root, ec).replace_extension().generic_string();
            if (!skipPrefix.empty() && rel.starts_with(skipPrefix)) continue;
            std::string id = std::string(prefix) + rel;
            std::vector<u8> bytes;
            std::string err;
            if (!readFileBytes(e.path(), bytes)) continue;
            if (auto img = decodePng(bytes, id, &err)) images[id] = std::move(*img);
            else BQ_LOG_WARN("editor", "{}: {}", e.path().string(), err);
        }
    };
    scan(dir, "", "layers/"); // appearance layers aren't packed into ModelAtlas
    scan(blocksDir, "blocks/", "");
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
    const std::filesystem::path target = (id.starts_with("blocks/") && !blocksFolder.empty())
        ? (blocksFolder / (id.substr(7) + ".png"))
        : (folder / (id + ".png"));
    if (auto err = writeFileAtomic(target, png); !err.empty()) return err;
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
    m_wear.clear();
}

void ModelTool::applyOptions(const CommandLine& cli)
{
    if (auto name = cli.get("select"))
    {
        selected = doc.state().findNode(*name);
        selectedSocket = -1;
    }
    if (auto wear = cli.get("wear")) m_pendingWear = *wear;
}

void ModelTool::newDocument()
{
    doc.newModel();
    path.clear();
    resetSelection();
    m_showOutfit = false;
    m_outfitWear.clear();
    m_outfitDirty = true;
    m_outfitSyncPending = false;
    m_outfitPreset = 0;
    m_outfitMob = -1;
    m_showRefBody = false;
    m_refBodyValid = false;
    m_refBodyDirty = false;
    m_refSocket.clear();
}

std::string ModelTool::openFile(const std::filesystem::path& file)
{
    std::vector<u8> bytes;
    if (!readFileBytes(file, bytes)) return "can't read " + file.string();
    if (auto err = doc.open(bytes); !err.empty()) return err;
    path = file;
    resetSelection();
    m_outfitWear.clear();
    m_outfitDirty = true;
    m_outfitSyncPending = true;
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
    if (m_showRefBody && m_refBodyValid)
    {
        model::Model rb = m_refBody;
        model::computeBounds(rb);
        lo = rb.boundsMin;
        hi = rb.boundsMax;
    }
    else
    {
        model::Model m = doc.state();
        model::computeBounds(m);
        lo = m.boundsMin;
        hi = m.boundsMax;
    }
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
    evaluateEditedModel(doc.state(), mats);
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
    evaluateEditedModel(m, mats);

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
    if (!m_pendingWear.empty() && ctx.assets)
    {
        auto parseHex = [](std::string_view s) -> u32
        {
            if (!s.empty() && s.front() == '#') s.remove_prefix(1);
            if (s.size() != 6) return 0u;
            u32 v = 0;
            for (char c : s)
            {
                v <<= 4;
                if (c >= '0' && c <= '9') v |= static_cast<u32>(c - '0');
                else if (c >= 'a' && c <= 'f') v |= static_cast<u32>(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') v |= static_cast<u32>(c - 'A' + 10);
                else return 0u;
            }
            return (v << 8) | 0xFFu;
        };
        const std::string spec = std::exchange(m_pendingWear, {});
        size_t pos = 0;
        while (pos < spec.size())
        {
            const size_t comma = spec.find(',', pos);
            std::string item = spec.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
            pos = comma == std::string::npos ? spec.size() : comma + 1;
            if (item.empty()) continue;
            GearPreview gp;
            if (const auto colon = item.find(':'); colon != std::string::npos)
            {
                gp.socket = item.substr(0, colon);
                item = item.substr(colon + 1);
            }
            if (const auto hash = item.find('#'); hash != std::string::npos)
            {
                const std::string colors = item.substr(hash + 1);
                item = item.substr(0, hash);
                if (const auto slash = colors.find('/'); slash != std::string::npos)
                {
                    gp.primaryOverride = parseHex(colors.substr(0, slash));
                    gp.accentOverride = parseHex(colors.substr(slash + 1));
                }
                else
                    gp.primaryOverride = parseHex(colors);
            }
            if (!item.ends_with(".bqmodel")) item += ".bqmodel";
            std::vector<u8> bytes;
            if (readFileBytes(ctx.assets->paths.assetsRoot / "models" / item, bytes))
                if (auto r = model::readModel(bytes); r.model)
                {
                    gp.file = item;
                    gp.model = std::move(*r.model);
                    m_wear.push_back(std::move(gp));
                }
        }
    }

    if (m_outfitSyncPending && ctx.content)
    {
        syncOutfitForModel(ctx, path);
        m_outfitSyncPending = false;
    }
    if (m_showRefBody && m_refBodyDirty) loadRefBody(ctx);

    const auto& m = doc.state();
    m_draw.clear();
    std::vector<glm::mat4> mats;
    evaluateEditedModel(m, mats);
    const model::ModelAtlas* atlas = ctx.textures ? &ctx.textures->atlas : nullptr;
    if (m_showRefBody && m_refBodyValid)
        model::appendModel(m_draw, m_refBody, m_refBodyMats, glm::mat4(1.0f), m_refBody.slotColors, atlas);
    model::appendModel(m_draw, m, mats, glm::mat4(1.0f), m.slotColors, atlas);

    const model::Model& wearHost = (m_showRefBody && m_refBodyValid) ? m_refBody : m;
    const std::vector<glm::mat4>& wearHostMats = (m_showRefBody && m_refBodyValid) ? m_refBodyMats : mats;
    auto drawGear = [&](const model::Model& host, const std::vector<glm::mat4>& hostMats, const std::string& socketName, const GearPreview& gear)
    {
        auto colors = gear.model.slotColors;
        colors[static_cast<size_t>(model::MaterialSlot::Skin)] = host.slotColors[static_cast<size_t>(model::MaterialSlot::Skin)];
        if (gear.primaryOverride) colors[static_cast<size_t>(model::MaterialSlot::Primary)] = gear.primaryOverride;
        if (gear.accentOverride) colors[static_cast<size_t>(model::MaterialSlot::Accent)] = gear.accentOverride;
        if (gear.materialOverride) colors[static_cast<size_t>(model::MaterialSlot::Material)] = gear.materialOverride;
        std::vector<glm::mat4> gm;
        if (model::evaluateBound(gear.model, host, hostMats, gm))
        {
            model::appendModel(m_draw, gear.model, gm, glm::mat4(1.0f), colors, atlas);
            return;
        }
        if (const auto* s = socketName.empty() ? nullptr : host.findSocket(socketName))
        {
            model::evaluate(gear.model, nullptr, gm);
            model::appendModel(m_draw, gear.model, gm, model::socketMatrix(*s, hostMats), colors, atlas);
        }
    };
    if (m_showOutfit)
    {
        if (m_outfitDirty) rebuildOutfit(ctx);
        for (const auto& gear : m_outfitWear) drawGear(wearHost, wearHostMats, gear.socket, gear);
    }
    for (const auto& [socketName, gear] : m_gear) drawGear(m, mats, socketName, gear);
    for (const auto& gear : m_wear) drawGear(m, mats, gear.socket, gear);
    view.models = &m_draw;

    if (m_quadView)
    {
        if (!m_orthoInit) initOrthoCameras();
        const auto slots = quadSlots(ctx);
        view.subViews.reserve(4);
        for (int q = 0; q < 4; ++q)
        {
            const client::ViewCamera* src = quadCamera(ctx, q);
            if (!src || slots[q].rect.z < 1.0f || slots[q].rect.w < 1.0f) continue;
            client::ViewCamera cam = *src;
            cam.lens = {0.0f, 0.0f, 1.0f, 1.0f};
            const float aspect = slots[q].rect.z / slots[q].rect.w;
            client::SubView sv;
            sv.rect = slots[q].rect;
            sv.viewProj = cam.viewProj(aspect);
            const glm::mat4 skyProj = glm::perspectiveRH_ZO(glm::radians(cam.fovDegrees), aspect, cam.farPlane, cam.nearPlane);
            sv.skyInvViewProj = glm::inverse(skyProj * glm::lookAtRH(glm::vec3(0.0f), cam.forward(), cam.upHint));
            sv.cameraPos = cam.eye();
            view.subViews.push_back(sv);
        }
    }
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

        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();
        if (toolButton("Quad", m_quadView, "Quad viewport mode\nShow Top, Perspective, Front, and Side views"))
            toggleQuadView();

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

void ModelTool::initOrthoCameras()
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
    if (focusBounds(lo, hi))
    {
        m_orthoTop.frame(lo, hi);
        m_orthoFront.frame(lo, hi);
        m_orthoSide.frame(lo, hi);
    }
    m_orthoInit = true;
}

void ModelTool::toggleQuadView()
{
    m_quadView = !m_quadView;
    m_dragQuad = -1;
    if (m_quadView && !m_orthoInit) initOrthoCameras();
}

void ModelTool::frameCamera(client::ViewCamera& cam)
{
    glm::vec3 lo, hi;
    if (!focusBounds(lo, hi)) return;
    cam.frame(lo, hi);
    if (m_quadView)
    {
        if (!m_orthoInit) initOrthoCameras();
        m_orthoTop.frame(lo, hi);
        m_orthoFront.frame(lo, hi);
        m_orthoSide.frame(lo, hi);
    }
}

std::array<ModelTool::QuadSlot, 4> ModelTool::quadSlots(const EditorContext& ctx) const
{
    const glm::vec4 r = (ctx.viewRect.z > 1.0f && ctx.viewRect.w > 1.0f) ? ctx.viewRect : glm::vec4(0.0f, 0.0f, std::max(1.0f, ctx.view.size.x), std::max(1.0f, ctx.view.size.y));
    const float hw = std::floor(r.z * 0.5f);
    const float hh = std::floor(r.w * 0.5f);
    return {{
        {QuadKind::Top, "Top (Ortho)", {r.x, r.y, hw, hh}},
        {QuadKind::Perspective, "Perspective", {r.x + hw, r.y, r.z - hw, hh}},
        {QuadKind::Front, "Front (Ortho)", {r.x, r.y + hh, hw, r.w - hh}},
        {QuadKind::Side, "Side (Ortho)", {r.x + hw, r.y + hh, r.z - hw, r.w - hh}},
    }};
}

client::ViewCamera* ModelTool::quadCamera(EditorContext& ctx, int q)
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

int ModelTool::quadAt(const std::array<QuadSlot, 4>& slots, glm::vec2 pos) const
{
    for (int i = 0; i < 4; ++i)
    {
        const glm::vec4& r = slots[i].rect;
        if (pos.x >= r.x && pos.x < r.x + r.z && pos.y >= r.y && pos.y < r.y + r.w) return i;
    }
    return -1;
}

void ModelTool::drawQuadGrid(const EditorContext& subCtx, QuadKind kind) const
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

void ModelTool::drawViewportScene(
    EditorContext& ctx, const std::vector<glm::mat4>& mats, int gizmoId, bool& boundsActive, bool& gizmoHovered, bool& gizmoActive)
{
    const auto& m = doc.state();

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

    GizmoView gv = ctx.view;
    gv.id = gizmoId;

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
            r = ctx.gizmo->manipulate(gv, w, mode);
            if (r.changed)
            {
                const auto t = decompose(glm::inverse(mats[static_cast<size_t>(s.node)]) * w);
                model::Socket ns = s;
                if (mode == GizmoMode::Move) ns.position = t.position;
                else if (mode == GizmoMode::Rotate) ns.rotation = t.rotation;
                doc.setSocket(static_cast<size_t>(selectedSocket), ns, kKeySocket + static_cast<u64>(selectedSocket));
            }
        }
        else if (!m_quadView) ctx.gizmo->cancel();
    }
    else if (selected >= 0)
    {
        const auto& node = m.nodes[static_cast<size_t>(selected)];
        const glm::mat4 nodeMat = mats[static_cast<size_t>(selected)];
        if (pivotMode)
        {
            glm::mat4 world = nodeMat;
            r = ctx.gizmo->manipulate(gv, world, GizmoMode::Move);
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
                    r = ctx.gizmo->manipulateBounds(gv, boxWorld, kUnitBounds, &m_boundsSnapScale.x);
                    boundsActive |= r.active;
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
                else if (!m_quadView) ctx.gizmo->cancel();
            }
            else if (!m_quadView) ctx.gizmo->cancel();
        }
        else
        {
            glm::mat4 world = nodeMat;
            r = ctx.gizmo->manipulate(gv, world, mode);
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
    gizmoHovered = r.hovered;
    gizmoActive = r.active;

    // Click a shape to select it.
    if (ctx.view.mouseClicked && ctx.viewportMouse && !r.hovered && !r.active && !ImGui::GetIO().KeyAlt)
    {
        const client::Ray ray = ctx.view.camera.ray(ctx.view.mouse, ctx.view.size);
        const i32 hit = pickNode(ray.origin, ray.dir);
        selected = hit;
        selectedSocket = -1;
    }
}

void ModelTool::drawViewport(EditorContext& ctx)
{
    shortcuts(ctx);

    const ImGuiIO& io = ImGui::GetIO();
    if (!m_quadView)
    {
        // Short right-click (no orbit drag or WASD fly) in the 3D view opens the node or viewport context menu.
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
        evaluateEditedModel(m, mats);

        bool boundsActive = false, gizmoHovered = false, gizmoActive = false;
        drawViewportScene(ctx, mats, 0, boundsActive, gizmoHovered, gizmoActive);
        m_boundsDragging = boundsActive;
        return;
    }

    if (!m_orthoInit) initOrthoCameras();
    const auto slots = quadSlots(ctx);
    const int hoveredQuad = ctx.viewportMouse ? quadAt(slots, ctx.view.mouse) : -1;

    if (hoveredQuad >= 0 && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Middle) ||
                                ImGui::IsMouseClicked(ImGuiMouseButton_Right) || io.MouseWheel != 0.0f))
        m_activeQuad = hoveredQuad;

    const bool anyNavDown =
        ImGui::IsMouseDown(ImGuiMouseButton_Middle) || ImGui::IsMouseDown(ImGuiMouseButton_Right) || (ImGui::IsMouseDown(ImGuiMouseButton_Left) && io.KeyAlt);
    if (m_dragQuad < 0 && anyNavDown && hoveredQuad >= 0 && (!ctx.gizmo || !ctx.gizmo->dragging())) m_dragQuad = hoveredQuad;
    if (!anyNavDown) m_dragQuad = -1;

    // Zoom in the hovered quadrant.
    if (hoveredQuad >= 0 && io.MouseWheel != 0.0f)
        if (client::ViewCamera* cam = quadCamera(ctx, hoveredQuad)) cam->zoom(io.MouseWheel);

    // Drag navigation: perspective orbits/pans; orthographic views only pan (no rotate).
    if (m_dragQuad >= 0 && (!ctx.gizmo || !ctx.gizmo->dragging()) && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f))
    {
        if (client::ViewCamera* cam = quadCamera(ctx, m_dragQuad))
        {
            const float qh = std::max(1.0f, slots[m_dragQuad].rect.w);
            if (slots[m_dragQuad].kind == QuadKind::Perspective)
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
    if (m_dragQuad == 1 && ImGui::IsMouseDown(ImGuiMouseButton_Right) && !io.WantTextInput && ctx.camera)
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
        const int targetQ = hoveredQuad >= 0 ? hoveredQuad : m_activeQuad;
        glm::vec3 lo, hi;
        if (focusBounds(lo, hi))
            if (client::ViewCamera* cam = quadCamera(ctx, targetQ)) cam->frame(lo, hi);
    }

    // Short right-click opens the node or viewport context menu in the clicked quadrant.
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hoveredQuad >= 0 && (!ctx.gizmo || !ctx.gizmo->dragging()))
    {
        m_rmbArmed = true;
        m_rmbDownPos = {io.MousePos.x, io.MousePos.y};
        m_ctxQuad = hoveredQuad;
    }
    if (m_rmbArmed)
    {
        const glm::vec2 cur{io.MousePos.x, io.MousePos.y};
        if (glm::length(cur - m_rmbDownPos) > 4.0f || (m_ctxQuad == 1 && (ImGui::IsKeyDown(ImGuiKey_W) || ImGui::IsKeyDown(ImGuiKey_A) ||
                                                                              ImGui::IsKeyDown(ImGuiKey_S) || ImGui::IsKeyDown(ImGuiKey_D) ||
                                                                              ImGui::IsKeyDown(ImGuiKey_Q) || ImGui::IsKeyDown(ImGuiKey_E))))
            m_rmbArmed = false;
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Right))
    {
        if (m_rmbArmed && m_ctxQuad >= 0 && m_ctxQuad < 4)
        {
            if (client::ViewCamera* src = quadCamera(ctx, m_ctxQuad))
            {
                const glm::vec4& qr = slots[m_ctxQuad].rect;
                const glm::vec2 sz{std::max(1.0f, ctx.view.size.x), std::max(1.0f, ctx.view.size.y)};
                client::ViewCamera cam = *src;
                cam.lens = {(qr.x + qr.z * 0.5f) / sz.x * 2.0f - 1.0f, 1.0f - (qr.y + qr.w * 0.5f) / sz.y * 2.0f, qr.z / sz.x, qr.w / sz.y};
                const client::Ray ray = cam.ray(ctx.view.mouse, ctx.view.size);
                const i32 hit = pickNode(ray.origin, ray.dir);
                if (hit >= 0)
                {
                    selected = hit;
                    selectedSocket = -1;
                }
                m_ctxNode = hit;
                m_openViewportCtx = true;
            }
        }
        m_rmbArmed = false;
        m_ctxQuad = -1;
    }

    drawViewportToolbar(ctx);
    const auto& m = doc.state();
    if (selected >= static_cast<i32>(m.nodes.size())) selected = -1;
    if (selectedSocket >= static_cast<int>(m.sockets.size())) selectedSocket = -1;
    if (m_renamingNode >= static_cast<i32>(m.nodes.size())) m_renamingNode = -1;
    std::vector<glm::mat4> mats;
    evaluateEditedModel(m, mats);

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const glm::vec2 sz{std::max(1.0f, ctx.view.size.x), std::max(1.0f, ctx.view.size.y)};
    const float winAspect = sz.x / sz.y;
    bool anyBoundsActive = false;

    for (int q = 0; q < 4; ++q)
    {
        const glm::vec4& qr = slots[q].rect;
        if (qr.z < 2.0f || qr.w < 2.0f) continue;
        client::ViewCamera* src = quadCamera(ctx, q);
        if (!src) continue;

        client::ViewCamera cam = *src;
        cam.lens = {(qr.x + qr.z * 0.5f) / sz.x * 2.0f - 1.0f, 1.0f - (qr.y + qr.w * 0.5f) / sz.y * 2.0f, qr.z / sz.x, qr.w / sz.y};

        EditorContext subCtx = ctx;
        subCtx.camera = src;
        subCtx.viewRect = qr;
        subCtx.view.camera = cam;
        subCtx.view.viewProj = cam.viewProj(winAspect);
        subCtx.view.rect = qr;
        subCtx.view.id = q;
        subCtx.viewportMouse = ctx.viewportMouse && (q == hoveredQuad);
        subCtx.view.allowHover = subCtx.viewportMouse;
        subCtx.view.mouseDown = ImGui::IsMouseDown(ImGuiMouseButton_Left) && ((ctx.gizmo && ctx.gizmo->dragging()) || subCtx.viewportMouse);
        subCtx.view.mouseClicked = ctx.view.mouseClicked && subCtx.viewportMouse;

        dl->PushClipRect(ImVec2(qr.x, qr.y), ImVec2(qr.x + qr.z, qr.y + qr.w), true);
        drawQuadGrid(subCtx, slots[q].kind);
        bool qHovered = false, qActive = false;
        drawViewportScene(subCtx, mats, q, anyBoundsActive, qHovered, qActive);

        // Quadrant title pill.
        const ImVec2 ts = ImGui::CalcTextSize(slots[q].title);
        const ImVec2 p0(qr.x + 8.0f, qr.y + 8.0f);
        const ImVec2 p1(p0.x + ts.x + 12.0f, p0.y + ts.y + 6.0f);
        dl->AddRectFilled(p0, p1, q == m_activeQuad ? IM_COL32(36, 76, 130, 200) : IM_COL32(22, 24, 30, 185), 4.0f);
        dl->AddText(ImVec2(p0.x + 6.0f, p0.y + 3.0f), IM_COL32(235, 240, 250, 240), slots[q].title);
        dl->PopClipRect();
    }
    m_boundsDragging = anyBoundsActive;

    // Quad dividers and active quadrant border.
    const glm::vec4 full = (ctx.viewRect.z > 1.0f && ctx.viewRect.w > 1.0f) ? ctx.viewRect : glm::vec4(0.0f, 0.0f, sz.x, sz.y);
    const float sx = slots[0].rect.x + slots[0].rect.z;
    const float sy = slots[0].rect.y + slots[0].rect.w;
    dl->AddLine(ImVec2(sx, full.y), ImVec2(sx, full.y + full.w), IM_COL32(255, 255, 255, 70), 2.0f);
    dl->AddLine(ImVec2(full.x, sy), ImVec2(full.x + full.z, sy), IM_COL32(255, 255, 255, 70), 2.0f);
    const glm::vec4& ar = slots[m_activeQuad].rect;
    dl->AddRect(ImVec2(ar.x + 1.0f, ar.y + 1.0f), ImVec2(ar.x + ar.z - 1.0f, ar.y + ar.w - 1.0f), IM_COL32(80, 150, 240, 140), 0.0f, 0, 1.5f);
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
    drawOutfits(ctx);
    drawTextures(ctx);
    drawPainter(ctx);
}

bool ModelTool::drawAddPrimitiveItems(i32 parent)
{
    constexpr std::array<std::pair<const char*, model::Primitive>, 9> prims = {{{"Box", model::Primitive::Box}, {"Wedge", model::Primitive::Wedge},
        {"Cylinder", model::Primitive::Cylinder}, {"Sphere", model::Primitive::Sphere}, {"Plane", model::Primitive::Plane},
        {"3-Sided Pyramid", model::Primitive::TriPyramid}, {"4-Sided Pyramid", model::Primitive::Pyramid},
        {"Half Cylinder", model::Primitive::HalfCylinder}, {"Empty (pivot only)", model::Primitive::None}}};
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
        static constexpr const char* kPrimLabels[] = {
            "None", "Box", "Wedge", "Cylinder", "Sphere", "Plane", "3-Sided Pyramid", "4-Sided Pyramid", "Half Cylinder"};
        int prim = static_cast<int>(n.primitive);
        if (ImGui::Combo("Primitive", &prim, kPrimLabels, IM_ARRAYSIZE(kPrimLabels)))
        {
            const auto next = static_cast<model::Primitive>(prim);
            if (next == model::Primitive::Plane) n.size.y = 0.0f;
            else if (n.primitive == model::Primitive::Plane && n.size.y < 1e-4f) n.size.y = 0.25f;
            if (next == model::Primitive::TriPyramid) n.size.z = n.size.x;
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
            else if (n.primitive == model::Primitive::TriPyramid)
            {
                float radius = n.size.x * 0.5f;
                float height = n.size.y;
                if (ImGui::DragFloat("Radius", &radius, 0.005f, 0.0f, 100.0f, "%.3f"))
                {
                    n.size.x = n.size.z = radius * 2.0f;
                    changed = true;
                }
                breakWhenDone(doc);
                if (ImGui::DragFloat("Height", &height, 0.005f, 0.0f, 100.0f, "%.3f"))
                {
                    n.size.y = height;
                    changed = true;
                }
            }
            else if (ImGui::DragFloat3("Size", &n.size.x, 0.005f, 0.0f, 100.0f, "%.3f"))
                changed = true;
            breakWhenDone(doc);
            if (ImGui::DragFloat3("Offset", &n.offset.x, 0.005f, -100.0f, 100.0f, "%.3f")) changed = true;
            breakWhenDone(doc);
            ImGui::TextDisabled("Offset: the shape's centre from the pivot.");
            if (n.primitive == model::Primitive::Cylinder || n.primitive == model::Primitive::Sphere || n.primitive == model::Primitive::HalfCylinder)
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
        const char* noneLabel = isPlane && f == 3 && n.faceTexture[2].texture >= 0 ? "(same as front)" : "(none)";
        const std::string current = t.texture >= 0 && static_cast<size_t>(t.texture) < m.textures.size() ? m.textures[static_cast<size_t>(t.texture)] : noneLabel;
        const TileImage* curImg = nullptr;
        if (ctx.textures)
        {
            const std::string* previewId = nullptr;
            if (t.texture >= 0 && static_cast<size_t>(t.texture) < m.textures.size()) previewId = &m.textures[static_cast<size_t>(t.texture)];
            else if (mirrorBack && static_cast<size_t>(n.faceTexture[2].texture) < m.textures.size())
                previewId = &m.textures[static_cast<size_t>(n.faceTexture[2].texture)];
            if (previewId)
            {
                if (auto it = ctx.textures->images.find(*previewId); it != ctx.textures->images.end()) curImg = &it->second;
            }
        }

        const float btnThumb = ImGui::GetFrameHeight();
        const ImVec2 btnThumbPos = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(btnThumb, btnThumb));
        drawTexturePreview(ImGui::GetWindowDrawList(), btnThumbPos, btnThumb, curImg);
        ImGui::SameLine();
        const float btnW = std::max(60.0f, ImGui::CalcItemWidth() - btnThumb - ImGui::GetStyle().ItemSpacing.x);
        if (ImGui::Button(std::format("{}##tex_btn", current).c_str(), ImVec2(btnW, 0.0f))) ImGui::OpenPopup("##tex_picker");
        ImGui::SameLine();
        ImGui::TextUnformatted("Texture");

        if (ImGui::BeginPopup("##tex_picker"))
        {
            if (ImGui::IsWindowAppearing())
            {
                m_faceTexFilter[0] = 0;
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(280.0f);
            ImGui::InputTextWithHint("##filter", "Filter textures...", m_faceTexFilter, sizeof(m_faceTexFilter));

            struct TexEntry
            {
                std::string id;
                const TileImage* img = nullptr;
                bool isNone = false;
            };
            std::vector<TexEntry> entries;
            entries.push_back({noneLabel, nullptr, true});
            if (ctx.textures)
            {
                for (const auto& [id, img] : ctx.textures->images)
                {
                    if (containsCaseInsensitive(id, m_faceTexFilter)) entries.push_back({id, &img, false});
                }
            }

            constexpr float kRowH = 24.0f;
            constexpr float kPreview = 20.0f;
            if (ImGui::BeginListBox("##texlist", ImVec2(280.0f, 260.0f)))
            {
                ImDrawList* dl = ImGui::GetWindowDrawList();
                const ImU32 textCol = ImGui::GetColorU32(ImGuiCol_Text);
                const float textOffsetY = (kRowH - ImGui::GetTextLineHeight()) * 0.5f;
                const float previewOffsetY = (kRowH - kPreview) * 0.5f;

                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(entries.size()), kRowH);
                while (clipper.Step())
                {
                    for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
                    {
                        const auto& entry = entries[static_cast<size_t>(row)];
                        const bool isSelected = entry.isNone ? (t.texture < 0) : (t.texture >= 0 && entry.id == current);
                        ImGui::PushID(row);
                        const ImVec2 rowPos = ImGui::GetCursorScreenPos();
                        if (ImGui::Selectable("##item", isSelected, 0, ImVec2(0.0f, kRowH)))
                        {
                            if (entry.isNone) t.texture = -1;
                            else t.texture = static_cast<i16>(doc.addTexture(entry.id));
                            changed = true;
                            ImGui::CloseCurrentPopup();
                        }
                        drawTexturePreview(dl, ImVec2(rowPos.x + 2.0f, rowPos.y + previewOffsetY), kPreview, entry.img);
                        dl->AddText(ImVec2(rowPos.x + kPreview + 8.0f, rowPos.y + textOffsetY), textCol, entry.id.c_str());
                        ImGui::PopID();
                    }
                }
                ImGui::EndListBox();
            }
            ImGui::EndPopup();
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

void ModelTool::loadRefBody(const EditorContext& ctx)
{
    m_refBodyDirty = false;
    m_refBodyValid = false;
    m_refBodyMats.clear();
    if (!m_showRefBody || m_refBodyFile.empty() || !ctx.assets) return;
    std::vector<u8> bytes;
    if (!readFileBytes(ctx.assets->paths.assetsRoot / "models" / m_refBodyFile, bytes)) return;
    if (auto r = model::readModel(bytes); r.model)
    {
        m_refBody = std::move(*r.model);
        model::evaluate(m_refBody, nullptr, m_refBodyMats);
        m_refBodyValid = true;
    }
}

void ModelTool::evaluateEditedModel(const model::Model& m, std::vector<glm::mat4>& outMats) const
{
    if (m_showRefBody && m_refBodyValid)
    {
        if (model::evaluateBound(m, m_refBody, m_refBodyMats, outMats)) return;
        if (!m_refSocket.empty())
        {
            if (const auto* s = m_refBody.findSocket(m_refSocket))
            {
                model::evaluate(m, nullptr, outMats);
                const glm::mat4 sm = model::socketMatrix(*s, m_refBodyMats);
                for (auto& mat : outMats) mat = sm * mat;
                return;
            }
        }
    }
    model::evaluate(m, nullptr, outMats);
}

void ModelTool::syncOutfitForModel(const EditorContext& ctx, const std::filesystem::path& file)
{
    if (!ctx.content || ctx.content->appearance.empty()) return;
    const auto& cat = ctx.content->appearance;
    if (!m_outfitInit)
    {
        m_outfitLook = cat.defaultLook("humanoid");
        m_outfitInit = true;
    }

    // Detect if the opened file is a hair, accessory, or wearable item so we can show a body underneath.
    m_showRefBody = false;
    m_refBodyValid = false;
    m_refBodyDirty = false;
    m_refSocket.clear();
    if (ctx.assets && !file.empty())
    {
        std::error_code ec;
        const std::string rel = std::filesystem::relative(file, ctx.assets->paths.assetsRoot / "models", ec).generic_string();
        std::string relNoExt = rel;
        if (relNoExt.ends_with(".bqmodel")) relNoExt.resize(relNoExt.size() - 8);

        auto findBodyModelForKey = [&](const model::SpeciesAppearanceDef& sp, std::string_view key) -> std::string
        {
            for (const auto& bt : sp.bodyTypes)
            {
                if (bt.id == key || (sp.id + ":" + bt.id) == key) return bt.model;
                for (const auto& fk : bt.fit)
                    if (fk == key) return bt.model;
                for (const auto& tag : bt.tags)
                    if (tag == key) return bt.model;
            }
            return sp.bodyTypes.empty() ? sp.id : sp.bodyTypes.front().model;
        };

        std::string matchedBodyModel;
        std::string matchedSocket;
        for (const auto& sp : cat.allSpecies())
        {
            auto checkList = [&](const std::vector<model::LayerPartDef>& list)
            {
                for (const auto& p : list)
                {
                    if (!p.model.empty() && p.model == relNoExt)
                    {
                        if (matchedBodyModel.empty())
                        {
                            matchedBodyModel = sp.bodyTypes.empty() ? sp.id : sp.bodyTypes.front().model;
                            matchedSocket = p.socket;
                        }
                        return true;
                    }
                    for (const auto& [key, mid] : p.models)
                    {
                        if (mid == relNoExt)
                        {
                            matchedBodyModel = findBodyModelForKey(sp, key);
                            matchedSocket = p.socket;
                            return true;
                        }
                    }
                }
                return false;
            };
            for (const auto* list : {&sp.hair, &sp.facialHair, &sp.accessory, &sp.headgear, &sp.top, &sp.hands, &sp.waist, &sp.legs, &sp.feet, &sp.back,
                     &sp.mainHand, &sp.offHand})
            {
                if (checkList(*list) && !matchedBodyModel.empty()) break;
            }
            if (!matchedBodyModel.empty()) break;
        }

        if (matchedBodyModel.empty() && ctx.content)
        {
            for (const auto& pd : ctx.content->items.parts())
            {
                if (pd.model == relNoExt)
                {
                    if (!cat.allSpecies().empty())
                    {
                        const auto& sp0 = cat.allSpecies().front();
                        matchedBodyModel = sp0.bodyTypes.empty() ? sp0.id : sp0.bodyTypes.front().model;
                    }
                    matchedSocket = pd.socket;
                    break;
                }
                for (const auto& [key, mid] : pd.models)
                {
                    if (mid != relNoExt) continue;
                    for (const auto& sp : cat.allSpecies())
                    {
                        for (const auto& bt : sp.bodyTypes)
                        {
                            bool hit = (bt.id == key || (sp.id + ":" + bt.id) == key);
                            for (const auto& fk : bt.fit)
                                if (fk == key) hit = true;
                            for (const auto& tag : bt.tags)
                                if (tag == key) hit = true;
                            if (hit)
                            {
                                matchedBodyModel = bt.model;
                                break;
                            }
                        }
                        if (!matchedBodyModel.empty()) break;
                    }
                    matchedSocket = pd.socket;
                    break;
                }
                if (!matchedBodyModel.empty()) break;
            }
        }

        const bool inWearFolder = rel.starts_with("hair/") || rel.starts_with("wearables/") || rel.starts_with("parts/");
        if (!matchedBodyModel.empty() || inWearFolder)
        {
            m_showRefBody = true;
            m_refBodyDirty = true;
            m_refSocket = matchedSocket;
            if (matchedBodyModel.empty() && !cat.allSpecies().empty())
            {
                const auto& sp0 = cat.allSpecies().front();
                matchedBodyModel = sp0.bodyTypes.empty() ? sp0.id : sp0.bodyTypes.front().model;
            }
            if (!matchedBodyModel.empty()) m_refBodyFile = matchedBodyModel + ".bqmodel";
        }
    }

    const std::string stem = file.stem().string();
    std::string targetSpecies;
    std::string targetBody;
    for (const auto& sp : cat.allSpecies())
    {
        for (const auto& bt : sp.bodyTypes)
        {
            if (bt.model == stem)
            {
                targetSpecies = sp.id;
                targetBody = bt.id;
                break;
            }
        }
        if (!targetSpecies.empty()) break;
    }
    if (targetSpecies.empty() && cat.species(stem) != nullptr) targetSpecies = stem;

    if (!targetSpecies.empty())
    {
        const u32 spHash = model::hashAppearanceId(targetSpecies);
        if (m_outfitLook.species != spHash)
        {
            m_outfitLook = cat.defaultLook(targetSpecies);
            m_outfitPreset = 0;
            m_outfitMob = -1;
        }
        if (!targetBody.empty()) m_outfitLook.bodyType = model::hashAppearanceId(targetBody);
        m_outfitLook = cat.sanitize(m_outfitLook);
    }
    m_outfitDirty = true;
}

void ModelTool::rebuildOutfit(EditorContext& ctx)
{
    m_outfitWear.clear();
    m_outfitDirty = false;
    if (!m_showOutfit || !ctx.content || !ctx.assets || ctx.content->appearance.empty()) return;

    std::vector<model::ResolvedWearable> resolved;
    ctx.content->appearance.resolveWearables(m_outfitLook, 0u, resolved);
    for (const auto& w : resolved)
    {
        if (w.modelId.empty()) continue;
        auto it = m_wearCache.find(w.modelId);
        if (it == m_wearCache.end())
        {
            std::vector<u8> bytes;
            const auto fullPath = ctx.assets->paths.assetsRoot / "models" / (w.modelId + ".bqmodel");
            if (!readFileBytes(fullPath, bytes)) continue;
            auto r = model::readModel(bytes);
            if (!r.model) continue;
            it = m_wearCache.emplace(w.modelId, std::move(*r.model)).first;
        }
        GearPreview gp;
        gp.file = w.modelId + ".bqmodel";
        gp.model = it->second;
        gp.socket = w.socket;
        gp.primaryOverride = w.primaryColor;
        gp.accentOverride = w.accentColor;
        gp.materialOverride = w.materialColor;
        m_outfitWear.push_back(std::move(gp));
    }
}

void ModelTool::drawOutfits(EditorContext& ctx)
{
    if (ImGui::Begin("Outfits"))
    {
        if (!ctx.content || ctx.content->appearance.empty())
        {
            ImGui::TextDisabled("Appearance catalog not loaded.");
            ImGui::End();
            return;
        }
        const auto& cat = ctx.content->appearance;
        if (!m_outfitInit)
        {
            m_outfitLook = cat.defaultLook("humanoid");
            m_outfitInit = true;
        }
        if (m_outfitSyncPending)
        {
            syncOutfitForModel(ctx, path);
            m_outfitSyncPending = false;
        }

        ImGui::SeparatorText("Reference body (underneath)");
        if (ImGui::Checkbox("Show reference body", &m_showRefBody)) m_refBodyDirty = true;
        if (m_showRefBody)
        {
            if (m_refBodyDirty) loadRefBody(ctx);
            if (ImGui::BeginCombo("Body model", m_refBodyFile.empty() ? "(none)" : m_refBodyFile.c_str()))
            {
                for (const auto& f : modelFiles(ctx))
                {
                    if (f.find('/') != std::string::npos) continue;
                    if (ImGui::Selectable(f.c_str(), f == m_refBodyFile))
                    {
                        m_refBodyFile = f;
                        m_refBodyDirty = true;
                    }
                }
                ImGui::EndCombo();
            }
            std::vector<glm::mat4> tmpMats;
            const bool isBound = m_refBodyValid && model::evaluateBound(doc.state(), m_refBody, m_refBodyMats, tmpMats);
            if (isBound)
            {
                ImGui::TextDisabled("Attached to matching body bones.");
            }
            else if (m_refBodyValid)
            {
                if (ImGui::BeginCombo("Attach socket", m_refSocket.empty() ? "(none / origin)" : m_refSocket.c_str()))
                {
                    if (ImGui::Selectable("(none / origin)", m_refSocket.empty())) m_refSocket.clear();
                    for (const auto& s : m_refBody.sockets)
                        if (ImGui::Selectable(s.name.c_str(), s.name == m_refSocket)) m_refSocket = s.name;
                    ImGui::EndCombo();
                }
            }
        }

        ImGui::SeparatorText("Wear on body");
        if (ImGui::Checkbox("Show outfit", &m_showOutfit)) m_outfitDirty = true;
        ImGui::SameLine();
        if (ImGui::SmallButton("Clear"))
        {
            const u32 sp = m_outfitLook.species;
            const u32 bt = m_outfitLook.bodyType;
            m_outfitLook = {};
            m_outfitLook.species = sp;
            m_outfitLook.bodyType = bt;
            m_outfitLook = cat.sanitize(m_outfitLook);
            m_outfitPreset = 0;
            m_outfitMob = -1;
            m_showOutfit = false;
            m_outfitDirty = true;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Randomize"))
        {
            ++m_outfitSeed;
            const auto& creatures = ctx.content->combat.creatures();
            if (m_outfitMob >= 0 && static_cast<size_t>(m_outfitMob) < creatures.size() && !creatures[static_cast<size_t>(m_outfitMob)].appearance.empty())
                m_outfitLook = cat.resolveRule(creatures[static_cast<size_t>(m_outfitMob)].appearance, m_outfitSeed);
            else if (const auto* sp = cat.speciesByHash(m_outfitLook.species))
                m_outfitLook = cat.randomLook(sp->id, m_outfitSeed);
            m_showOutfit = true;
            m_outfitDirty = true;
        }
        ImGui::TextDisabled("Preview-only overlay; editing still modifies the base model.");

        struct OutfitPreset
        {
            const char* name;
            const char* species;
            const char* hair;
            const char* facialHair;
            const char* accessory;
            const char* headgear;
            const char* top;
            const char* hands;
            const char* waist;
            const char* legs;
            const char* feet;
            const char* back;
            const char* mainHand;
            const char* offHand;
            u32 primary = 0;
            u32 secondary = 0;
            u32 accent = 0;
        };
        static constexpr OutfitPreset kPresets[] = {
            {"Custom / None", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr},
            {"Townsfolk / Villager", "humanoid", "tousled", "none", "none", "none", "tunic_laced", "none", "belt_leather_pouch", "trousers_adventurer", "boots_simple", "none", "none", "none", 0x5B7A9EFFu, 0x6A503EFFu, 0xC8A252FFu},
            {"Farmer", "humanoid", "ponytail", "none", "none", "hat_straw", "overalls_farmer", "work_gloves", "none", "trousers_adventurer", "boots_buckled_brown", "none", "prop_hoe", "none", 0x4E6888FFu, 0x8A6644FFu, 0xA84A3AFFu},
            {"Trader", "humanoid", "scholar", "goatee", "none", "hat_trader", "vest_quilted", "fingerless_gloves", "belt_leather_pouch", "trousers_adventurer", "boots_buckled_brown", "pack_trader", "none", "none", 0x7A4C36FFu, 0x4E3E30FFu, 0xD4AE48FFu},
            {"Town Guard", "humanoid", "spiky", "none", "none", "helm_guard", "armor_guard", "gauntlets_plate", "tabard_guard", "legs_chainmail", "boots_plate", "none", "prop_sword", "prop_shield", 0x3E6AA8FFu, 0x7E848EFFu, 0xD4AE48FFu},
            {"Ranger / Archer", "humanoid", "side_braid", "none", "none", "hood_cloth", "tunic_ranger", "fingerless_gloves", "belt_leather_pouch", "trousers_adventurer", "boots_buckled_brown", "quiver_arrows", "none", "prop_bow", 0x2F5E3EFFu, 0x5A402EFFu, 0x8E6C42FFu},
            {"Mage / Scholar", "humanoid", "scholar", "elder_beard", "none", "none", "robe_keeper", "wraps_and_gloves", "belt_sash", "trousers_adventurer", "boots_simple", "none", "prop_staff", "none", 0x445896FFu, 0x2C3454FFu, 0xD8B458FFu},
            {"Healer / Cleric", "humanoid", "bob", "none", "none", "none", "robe_keeper", "wraps_and_gloves", "stole_liturgical", "trousers_adventurer", "boots_simple", "none", "prop_staff", "none", 0xD8D2C2FFu, 0x7A684CFFu, 0xD4AE48FFu},
            {"Bandit", "humanoid", "mohawk", "stubble", "outlaw_mask_3d", "hood_cloth", "tunic_ranger", "bracer_and_gloves", "belt_leather_pouch", "trousers_adventurer", "boots_cuffed_grey", "none", "prop_sword", "none", 0x683E2EFFu, 0x362C26FFu, 0xA83C32FFu},
            {"Skeleton Raider", "skeleton", "none", "none", "none", "helm_guard", "armor_skeleton_raider", "bracer_skeleton", "belt_skeleton_skull", "legs_chainmail", "boots_skeleton", "none", "prop_battleaxe_iron", "prop_shield", 0x5E626AFFu, 0x48443EFFu, 0x8C3A32FFu},
            {"Skeleton Warden", "skeleton", "none", "none", "none", "crown_warden", "armor_warden", "gauntlets_plate", "stole_liturgical", "legs_chainmail", "boots_plate", "none", "prop_warhammer_iron", "none", 0x4A586EFFu, 0x383E4AFFu, 0x7AA8C8FFu},
        };

        auto applyHash = [](const char* id) -> u32
        { return (id && id[0] && std::string_view(id) != "none") ? model::hashAppearanceId(id) : 0u; };

        if (ImGui::BeginCombo("Configuration", kPresets[m_outfitPreset].name))
        {
            for (int i = 0; i < static_cast<int>(std::size(kPresets)); ++i)
            {
                if (ImGui::Selectable(kPresets[i].name, m_outfitPreset == i))
                {
                    m_outfitPreset = i;
                    m_outfitMob = -1;
                    if (i == 0)
                    {
                        m_showOutfit = false;
                        m_outfitDirty = true;
                    }
                    else
                    {
                        const auto& p = kPresets[i];
                        const u32 targetSp = model::hashAppearanceId(p.species);
                        if (m_outfitLook.species != targetSp)
                        {
                            m_outfitLook = cat.defaultLook(p.species);
                        }
                        m_outfitLook.hair = applyHash(p.hair);
                        m_outfitLook.facialHair = applyHash(p.facialHair);
                        m_outfitLook.accessory = applyHash(p.accessory);
                        m_outfitLook.accessory2 = 0;
                        m_outfitLook.headgear = applyHash(p.headgear);
                        m_outfitLook.top = applyHash(p.top);
                        m_outfitLook.hands = applyHash(p.hands);
                        m_outfitLook.waist = applyHash(p.waist);
                        m_outfitLook.legs = applyHash(p.legs);
                        m_outfitLook.feet = applyHash(p.feet);
                        m_outfitLook.back = applyHash(p.back);
                        m_outfitLook.mainHand = applyHash(p.mainHand);
                        m_outfitLook.offHand = applyHash(p.offHand);
                        if (p.primary) m_outfitLook.primaryColor = p.primary;
                        if (p.secondary) m_outfitLook.secondaryColor = p.secondary;
                        if (p.accent) m_outfitLook.accentColor = p.accent;
                        m_outfitLook = cat.sanitize(m_outfitLook);
                        m_showOutfit = true;
                        m_outfitDirty = true;
                    }
                }
            }
            ImGui::EndCombo();
        }

        // Mob / Creature appearance presets from creatures.json
        const auto& creatures = ctx.content->combat.creatures();
        const char* mobLabel = "(none)";
        if (m_outfitMob >= 0 && static_cast<size_t>(m_outfitMob) < creatures.size()) mobLabel = creatures[static_cast<size_t>(m_outfitMob)].name.c_str();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 52.0f);
        if (ImGui::BeginCombo("##mob_preset", mobLabel))
        {
            if (ImGui::Selectable("(none)", m_outfitMob < 0)) m_outfitMob = -1;
            for (size_t i = 0; i < creatures.size(); ++i)
            {
                if (creatures[i].appearance.empty()) continue;
                const std::string label = std::format("{} ({})", creatures[i].name, creatures[i].id);
                if (ImGui::Selectable(label.c_str(), m_outfitMob == static_cast<int>(i)))
                {
                    m_outfitMob = static_cast<int>(i);
                    m_outfitPreset = 0;
                    m_outfitLook = cat.resolveRule(creatures[i].appearance, m_outfitSeed);
                    m_showOutfit = true;
                    m_outfitDirty = true;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(m_outfitMob < 0);
        if (ImGui::Button("Roll"))
        {
            ++m_outfitSeed;
            m_outfitLook = cat.resolveRule(creatures[static_cast<size_t>(m_outfitMob)].appearance, m_outfitSeed);
            m_showOutfit = true;
            m_outfitDirty = true;
        }
        ImGui::EndDisabled();

        const model::SpeciesAppearanceDef* sp = cat.speciesByHash(m_outfitLook.species);
        if (ImGui::BeginCombo("Species", sp ? sp->id.c_str() : "(none)"))
        {
            for (const auto& s : cat.allSpecies())
                if (ImGui::Selectable(s.id.c_str(), sp == &s))
                {
                    m_outfitLook = cat.defaultLook(s.id);
                    m_outfitPreset = 0;
                    m_outfitMob = -1;
                    m_outfitDirty = true;
                }
            ImGui::EndCombo();
        }
        sp = cat.speciesByHash(m_outfitLook.species);
        if (sp && !sp->bodyTypes.empty())
        {
            const char* btName = sp->bodyTypes.front().displayName.c_str();
            for (const auto& bt : sp->bodyTypes)
                if (bt.hash == m_outfitLook.bodyType) btName = bt.displayName.c_str();
            if (ImGui::BeginCombo("Body variant", btName))
            {
                for (const auto& bt : sp->bodyTypes)
                    if (ImGui::Selectable(bt.displayName.c_str(), bt.hash == m_outfitLook.bodyType))
                    {
                        m_outfitLook.bodyType = bt.hash;
                        m_outfitLook = cat.sanitize(m_outfitLook);
                        m_showOutfit = true;
                        m_outfitDirty = true;
                    }
                ImGui::EndCombo();
            }
        }

        if (sp && ImGui::CollapsingHeader("Equipment & hair slots", ImGuiTreeNodeFlags_DefaultOpen))
        {
            const model::BodyTypeDef* curBt = cat.resolveBodyType(m_outfitLook);
            auto partCombo = [&](const char* label, const std::vector<model::LayerPartDef>& list, u32& field)
            {
                bool has3d = false;
                const char* curName = "(none)";
                for (const auto& p : list)
                {
                    if (!p.compatibleWith(curBt)) continue;
                    if (p.hasAnyModel()) has3d = true;
                    if (p.hash == field && p.hasAnyModel()) curName = p.displayName.c_str();
                }
                if (!has3d) return;
                if (ImGui::BeginCombo(label, curName))
                {
                    if (ImGui::Selectable("(none)", field == 0))
                    {
                        field = 0;
                        m_outfitPreset = 0;
                        m_outfitMob = -1;
                        m_outfitDirty = true;
                    }
                    for (const auto& p : list)
                    {
                        if (!p.hasAnyModel() || !p.compatibleWith(curBt)) continue;
                        if (ImGui::Selectable(p.displayName.c_str(), p.hash == field))
                        {
                            field = p.hash;
                            m_outfitPreset = 0;
                            m_outfitMob = -1;
                            m_showOutfit = true;
                            m_outfitDirty = true;
                        }
                    }
                    ImGui::EndCombo();
                }
            };
            partCombo("Hair", sp->hair, m_outfitLook.hair);
            partCombo("Facial hair", sp->facialHair, m_outfitLook.facialHair);
            partCombo("Accessory", sp->accessory, m_outfitLook.accessory);
            partCombo("Accessory 2", sp->accessory, m_outfitLook.accessory2);
            partCombo("Headgear", sp->headgear, m_outfitLook.headgear);
            partCombo("Top / Armor", sp->top, m_outfitLook.top);
            partCombo("Hands", sp->hands, m_outfitLook.hands);
            partCombo("Waist", sp->waist, m_outfitLook.waist);
            partCombo("Legs", sp->legs, m_outfitLook.legs);
            partCombo("Feet", sp->feet, m_outfitLook.feet);
            partCombo("Back", sp->back, m_outfitLook.back);
            partCombo("Main hand", sp->mainHand, m_outfitLook.mainHand);
            partCombo("Off hand", sp->offHand, m_outfitLook.offHand);
        }

        if (ImGui::CollapsingHeader("Outfit colours"))
        {
            if (colorEdit("Hair", m_outfitLook.hairColor)) m_outfitDirty = true;
            if (colorEdit("Primary", m_outfitLook.primaryColor)) m_outfitDirty = true;
            if (colorEdit("Secondary", m_outfitLook.secondaryColor)) m_outfitDirty = true;
            if (colorEdit("Accent", m_outfitLook.accentColor)) m_outfitDirty = true;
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
        ImGui::TextDisabled("assets/textures/models (16/32 px) + blocks (64 px); alpha < 50%% cuts out.");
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
            tex.load(tex.folder, tex.blocksFolder);
            m_paintUndo.clear();
            ctx.status(std::format("Reloaded {} model & block textures", tex.images.size()));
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
            const std::string rel = m_paintId.starts_with("blocks/") ? ("textures/" + m_paintId + ".png") : ("textures/models/" + m_paintId + ".png");
            ctx.status(err.empty() ? "Saved " + rel : err);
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
