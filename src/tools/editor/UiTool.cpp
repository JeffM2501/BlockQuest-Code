#include "UiTool.h"

#include "EditorDraw.h"

#include "bq/core/Log.h"
#include "bq/edit/VfxDocument.h"
#include "gpu/Renderer.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <functional>
#include <numeric>
#include <sstream>

namespace bq::editor
{

using edit::NodePath;
using edit::UiJson;

namespace
{

struct Resolution
{
    const char* name;
    float w, h;
};
constexpr Resolution kResolutions[] = {{"1280 x 720", 1280, 720}, {"1600 x 900", 1600, 900}, {"1920 x 1080", 1920, 1080}, {"2560 x 1440", 2560, 1440},
    {"3840 x 2160", 3840, 2160}};
constexpr float kScales[] = {0.0f, 1.0f, 1.25f, 1.5f, 1.75f, 2.0f};

const char* const kTypes[] = {"panel", "window", "label", "image", "icon", "button", "slot", "bar", "list", "input", "checkbox", "spacer", "slider"};
const char* const kAnchors[] = {"top_left", "top", "top_right", "left", "center", "right", "bottom_left", "bottom", "bottom_right"};
constexpr u64 kDragKey = 0xD7A6000000000001ull;
const std::string kSampleTag = "editor-sample"; // Node::userText of nodes grafted from the sample data

// ---- small helpers -----------------------------------------------------------------------------

int resizeCallback(ImGuiInputTextCallbackData* d)
{
    if (d->EventFlag == ImGuiInputTextFlags_CallbackResize)
    {
        auto* s = static_cast<std::string*>(d->UserData);
        s->resize(static_cast<size_t>(d->BufTextLen));
        d->Buf = s->data();
    }
    return 0;
}

bool inputString(const char* label, std::string& s, ImGuiInputTextFlags flags = 0)
{
    return ImGui::InputText(label, s.data(), s.capacity() + 1, flags | ImGuiInputTextFlags_CallbackResize, resizeCallback, &s);
}

bool inputMultiline(const char* label, std::string& s, float lines)
{
    return ImGui::InputTextMultiline(label, s.data(), s.capacity() + 1, ImVec2(-1.0f, ImGui::GetTextLineHeight() * lines),
        ImGuiInputTextFlags_CallbackResize, resizeCallback, &s);
}

std::string str(const UiJson* j, std::string fallback = {}) { return j && j->is_string() ? j->get<std::string>() : fallback; }
double num(const UiJson* j, double fallback) { return j && j->is_number() ? j->get<double>() : fallback; }
const UiJson* key(const UiJson* obj, const std::string& k)
{
    if (!obj || !obj->is_object()) return nullptr;
    auto it = obj->find(k);
    return it == obj->end() ? nullptr : &*it;
}

// Whole numbers are stored as integers ("offset": [0, 12], not [0.0, 12.0]).
UiJson number(double v)
{
    const double r = std::round(v);
    if (std::abs(v - r) < 1e-4 && std::abs(r) < 1e9) return static_cast<i64>(r);
    return std::round(v * 1000.0) / 1000.0;
}

glm::vec2 vec2Of(const UiJson* j, glm::vec2 fallback)
{
    if (j && j->is_array() && j->size() == 2 && (*j)[0].is_number() && (*j)[1].is_number()) return {(*j)[0].get<float>(), (*j)[1].get<float>()};
    if (j && j->is_number()) return {j->get<float>(), j->get<float>()};
    return fallback;
}

std::string hexOf(u32 c)
{
    return (c & 0xFF) == 0xFF ? std::format("#{:06X}", c >> 8) : std::format("#{:08X}", c);
}

ImVec4 rgbaVec(u32 c)
{
    return {static_cast<float>((c >> 24) & 0xFF) / 255.0f, static_cast<float>((c >> 16) & 0xFF) / 255.0f, static_cast<float>((c >> 8) & 0xFF) / 255.0f,
        static_cast<float>(c & 0xFF) / 255.0f};
}

u32 vecRgba(const float c[4])
{
    auto ch = [](float v) { return static_cast<u32>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return (ch(c[0]) << 24) | (ch(c[1]) << 16) | (ch(c[2]) << 8) | ch(c[3]);
}

std::vector<std::string> keysOf(const UiJson* obj)
{
    std::vector<std::string> out;
    if (obj && obj->is_object())
        for (const auto& [k, v] : obj->items()) out.push_back(k);
    return out;
}

// Files under assets/<sub> with an extension, as the theme names them ("fonts/x.ttf").
std::vector<std::string> assetFiles(const std::filesystem::path& assetsRoot, const std::string& sub, std::initializer_list<const char*> exts)
{
    std::vector<std::string> out;
    std::error_code ec;
    for (auto it = std::filesystem::directory_iterator(assetsRoot / sub, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec))
    {
        const std::string ext = it->path().extension().string();
        for (const char* e : exts)
            if (ext == e) out.push_back(sub + "/" + it->path().filename().string());
    }
    std::sort(out.begin(), out.end());
    return out;
}

ui::Node* deepestAt(ui::Node& n, glm::vec2 p)
{
    if (!n.visible || !n.rect.contains(p)) return nullptr;
    for (auto it = n.children.rbegin(); it != n.children.rend(); ++it)
        if (ui::Node* hit = deepestAt(**it, p)) return hit;
    return &n;
}

std::string pathText(const NodePath& p)
{
    std::string s = "root";
    for (int i : p) s += "/" + std::to_string(i);
    return s;
}

UiJson newNode(const std::string& type)
{
    UiJson n = UiJson::object();
    n["type"] = type;
    if (type == "label") n["text"] = "Label";
    else if (type == "button")
    {
        n["style"] = "button";
        n["text"] = "Button";
    }
    else if (type == "panel")
    {
        n["stack"] = "column";
        n["spacing"] = 6;
    }
    else if (type == "window")
    {
        n["style"] = "window";
        n["anchor"] = "center";
        UiJson body = UiJson::object();
        body["type"] = "panel";
        body["stack"] = "column";
        body["spacing"] = 8;
        UiJson title = UiJson::object();
        title["type"] = "label";
        title["style"] = "title";
        title["text"] = "Window";
        body["children"] = UiJson::array({title});
        n["children"] = UiJson::array({body});
    }
    else if (type == "image")
    {
        n["image"] = "panel";
        n["size"] = UiJson::array({64, 64});
    }
    else if (type == "icon") n["icon"] = "bag";
    else if (type == "slot")
    {
        n["style"] = "slot";
        n["size"] = UiJson::array({44, 44});
    }
    else if (type == "bar")
    {
        n["style"] = "bar";
        n["size"] = UiJson::array({200, 14});
        n["value"] = 0.6;
    }
    else if (type == "list")
    {
        n["stack"] = "column";
        n["size"] = UiJson::array({240, 160});
    }
    else if (type == "input")
    {
        n["style"] = "input";
        n["size"] = UiJson::array({200, 0});
        n["text"] = "Type here";
    }
    else if (type == "checkbox") n["text"] = "Option";
    else if (type == "spacer") n["fill"] = "w";
    else if (type == "slider") n["value"] = 0.5;
    return n;
}

bool isContainer(const std::string& type) { return type == "panel" || type == "window" || type == "list" || type == "button" || type == "slot"; }

// ---- fields bound to one JSON object -----------------------------------------------------------
// Each draws one row: the widget, its label, and an x that removes the key (back to the default)
// when it is set. `set` writes a value (null removes it); `mergeKey` makes a drag one undo step.

struct Fields
{
    std::function<const UiJson*()> object;
    std::function<void(const std::string&, const UiJson&, u64)> set;
    u64 salt = 0;
    const UiJson* themeColors = nullptr;

    const UiJson* get(const std::string& k) const { return key(object(), k); }
    u64 mergeKey(const char* id) const { return (static_cast<u64>(ImGui::GetID(id)) << 20) ^ salt ^ 0x5A5A5A5A5A5Aull; }

    // The x after a field that is set: back to the default.
    void reset(const std::string& k) const
    {
        if (!get(k)) return;
        ImGui::SameLine();
        ImGui::PushID(k.c_str());
        if (ImGui::SmallButton("x")) set(k, nullptr, 0);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove \"%s\" (use the default)", k.c_str());
        ImGui::PopID();
    }
    void tip(const char* text) const
    {
        if (text && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", text);
    }

    void text(const std::string& k, const char* label, const char* help = nullptr) const
    {
        std::string v = str(get(k));
        if (inputString(label, v)) set(k, v.empty() ? UiJson() : UiJson(v), mergeKey(label));
        tip(help);
        reset(k);
    }
    void multiline(const std::string& k, const char* label) const
    {
        std::string v = str(get(k));
        ImGui::TextUnformatted(label);
        reset(k);
        if (inputMultiline((std::string("##") + label).c_str(), v, 3.0f)) set(k, v.empty() ? UiJson() : UiJson(v), mergeKey(label));
    }
    void boolean(const std::string& k, const char* label, bool fallback, const char* help = nullptr) const
    {
        const UiJson* j = get(k);
        bool v = j && j->is_boolean() ? j->get<bool>() : fallback;
        if (ImGui::Checkbox(label, &v)) set(k, v == fallback ? UiJson() : UiJson(v), 0);
        tip(help);
        reset(k);
    }
    void real(const std::string& k, const char* label, double fallback, float speed, float lo, float hi, const char* fmt = "%.2f") const
    {
        float v = static_cast<float>(num(get(k), fallback));
        if (ImGui::DragFloat(label, &v, speed, lo, hi, fmt)) set(k, number(v), mergeKey(label));
        reset(k);
    }
    void integer(const std::string& k, const char* label, int fallback, int lo, int hi) const
    {
        int v = static_cast<int>(num(get(k), fallback));
        if (ImGui::DragInt(label, &v, 0.25f, lo, hi)) set(k, v, mergeKey(label));
        reset(k);
    }
    void pair(const std::string& k, const char* label, const char* help = nullptr) const
    {
        const glm::vec2 v = vec2Of(get(k), {0.0f, 0.0f});
        float f[2] = {v.x, v.y};
        if (ImGui::DragFloat2(label, f, 0.5f, -10000.0f, 10000.0f, "%.0f")) set(k, UiJson::array({number(std::round(f[0])), number(std::round(f[1]))}), mergeKey(label));
        tip(help);
        reset(k);
    }
    void choice(const std::string& k, const char* label, const std::vector<std::string>& options, const char* unsetLabel, const char* help = nullptr) const
    {
        const UiJson* j = get(k);
        const std::string cur = str(j);
        const std::string preview = j ? (cur.empty() ? std::string("(none)") : cur) : std::string(unsetLabel);
        if (ImGui::BeginCombo(label, preview.c_str(), ImGuiComboFlags_HeightLarge))
        {
            if (ImGui::Selectable(unsetLabel, !j)) set(k, nullptr, 0);
            for (const auto& o : options)
                if (ImGui::Selectable(o.empty() ? "(none)" : o.c_str(), j && cur == o)) set(k, o, 0);
            ImGui::EndCombo();
        }
        tip(help);
        reset(k);
    }
    // Anchor / pivot: a named point or [x, y] fractions.
    void anchor(const std::string& k, const char* label, const char* unsetLabel, const char* help) const
    {
        const UiJson* j = get(k);
        const bool custom = j && j->is_array();
        const std::string preview = !j ? unsetLabel : custom ? "custom [x, y]" : str(j);
        if (ImGui::BeginCombo(label, preview.c_str()))
        {
            if (ImGui::Selectable(unsetLabel, !j)) set(k, nullptr, 0);
            for (const char* a : kAnchors)
                if (ImGui::Selectable(a, j && j->is_string() && str(j) == a)) set(k, a, 0);
            if (ImGui::Selectable("custom [x, y]", custom) && !custom) set(k, UiJson::array({0.5, 0.5}), 0);
            ImGui::EndCombo();
        }
        tip(help);
        reset(k);
        if (custom)
        {
            const glm::vec2 v = vec2Of(j, {0.5f, 0.5f});
            float f[2] = {v.x, v.y};
            ImGui::Indent();
            if (ImGui::DragFloat2((std::string("##") + label + "xy").c_str(), f, 0.005f, 0.0f, 1.0f, "%.3f"))
                set(k, UiJson::array({number(f[0]), number(f[1])}), mergeKey(label));
            ImGui::Unindent();
        }
    }
    // Padding: a number, [x, y] or [l, t, r, b]; edited as four numbers, stored in the short form.
    void insets(const std::string& k, const char* label, const char* help) const
    {
        const UiJson* j = get(k);
        int v[4] = {0, 0, 0, 0};
        if (j && j->is_number()) v[0] = v[1] = v[2] = v[3] = j->get<int>();
        else if (j && j->is_array() && j->size() == 2) v[0] = v[2] = (*j)[0].get<int>(), v[1] = v[3] = (*j)[1].get<int>();
        else if (j && j->is_array() && j->size() == 4)
            for (int i = 0; i < 4; ++i) v[i] = (*j)[static_cast<size_t>(i)].get<int>();
        bool on = j != nullptr;
        if (ImGui::Checkbox((std::string("##on") + label).c_str(), &on)) set(k, on ? UiJson(0) : UiJson(), 0);
        ImGui::SameLine();
        ImGui::BeginDisabled(!on);
        if (ImGui::DragInt4(label, v, 0.25f, 0, 200))
        {
            UiJson out = v[0] == v[1] && v[1] == v[2] && v[2] == v[3] ? UiJson(v[0])
                : v[0] == v[2] && v[1] == v[3]                       ? UiJson::array({v[0], v[1]})
                                                                     : UiJson::array({v[0], v[1], v[2], v[3]});
            set(k, out, mergeKey(label));
        }
        ImGui::EndDisabled();
        tip(help);
    }
    // A colour: a theme colour's name or #RRGGBB(AA).
    void color(const std::string& k, const char* label, const char* unsetLabel) const
    {
        const UiJson* j = get(k);
        const std::string cur = str(j);
        u32 c = 0xFFFFFFFF;
        if (const UiJson* named = key(themeColors, cur)) c = ui::parseColor(str(named));
        else if (j) c = ui::parseColor(cur);
        ImGui::PushID(label);
        float f[4];
        const ImVec4 cv = rgbaVec(c);
        f[0] = cv.x, f[1] = cv.y, f[2] = cv.z, f[3] = cv.w;
        if (ImGui::ColorEdit4("##pick", f, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf))
            set(k, hexOf(vecRgba(f)), mergeKey(label));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x);
        const std::string preview = j ? cur : std::string(unsetLabel);
        if (ImGui::BeginCombo(label, preview.c_str(), ImGuiComboFlags_HeightLarge))
        {
            if (ImGui::Selectable(unsetLabel, !j)) set(k, nullptr, 0);
            if (themeColors && themeColors->is_object())
                for (const auto& [name, val] : themeColors->items())
                {
                    ImGui::ColorButton(("##sw" + name).c_str(), rgbaVec(ui::parseColor(str(&val))), ImGuiColorEditFlags_NoTooltip,
                        ImVec2(ImGui::GetTextLineHeight(), ImGui::GetTextLineHeight()));
                    ImGui::SameLine();
                    if (ImGui::Selectable(name.c_str(), cur == name)) set(k, name, 0);
                }
            ImGui::EndCombo();
        }
        ImGui::PopID();
        reset(k);
    }
};

} // namespace

// ---- files -------------------------------------------------------------------------------------

UiTool::UiTool(vfs::AssetSystem& assets) : m_assets(&assets), m_dir(assets.paths.assetsRoot / "ui")
{
    if (auto err = loadFolder(m_dir); !err.empty()) BQ_LOG_WARN("editor", "UI tab: {}", err);
    loadSamples();
}

std::string UiTool::loadFolder(const std::filesystem::path& dir)
{
    auto readText = [](const std::filesystem::path& p, std::string& out)
    {
        std::vector<u8> bytes;
        if (!readFileBytes(p, bytes)) return false;
        out.assign(bytes.begin(), bytes.end());
        return true;
    };
    std::string theme;
    if (!readText(dir / "theme.json", theme)) return "can't read " + (dir / "theme.json").generic_string();
    std::map<std::string, std::string> screens;
    std::error_code ec;
    for (auto it = std::filesystem::directory_iterator(dir / "screens", ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec))
        if (it->path().extension() == ".json")
        {
            std::string text;
            if (readText(it->path(), text)) screens[it->path().stem().string()] = std::move(text);
        }
    std::string err;
    if (!doc.load(theme, screens, &err)) return err;
    m_dir = dir;
    path = dir / "theme.json";
    if (!doc.screen(screenFile)) screenFile = doc.screen("hud") ? "hud" : (doc.state().screens.empty() ? "" : doc.state().screens.begin()->first);
    m_hasSel = false;
    m_sel.clear();
    m_builtRev = ~0ull;
    m_builtTheme.clear();
    m_builtScreens.clear();
    m_builtFor.clear();
    return {};
}

void UiTool::newDocument()
{
    if (auto err = loadFolder(m_dir); !err.empty()) BQ_LOG_WARN("editor", "UI tab: {}", err);
}

std::string UiTool::openFile(const std::filesystem::path& file)
{
    std::filesystem::path dir = file.parent_path();
    std::string pick;
    if (dir.filename() == "screens")
    {
        pick = file.stem().string();
        dir = dir.parent_path();
    }
    if (auto err = loadFolder(dir); !err.empty()) return err;
    if (!pick.empty() && doc.screen(pick)) screenFile = pick;
    return {};
}

std::string UiTool::createFile(const std::filesystem::path& file, const std::filesystem::path& from)
{
    const std::string name = file.stem().string();
    std::error_code ec;
    if (std::filesystem::exists(file, ec) || doc.screen(name)) return "a screen called " + name + " already exists";
    if (file.parent_path() != m_dir / "screens") return "screens go in " + (m_dir / "screens").generic_string();
    const edit::UiJson* src = nullptr;
    if (!from.empty() && !(src = doc.screen(from.stem().string()))) return "no screen " + from.stem().string() + " is open";
    const edit::UiJson copy = src ? *src : edit::UiJson();
    if (!doc.addScreen(name)) return "screen names are letters, digits, _ and -";
    if (src)
    { // the copy's keys over the blank screen's, then its own name and root id
        std::vector<std::string> drop;
        for (const auto& [k, v] : doc.screen(name)->items())
            if (k != "root" && !copy.contains(k)) drop.push_back(k);
        for (const auto& k : drop) doc.setScreenKey(name, k, nullptr);
        for (const auto& [k, v] : copy.items())
            if (k != "root") doc.setScreenKey(name, k, k == "name" ? edit::UiJson(name) : v);
        if (copy.contains("root")) doc.replaceNode(name, {}, copy["root"], "Copy screen");
        doc.setKey(name, {}, "id", name);
    }
    if (auto err = writeFileAtomic(file, doc.fileText(name)); !err.empty()) return err;
    doc.markFileSaved(name);
    screenFile = name;
    m_hasSel = false;
    return {};
}

std::string UiTool::saveFile(const std::filesystem::path& file)
{
    const std::filesystem::path dir = file.parent_path().empty() ? m_dir : file.parent_path();
    for (const auto& f : doc.changedFiles())
    {
        const auto out = f == edit::kUiThemeFile ? dir / "theme.json" : dir / "screens" / (f + ".json");
        if (auto err = writeFileAtomic(out, doc.fileText(f)); !err.empty()) return err;
        doc.markFileSaved(f);
    }
    doc.markSaved();
    m_dir = dir;
    path = dir / "theme.json";
    return {};
}

void UiTool::applyOptions(const CommandLine& cli)
{
    if (auto scr = cli.get("ui-screen"); scr && doc.screen(*scr)) screenFile = *scr;
    if (auto id = cli.get("ui-select"))
    {
        // The first node with that id, depth first.
        std::function<bool(const UiJson&, NodePath&)> find = [&](const UiJson& n, NodePath& p)
        {
            if (str(key(&n, "id")) == *id) return true;
            if (const UiJson* kids = key(&n, "children"); kids && kids->is_array())
                for (size_t i = 0; i < kids->size(); ++i)
                {
                    p.push_back(static_cast<int>(i));
                    if (find((*kids)[i], p)) return true;
                    p.pop_back();
                }
            return false;
        };
        NodePath p;
        if (const UiJson* s = doc.screen(screenFile); s && s->contains("root") && find((*s)["root"], p)) select(screenFile, p);
    }
}

// ---- the preview -------------------------------------------------------------------------------

std::string UiTool::screenName(const std::string& file) const
{
    const UiJson* s = doc.screen(file);
    return s ? str(key(s, "name"), file) : file;
}

bool UiTool::syncPreview()
{
    const auto& st = doc.state();
    const std::string forKey = std::format("{}|{}|{}|{}|{}|{}", screenFile, m_hasSel ? pathText(m_sel) : "-", m_showHidden, m_useSamples,
        std::accumulate(m_under.begin(), m_under.end(), std::string()), m_samples.size());
    if (m_uiReady && m_builtRev == doc.revision() && m_builtFor == forKey) return m_uiError.empty();

    const std::string theme = st.theme.dump();
    std::map<std::string, std::string> screens;
    for (const auto& [file, j] : st.screens)
    {
        UiJson named = j;
        if (!named.contains("name")) named["name"] = file;
        screens[file] = named.dump();
    }
    bool sameFiles = screens.size() == m_builtScreens.size();
    for (auto a = screens.begin(), b = m_builtScreens.begin(); sameFiles && a != screens.end(); ++a, ++b) sameFiles = a->first == b->first;
    // Names decide which ui::Ui screen a file replaces: a renamed screen needs a full reload.
    if (sameFiles)
        for (const auto& [file, text] : screens)
            if (UiJson::parse(m_builtScreens[file], nullptr, false).value("name", std::string()) != screenName(file)) sameFiles = false;

    if (m_builtFor != forKey && m_builtFor.size() && sameFiles) // re-apply the hidden-node and sample passes
        for (auto& [file, text] : m_builtScreens) text.clear();
    m_uiError.clear();
    if (!m_uiReady || theme != m_builtTheme || !sameFiles)
    {
        // Reloading the theme bakes fonts and packs images: at most a few times a second while
        // a theme field is dragged.
        const double now = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
        if (m_uiReady && theme != m_builtTheme && sameFiles && ImGui::GetCurrentContext() && ImGui::IsAnyItemActive() && now < m_themeReloadAt)
            return true;
        m_themeReloadAt = now + 0.2;
        std::string err;
        if (m_ui.loadFrom(theme, screens, &m_assets->vfs, &err)) m_uiReady = true;
        else m_uiError = err;
    }
    else
    {
        for (const auto& [file, text] : screens)
        {
            if (m_builtScreens[file] == text) continue;
            std::string err;
            if (!m_ui.setScreen(text, &err)) m_uiError = file + ".json: " + err;
        }
    }
    m_builtTheme = theme;
    m_builtScreens = screens;
    m_builtRev = doc.revision();
    m_builtFor = forKey;
    if (!m_uiReady) return false;

    // Only the screen being edited (and any picked to show under it), with its hidden nodes
    // shown when asked, and always the selected node and everything above it.
    for (const auto& [file, j] : st.screens) m_ui.show(screenName(file), file == screenFile || m_under.contains(file));
    if (m_useSamples)
        for (const auto& [file, j] : st.screens)
            if (file == screenFile || m_under.contains(file))
                if (ui::Node* r = m_ui.screen(screenName(file))) graftSamples(*r);
    if (ui::Node* root = m_ui.screen(screenName(screenFile)))
    {
        if (m_showHidden)
        {
            std::function<void(ui::Node&)> reveal = [&](ui::Node& n)
            {
                n.visible = true;
                for (auto& c : n.children) reveal(*c);
            };
            reveal(*root);
        }
        if (m_hasSel)
        {
            ui::Node* n = root;
            n->visible = true;
            for (int i : m_sel)
            {
                if (i < 0 || static_cast<size_t>(i) >= n->children.size()) break;
                n = n->children[static_cast<size_t>(i)].get();
                n->visible = true;
            }
        }
    }
    m_hover = nullptr;
    return m_uiError.empty();
}

ui::Node* UiTool::previewNode(const NodePath& p)
{
    ui::Node* n = m_uiReady ? m_ui.screen(screenName(screenFile)) : nullptr;
    for (int i : p)
    {
        if (!n || i < 0 || static_cast<size_t>(i) >= n->children.size()) return nullptr;
        n = n->children[static_cast<size_t>(i)].get();
    }
    return n;
}

NodePath UiTool::pathOf(const ui::Node* n) const
{
    NodePath out;
    while (n && n->parent)
    {
        const auto& kids = n->parent->children;
        for (size_t i = 0; i < kids.size(); ++i)
            if (kids[i].get() == n) out.insert(out.begin(), static_cast<int>(i));
        n = n->parent;
    }
    return out;
}

bool UiTool::movable(const NodePath& p) const
{
    if (p.empty())
    {
        const UiJson* root = doc.node(screenFile, p);
        return str(key(root, "type")) == "window"; // other roots fill the screen
    }
    const UiJson* parent = doc.node(screenFile, NodePath(p.begin(), p.end() - 1));
    const std::string stack = str(key(parent, "stack"));
    return stack != "row" && stack != "column";
}

void UiTool::select(const std::string& file, NodePath p)
{
    screenFile = file;
    m_sel = std::move(p);
    m_hasSel = true;
    m_scrollTreeToSel = true;
}

void UiTool::drawViewport(EditorContext& ctx)
{
    const ImGuiIO& io = ImGui::GetIO();
    const float fb = io.DisplayFramebufferScale.x > 0.0f ? io.DisplayFramebufferScale.x : 1.0f;
    const glm::vec4 r = ctx.viewRect;
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    bg->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.x + r.z, r.y + r.w), IM_COL32(24, 26, 30, 255));
    if (r.z < 64.0f || r.w < 64.0f) return;

    const Resolution res = kResolutions[std::clamp(m_res, 0, static_cast<int>(std::size(kResolutions)) - 1)];
    const float gameScale = m_scaleOverride > 0.0f ? m_scaleOverride : std::clamp(std::round(res.h / 1080.0f * 4.0f) / 4.0f, 1.0f, 2.0f);
    const float baseFit = std::min({1.0f, (r.z - 32.0f) / res.w, (r.w - 48.0f) / res.h});
    if (baseFit <= 0.02f) return;
    // Zoom (wheel, about the mouse) and pan (middle button); double middle click fits again.
    const glm::vec2 mouse{io.MousePos.x, io.MousePos.y};
    const bool inView = ctx.viewportMouse && mouse.x >= r.x && mouse.y >= r.y && mouse.x < r.x + r.z && mouse.y < r.y + r.w;
    if (inView && io.MouseWheel != 0.0f && !m_interact)
    {
        const float before = m_zoom;
        m_zoom = std::clamp(m_zoom * std::pow(1.15f, io.MouseWheel), 0.25f, 8.0f);
        const glm::vec2 centre{r.x + r.z * 0.5f, r.y + 10.0f + r.w * 0.5f};
        m_pan = (mouse - centre) - (mouse - centre - m_pan) * (m_zoom / before);
    }
    if (inView && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f)) m_pan += glm::vec2(io.MouseDelta.x, io.MouseDelta.y);
    if (inView && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Middle)) m_zoom = 1.0f, m_pan = {0.0f, 0.0f};
    const float fit = baseFit * m_zoom;
    m_canvasSize = {std::floor(res.w * fit), std::floor(res.h * fit)};
    m_canvasPos = {std::floor(r.x + (r.z - m_canvasSize.x) * 0.5f + m_pan.x), std::floor(r.y + 20.0f + (r.w - 20.0f - m_canvasSize.y) * 0.5f + m_pan.y)};
    const ImVec2 c0(m_canvasPos.x, m_canvasPos.y), c1(m_canvasPos.x + m_canvasSize.x, m_canvasPos.y + m_canvasSize.y);
    // What of the canvas is on screen: the UI and the overlays are clipped to it.
    const ImVec2 v0(std::max(c0.x, r.x), std::max(c0.y, r.y)), v1(std::min(c1.x, r.x + r.z), std::min(c1.y, r.y + r.w));
    if (v1.x <= v0.x || v1.y <= v0.y) return;
    bg->AddRectFilled(v0, v1, IM_COL32(static_cast<int>(m_backdrop[0] * 255), static_cast<int>(m_backdrop[1] * 255), static_cast<int>(m_backdrop[2] * 255), 255));
    bg->AddText(ImVec2(r.x + 8.0f, r.y + 4.0f), IM_COL32(200, 200, 200, 200),
        std::format("{}  {}  (shown at {:.0f}%, UI scale {:.2f}){}   wheel: zoom, middle drag: pan, double middle click: fit", screenFile, res.name,
            fit * 100.0f, gameScale, m_interact ? "  - interacting" : "")
            .c_str());

    syncPreview();
    if (!m_uiReady)
    {
        bg->AddText(ImVec2(c0.x + 12, c0.y + 12), IM_COL32(255, 120, 100, 255), m_uiError.c_str());
        return;
    }
    m_ui.setViewport(m_canvasSize * fb, gameScale * fit * fb);
    m_toScreen = m_ui.scale() / fb;

    // Mouse: in the canvas and not over a panel.
    const bool inCanvas = inView && mouse.x >= v0.x && mouse.y >= v0.y && mouse.x < v1.x && mouse.y < v1.y;
    const glm::vec2 logical = (mouse - m_canvasPos) / m_toScreen;
    if (m_interact)
    {
        if (inCanvas || ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_ui.mouseMove((mouse - m_canvasPos) * fb);
        if (inCanvas)
        {
            for (int b = 0; b < 2; ++b)
                if (ImGui::IsMouseClicked(b)) m_ui.mouseButton(b, true);
            if (io.MouseWheel != 0.0f) m_ui.mouseWheel(io.MouseWheel);
        }
        for (int b = 0; b < 2; ++b)
            if (ImGui::IsMouseReleased(b)) m_ui.mouseButton(b, false);
    }
    m_ui.layout();

    ui::Node* root = m_ui.screen(screenName(screenFile));
    if (!m_interact)
    {
        m_hover = inCanvas && root ? deepestAt(*root, logical) : nullptr;
        if (inCanvas && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            ui::Node* pick = m_hover;
            while (pick && pick->userText == kSampleTag) pick = pick->parent; // sample content: its container
            if (pick && io.KeyAlt && pick->parent) pick = pick->parent;      // Alt: the one around it
            if (pick)
            {
                select(screenFile, pathOf(pick));
                m_dragging = movable(m_sel);
                m_dragStartMouse = mouse;
                m_dragStartOffset = vec2Of(key(doc.node(screenFile, m_sel), "offset"), {0.0f, 0.0f});
            }
            else m_hasSel = false;
        }
        if (m_dragging && ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            const glm::vec2 d = (mouse - m_dragStartMouse) / m_toScreen;
            if (glm::length(mouse - m_dragStartMouse) > 3.0f)
            {
                const glm::vec2 o = glm::round(m_dragStartOffset + d);
                doc.setKey(screenFile, m_sel, "offset", UiJson::array({number(o.x), number(o.y)}), kDragKey);
            }
        }
        if (m_dragging && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            m_dragging = false;
            doc.breakMerge();
        }
    }
    shortcuts(inCanvas);

    // The game UI, moved into the canvas and clipped to it.
    m_draw.clear();
    m_ui.draw(m_draw, ImGui::GetTime());
    const float ox = m_canvasPos.x * fb, oy = m_canvasPos.y * fb;
    for (auto& v : m_draw.vertices)
    {
        v.x += ox;
        v.y += oy;
    }
    const i32 bx = static_cast<i32>(ox), by = static_cast<i32>(oy);
    const i32 cx0 = static_cast<i32>(v0.x * fb), cy0 = static_cast<i32>(v0.y * fb), cx1 = static_cast<i32>(v1.x * fb), cy1 = static_cast<i32>(v1.y * fb);
    for (auto& c : m_draw.commands)
    {
        i32 x0 = std::max(cx0, c.clip.x + bx), y0 = std::max(cy0, c.clip.y + by);
        i32 x1 = std::min(cx1, c.clip.x + bx + c.clip.w), y1 = std::min(cy1, c.clip.y + by + c.clip.h);
        c.clip = {x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
    }
    if (ctx.renderer) ctx.renderer->drawUiAfterImguiBackground();

    // Over the game UI (and under the panels): outlines, hover and selection.
    auto toScreen = [&](const ui::Rect& rc)
    {
        return std::pair{ImVec2(m_canvasPos.x + rc.x * m_toScreen, m_canvasPos.y + rc.y * m_toScreen),
            ImVec2(m_canvasPos.x + (rc.x + rc.w) * m_toScreen, m_canvasPos.y + (rc.y + rc.h) * m_toScreen)};
    };
    bg->PushClipRect(v0, v1, true);
    if (m_outlines && root)
    {
        std::function<void(const ui::Node&)> walk = [&](const ui::Node& n)
        {
            if (!n.visible) return;
            const auto [a, b] = toScreen(n.rect);
            bg->AddRect(a, b, IM_COL32(120, 200, 255, 70));
            for (const auto& c : n.children) walk(*c);
        };
        walk(*root);
    }
    if (m_hover && !m_dragging)
    {
        const auto [a, b] = toScreen(m_hover->rect);
        bg->AddRect(a, b, IM_COL32(255, 255, 255, 140), 0.0f, 0, 1.0f);
    }
    if (m_hasSel)
        if (ui::Node* n = previewNode(m_sel))
        {
            const auto [a, b] = toScreen(n->rect);
            bg->AddRect(a, b, IM_COL32(255, 200, 60, 255), 0.0f, 0, 2.0f);
            // Where it hangs from: its anchor point on the parent (when it isn't stacked).
            if (movable(m_sel) && (n->parent || n->type == ui::NodeType::Window))
            {
                const ui::Rect pr = n->parent ? n->parent->rect : ui::Rect{0, 0, m_ui.logicalSize().x, m_ui.logicalSize().y};
                const glm::vec2 ap{pr.x + n->anchor.x * pr.w, pr.y + n->anchor.y * pr.h};
                const ImVec2 s(m_canvasPos.x + ap.x * m_toScreen, m_canvasPos.y + ap.y * m_toScreen);
                bg->AddQuadFilled(ImVec2(s.x, s.y - 5), ImVec2(s.x + 5, s.y), ImVec2(s.x, s.y + 5), ImVec2(s.x - 5, s.y), IM_COL32(255, 200, 60, 220));
            }
            const std::string tag = std::format("{}{}  {:.0f} x {:.0f}", n->id.empty() ? "" : n->id + "  ",
                kTypes[static_cast<int>(n->type) < static_cast<int>(std::size(kTypes)) ? static_cast<int>(n->type) : 0], n->rect.w, n->rect.h);
            const ImVec2 ts = ImGui::CalcTextSize(tag.c_str());
            const float ty = a.y - ts.y - 3.0f < v0.y ? b.y + 2.0f : a.y - ts.y - 3.0f;
            const float tx = std::max(v0.x, std::min(a.x, v1.x - ts.x - 8.0f)); // kept inside the view
            bg->AddRectFilled(ImVec2(tx, ty - 1), ImVec2(tx + ts.x + 8, ty + ts.y + 1), IM_COL32(0, 0, 0, 180));
            bg->AddText(ImVec2(tx + 4, ty), IM_COL32(255, 210, 90, 255), tag.c_str());
        }
    bg->PopClipRect();
    bg->PushClipRect(ImVec2(r.x, r.y), ImVec2(r.x + r.z, r.y + r.w), true);
    bg->AddRect(ImVec2(c0.x - 1, c0.y - 1), ImVec2(c1.x + 1, c1.y + 1), IM_COL32(90, 90, 100, 255));
    bg->PopClipRect();
}

void UiTool::shortcuts(bool canvasHovered)
{
    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput || !m_hasSel) return;
    const bool panelFocus = ImGui::IsWindowFocused(ImGuiFocusedFlags_AnyWindow);
    if (!canvasHovered && !panelFocus) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Delete) && !m_sel.empty())
    {
        if (doc.removeNode(screenFile, m_sel)) m_hasSel = false;
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) m_hasSel = false;
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D))
        if (auto p = doc.duplicateNode(screenFile, m_sel); !p.empty()) select(screenFile, p);
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C))
        if (const UiJson* n = doc.node(screenFile, m_sel)) ImGui::SetClipboardText(n->dump(2).c_str());
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V))
    {
        if (m_sel.empty()) pasteNode(m_sel, -1);
        else pasteNode(NodePath(m_sel.begin(), m_sel.end() - 1), m_sel.back() + 1);
    }
    // Arrows nudge a placed node (Shift: 10 px). Only over the preview, so lists keep their keys.
    if (canvasHovered && movable(m_sel) && !io.KeyCtrl)
    {
        glm::vec2 d{0.0f};
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) d.x -= 1;
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) d.x += 1;
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) d.y -= 1;
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) d.y += 1;
        if (d != glm::vec2(0.0f))
        {
            if (io.KeyShift) d *= 10.0f;
            const glm::vec2 o = vec2Of(key(doc.node(screenFile, m_sel), "offset"), {0.0f, 0.0f}) + d;
            doc.setKey(screenFile, m_sel, "offset", UiJson::array({number(o.x), number(o.y)}), kDragKey + 1);
        }
    }
}

void UiTool::pasteNode(const NodePath& parent, int index)
{
    const char* clip = ImGui::GetClipboardText();
    if (!clip) return;
    UiJson j = UiJson::parse(clip, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("type")) return;
    if (auto p = doc.insertNode(screenFile, parent, index, j, "Paste node"); !p.empty()) select(screenFile, p);
}

// ---- sample data -------------------------------------------------------------------------------

std::filesystem::path UiTool::sampleDir() const { return m_assets->paths.cacheRoot / "editor" / "ui_sample"; }

void UiTool::loadSamples()
{
    m_samples.clear();
    std::error_code ec;
    for (auto it = std::filesystem::directory_iterator(sampleDir(), ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec))
    {
        if (it->path().extension() != ".json") continue;
        std::vector<u8> bytes;
        if (!readFileBytes(it->path(), bytes)) continue;
        const auto j = UiJson::parse(std::string(bytes.begin(), bytes.end()), nullptr, false);
        if (!j.is_object() || !j.contains("root")) continue;
        if (auto n = m_ui.build(j["root"].dump())) m_samples[str(key(&j, "name"), it->path().stem().string())] = std::move(n);
    }
    m_sampleStatus = m_samples.empty() ? "No sample yet: Make sample runs the client once." : std::format("Sample: {} screens", m_samples.size());
}

void UiTool::refreshSamples(EditorContext& ctx)
{
    const char* base = SDL_GetBasePath();
    const std::filesystem::path exe = std::filesystem::path(base ? base : "") / ".." / "Client" / "Client.exe";
    if (!std::filesystem::exists(exe))
    {
        m_sampleStatus = "Client not built for this configuration";
        return;
    }
    const auto dir = sampleDir();
    const std::vector<std::string> args = {exe.lexically_normal().string(), "--loose-assets", "--assets", ctx.assets->paths.assetsRoot.string(),
        "--no-audio", "--ui-screenshot", (dir / "png").string(), "--ui-dump", dir.string()};
    std::vector<const char*> argv;
    for (const auto& a : args) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    m_sampleProc = SDL_CreateProcess(argv.data(), false);
    m_sampleStatus = m_sampleProc ? "Making the sample (the client runs offline)..." : std::string("Couldn't start the client: ") + SDL_GetError();
}

void UiTool::pollSamples()
{
    if (!m_sampleProc) return;
    int code = 0;
    if (!SDL_WaitProcess(m_sampleProc, false, &code)) return;
    SDL_DestroyProcess(m_sampleProc);
    m_sampleProc = nullptr;
    loadSamples();
    if (code != 0) m_sampleStatus = std::format("The client failed (exit {}); see its log", code);
    m_builtFor.clear(); // graft again
}

// Bound containers: a node with an id and no children in the file takes the sample's children,
// and slots and bars their sample state (icons, counts, fill). Text stays the file's, so editing
// it shows. The grafted nodes are tagged: clicks on them select their container.
void UiTool::graftSamples(ui::Node& root)
{
    // Which sample: the screen whose root is `root`.
    const ui::Node* sampleRoot = nullptr;
    for (const auto& name : m_ui.screenNames())
        if (m_ui.screen(name) == &root)
            if (auto s = m_samples.find(name); s != m_samples.end()) sampleRoot = s->second.get();
    if (!sampleRoot) return;
    std::map<std::string, const ui::Node*> byId;
    std::function<void(const ui::Node&)> index = [&](const ui::Node& n)
    {
        if (!n.id.empty()) byId.emplace(n.id, &n);
        for (const auto& c : n.children) index(*c);
    };
    index(*sampleRoot);
    std::function<void(ui::Node&)> tag = [&](ui::Node& n)
    {
        n.userText = kSampleTag;
        for (auto& c : n.children) tag(*c);
    };
    std::function<void(ui::Node&)> walk = [&](ui::Node& n)
    {
        if (!n.id.empty())
            if (auto s = byId.find(n.id); s != byId.end())
            {
                const ui::Node& from = *s->second;
                if (n.children.empty())
                    for (const auto& c : from.children)
                    {
                        ui::Node* added = n.add(m_ui.clone(*c));
                        tag(*added);
                    }
                if (n.icon.empty()) n.icon = from.icon;
                if (n.image.empty()) n.image = from.image;
                if (n.badge.empty()) n.badge = from.badge;
                if (n.corner.empty()) n.corner = from.corner;
                if (n.value == 0.0f) n.value = from.value;
                if (n.text.empty()) n.text = from.text;
            }
        const size_t own = n.children.size();
        for (size_t i = 0; i < own; ++i)
            if (n.children[i]->userText != kSampleTag) walk(*n.children[i]);
    };
    walk(root);
}

// ---- panels ------------------------------------------------------------------------------------

void UiTool::drawPanels(EditorContext& ctx)
{
    m_ctxForSamples = &ctx;
    if (m_samples.empty() && !m_sampleProc && !m_sampleTried)
    { // the first time: make one (about two seconds, in the background)
        m_sampleTried = true;
        refreshSamples(ctx);
    }
    if (!ImGui::IsAnyItemActive() && !m_dragging) doc.breakMerge();
    if (m_hasSel && !doc.node(screenFile, m_sel)) m_hasSel = false; // undone away
    pollSamples();
    drawScreensPanel();
    drawTreePanel();
    drawNodePanel();
    drawThemePanel();
}

void UiTool::drawScreensPanel()
{
    if (!ImGui::Begin("UI screens"))
    {
        ImGui::End();
        return;
    }
    if (ImGui::CollapsingHeader("Preview", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::SetNextItemWidth(-90);
        if (ImGui::BeginCombo("Resolution", kResolutions[m_res].name))
        {
            for (int i = 0; i < static_cast<int>(std::size(kResolutions)); ++i)
                if (ImGui::Selectable(kResolutions[i].name, m_res == i)) m_res = i;
            ImGui::EndCombo();
        }
        ImGui::SetNextItemWidth(-90);
        const std::string scaleName = m_scaleOverride > 0.0f ? std::format("{:.2f}", m_scaleOverride) : "Game's (by height)";
        if (ImGui::BeginCombo("UI scale", scaleName.c_str()))
        {
            for (float s : kScales)
                if (ImGui::Selectable(s > 0.0f ? std::format("{:.2f}", s).c_str() : "Game's (by height)", m_scaleOverride == s)) m_scaleOverride = s;
            ImGui::EndCombo();
        }
        ImGui::Checkbox("Show hidden nodes", &m_showHidden);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Draw nodes that start hidden (\"visible\": false), such as the target frame");
        ImGui::SameLine();
        ImGui::Checkbox("Outlines", &m_outlines);
        if (ImGui::Checkbox("Interact", &m_interact) && !m_interact) m_builtRev = ~0ull; // forget hover and window drags
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Hover, press and drag windows as in the game (no editing while on)");
        ImGui::SameLine();
        ImGui::ColorEdit3("Backdrop", m_backdrop, ImGuiColorEditFlags_NoInputs);
        ImGui::Checkbox("Sample data", &m_useSamples);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Fill containers the game fills from code (bag, equipment, chat, party) with the client's\n"
                              "--ui-screenshot sample, so windows show at their real size. Only in the preview.");
        ImGui::SameLine();
        ImGui::BeginDisabled(m_sampleProc != nullptr);
        if (ImGui::SmallButton(m_samples.empty() ? "Make sample" : "Refresh sample") && m_ctxForSamples) refreshSamples(*m_ctxForSamples);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Runs the client offline to fill the screens (after changing a screen's ids or code)");
        if (!m_sampleStatus.empty()) ImGui::TextDisabled("%s", m_sampleStatus.c_str());
        if (!m_uiError.empty()) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", m_uiError.c_str());
    }
    if (ImGui::CollapsingHeader("Screens", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::TextDisabled("Tick to show another screen under it (the HUD).");
        for (const auto& [file, j] : doc.state().screens)
        {
            ImGui::PushID(file.c_str());
            bool under = m_under.contains(file);
            ImGui::BeginDisabled(file == screenFile);
            if (ImGui::Checkbox("##under", &under))
            {
                if (under) m_under.insert(file);
                else m_under.erase(file);
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            const std::string label = file + (doc.fileChanged(file) ? " *" : "");
            if (ImGui::Selectable(label.c_str(), file == screenFile))
            {
                screenFile = file;
                m_hasSel = false;
            }
            ImGui::PopID();
        }
        ImGui::SetNextItemWidth(-100);
        inputString("##newscreen", m_newName);
        ImGui::SameLine();
        if (ImGui::Button("New screen"))
        {
            if (doc.addScreen(m_newName))
            {
                screenFile = m_newName;
                m_hasSel = false;
                m_newName.clear();
            }
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("A new screens/<name>.json with a window (letters, digits, _ and -)");
    }
    const auto changed = doc.changedFiles();
    ImGui::Separator();
    if (changed.empty()) ImGui::TextDisabled("No unsaved files");
    else
    {
        std::string list;
        for (const auto& f : changed) list += (list.empty() ? "" : ", ") + f;
        ImGui::TextWrapped("Unsaved (Ctrl+S saves them all): %s", list.c_str());
    }
    ImGui::End();
}

void UiTool::drawTreePanel()
{
    if (!ImGui::Begin("UI tree"))
    {
        ImGui::End();
        return;
    }
    const UiJson* s = doc.screen(screenFile);
    if (!s || !s->contains("root"))
    {
        ImGui::TextDisabled("No screen");
        ImGui::End();
        return;
    }
    ImGui::TextDisabled("Click: select. Drag onto a node: move into it (Shift: before it). Right click: more.");
    NodePath p;
    drawTreeNode((*s)["root"], p);
    m_scrollTreeToSel = false;
    ImGui::End();
}

void UiTool::drawTreeNode(const UiJson& n, NodePath& p)
{
    const std::string type = str(key(&n, "type"), "panel");
    const std::string id = str(key(&n, "id"));
    std::string text = str(key(&n, "text"));
    if (text.size() > 24) text = text.substr(0, 22) + "..";
    const UiJson* kids = key(&n, "children");
    const bool hasKids = kids && kids->is_array() && !kids->empty();
    const bool selected = m_hasSel && m_sel == p;
    const bool hidden = key(&n, "visible") && !key(&n, "visible")->get<bool>();

    std::string label = type;
    if (!id.empty()) label += "  #" + id;
    if (!text.empty()) label += "  \"" + text + "\"";
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen;
    if (!hasKids) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    if (selected) flags |= ImGuiTreeNodeFlags_Selected;
    // Keep the path to the selection open.
    if (m_hasSel && m_sel.size() > p.size() && std::equal(p.begin(), p.end(), m_sel.begin())) ImGui::SetNextItemOpen(true);
    if (hidden) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    const bool open = ImGui::TreeNodeEx(pathText(p).c_str(), flags, "%s", label.c_str());
    if (hidden) ImGui::PopStyleColor();
    if (selected && m_scrollTreeToSel) ImGui::SetScrollHereY(0.4f);
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) select(screenFile, p);

    if (!p.empty() && ImGui::BeginDragDropSource())
    {
        int buf[32];
        const size_t count = std::min<size_t>(p.size(), 32);
        std::copy_n(p.begin(), count, buf);
        ImGui::SetDragDropPayload("UI_NODE", buf, count * sizeof(int));
        ImGui::TextUnformatted(label.c_str());
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload("UI_NODE"))
        {
            const int* data = static_cast<const int*>(pl->Data);
            const NodePath from(data, data + pl->DataSize / static_cast<int>(sizeof(int)));
            NodePath to;
            if (ImGui::GetIO().KeyShift && !p.empty()) to = doc.moveNode(screenFile, from, NodePath(p.begin(), p.end() - 1), p.back());
            else to = doc.moveNode(screenFile, from, p, -1);
            if (!to.empty()) select(screenFile, to);
        }
        ImGui::EndDragDropTarget();
    }
    if (ImGui::BeginPopupContextItem())
    {
        nodeMenu(p);
        ImGui::EndPopup();
    }
    if (open && hasKids)
    {
        for (size_t i = 0; i < kids->size(); ++i)
        {
            p.push_back(static_cast<int>(i));
            drawTreeNode((*kids)[i], p);
            p.pop_back();
            if (!doc.node(screenFile, p) || key(doc.node(screenFile, p), "children") != kids) break; // edited: redraw next frame
        }
        ImGui::TreePop();
    }
}

void UiTool::nodeMenu(const NodePath& p)
{
    const UiJson* n = doc.node(screenFile, p);
    if (!n) return;
    const NodePath parent = p.empty() ? NodePath{} : NodePath(p.begin(), p.end() - 1);
    if (ImGui::BeginMenu("Add child"))
    {
        for (const char* t : kTypes)
            if (ImGui::MenuItem(t))
                if (auto q = doc.insertNode(screenFile, p, -1, newNode(t), std::string("Add ") + t); !q.empty()) select(screenFile, q);
        ImGui::EndMenu();
    }
    if (!p.empty() && ImGui::BeginMenu("Add after"))
    {
        for (const char* t : kTypes)
            if (ImGui::MenuItem(t))
                if (auto q = doc.insertNode(screenFile, parent, p.back() + 1, newNode(t), std::string("Add ") + t); !q.empty()) select(screenFile, q);
        ImGui::EndMenu();
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, !p.empty()))
        if (auto q = doc.duplicateNode(screenFile, p); !q.empty()) select(screenFile, q);
    if (ImGui::MenuItem("Copy", "Ctrl+C")) ImGui::SetClipboardText(n->dump(2).c_str());
    if (ImGui::MenuItem("Paste as child")) pasteNode(p, -1);
    if (ImGui::MenuItem("Paste after", "Ctrl+V", false, !p.empty())) pasteNode(parent, p.back() + 1);
    ImGui::Separator();
    if (ImGui::MenuItem("Move up", nullptr, false, !p.empty() && p.back() > 0))
        if (auto q = doc.moveNode(screenFile, p, parent, p.back() - 1); !q.empty()) select(screenFile, q);
    const UiJson* pj = doc.node(screenFile, parent);
    const int siblings = pj && key(pj, "children") ? static_cast<int>(key(pj, "children")->size()) : 0;
    if (ImGui::MenuItem("Move down", nullptr, false, !p.empty() && p.back() + 1 < siblings))
        if (auto q = doc.moveNode(screenFile, p, parent, p.back() + 2); !q.empty()) select(screenFile, q);
    if (ImGui::MenuItem("Move out (after its parent)", nullptr, false, p.size() >= 2))
    {
        const NodePath grand(p.begin(), p.end() - 2);
        if (auto q = doc.moveNode(screenFile, p, grand, parent.back() + 1); !q.empty()) select(screenFile, q);
    }
    if (ImGui::MenuItem("Wrap in a panel", nullptr, false, !p.empty()))
    {
        // The panel takes the node's place in its parent, and its placement keys with it.
        UiJson inner = *n, wrap = UiJson::object();
        wrap["type"] = "panel";
        for (const char* k : {"anchor", "pivot", "offset", "fill"})
            if (inner.contains(k))
            {
                wrap[k] = inner[k];
                inner.erase(k);
            }
        wrap["children"] = UiJson::array({inner});
        if (doc.replaceNode(screenFile, p, wrap, "Wrap in panel")) select(screenFile, p);
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Delete", "Del", false, !p.empty()))
        if (doc.removeNode(screenFile, p)) m_hasSel = false;
}

void UiTool::drawNodePanel()
{
    if (!ImGui::Begin("UI node"))
    {
        ImGui::End();
        return;
    }
    const UiJson* themeColors = key(&doc.state().theme, "colors");
    if (doc.screen(screenFile) && ImGui::CollapsingHeader("Screen file", ImGuiTreeNodeFlags_DefaultOpen))
    {
        Fields f;
        f.object = [this] { return doc.screen(screenFile); };
        f.set = [this](const std::string& k, const UiJson& v, u64 m) { doc.setScreenKey(screenFile, k, v, m); };
        f.salt = std::hash<std::string>{}(screenFile);
        ImGui::PushID("screen");
        ImGui::PushItemWidth(-110);
        ImGui::TextDisabled("screens/%s.json", screenFile.c_str());
        f.text("name", "Name", "What the client calls it (Ui::screen, show)");
        f.integer("layer", "Layer", 0, -10, 20);
        f.boolean("visible", "Starts shown", false);
        ImGui::PopItemWidth();
        ImGui::PopID();
    }
    const UiJson* n = m_hasSel ? doc.node(screenFile, m_sel) : nullptr;
    if (!n)
    {
        ImGui::TextDisabled("Select a node in the preview or the tree.");
        ImGui::End();
        return;
    }
    const NodePath sel = m_sel;
    Fields f;
    f.object = [this, sel] { return doc.node(screenFile, sel); };
    f.set = [this, sel](const std::string& k, const UiJson& v, u64 m) { doc.setKey(screenFile, sel, k, v, m); };
    f.salt = std::hash<std::string>{}(screenFile + pathText(sel));
    f.themeColors = themeColors;
    const std::string type = str(key(n, "type"), "panel");

    ImGui::PushID(pathText(sel).c_str());
    ImGui::PushItemWidth(-110);
    ImGui::Text("%s", pathText(sel).c_str());
    if (!sel.empty())
    {
        ImGui::SameLine();
        if (ImGui::SmallButton("Select parent")) select(screenFile, NodePath(sel.begin(), sel.end() - 1));
    }

    std::vector<std::string> types(std::begin(kTypes), std::end(kTypes));
    std::vector<std::string> styles = keysOf(key(&doc.state().theme, "styles"));
    std::vector<std::string> fonts = keysOf(key(&doc.state().theme, "fonts"));
    std::vector<std::string> images = keysOf(key(&doc.state().theme, "images"));
    f.choice("type", "Type", types, "panel");
    f.text("id", "Id", "How C++ finds it (root->find(\"inv.gold\"))");
    f.choice("style", "Style", styles, "(default)");

    if (ImGui::CollapsingHeader("Placement and size", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (!movable(sel)) ImGui::TextDisabled("Placed by its parent's stack: anchor and offset don't apply.");
        f.anchor("anchor", "Anchor", "top_left", "The point of the parent it hangs from");
        f.anchor("pivot", "Pivot", "(same as anchor)", "The point of itself that sits on the anchor");
        f.pair("offset", "Offset", "Logical pixels from the anchor (drag it in the preview, or arrows)");
        f.pair("size", "Size", "0 = from the content");
        f.choice("fill", "Fill", {"w", "h", "both"}, "(none)", "Take the parent's space; in stacks, share what's left");
        f.pair("min", "Min size");
        f.pair("max", "Max size");
        f.insets("padding", "Padding", "Overrides the style's: left, top, right, bottom");
    }
    if (isContainer(type) && ImGui::CollapsingHeader("Children", ImGuiTreeNodeFlags_DefaultOpen))
    {
        f.choice("stack", "Stack", {"row", "column"}, "(none)", "Lay the children out in a row or a column");
        f.real("spacing", "Spacing", 0, 0.25f, 0, 200, "%.0f");
        f.choice("align", "Align", {"start", "center", "end", "stretch"}, "start", "The children across the stack");
        if (type == "list") f.boolean("scroll", "Scrolls", true);
    }
    if (type != "spacer" && type != "image" && ImGui::CollapsingHeader("Content", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (type != "panel" && type != "window" && type != "list" && type != "icon")
        {
            f.multiline("text", type == "input" ? "Placeholder" : "Text");
            if (type == "label") f.boolean("wrap", "Wrap", false);
            f.choice("text_align", "Text align", {"start", "center", "end"}, type == "button" ? "center" : "start");
            f.choice("font", "Font", fonts, "(style's)");
        }
        if (type == "icon" || type == "button" || type == "slot")
        {
            f.text("icon", "Icon", "A theme alias, an RPG Awesome name or a hex code point");
            ImGui::SameLine();
            if (ImGui::SmallButton("Pick...")) ImGui::OpenPopup("iconpick");
            if (ImGui::BeginPopup("iconpick"))
            {
                ImGui::SetNextItemWidth(240);
                inputString("Filter", m_iconFilter);
                ImGui::BeginChild("icons", ImVec2(300, 320));
                auto offer = [&](const std::string& name, const std::string& detail)
                {
                    if (!m_iconFilter.empty() && name.find(m_iconFilter) == std::string::npos) return;
                    if (ImGui::Selectable((name + "##" + detail).c_str(), str(f.get("icon")) == name)) f.set("icon", name, 0);
                    ImGui::SameLine(220);
                    ImGui::TextDisabled("%s", detail.c_str());
                };
                if (const UiJson* aliases = key(&doc.state().theme, "icons"))
                    for (const auto& [name, v] : aliases->items()) offer(name, "theme");
                static std::vector<std::pair<std::string, std::string>> names; // icons.json, read once
                if (names.empty())
                    if (auto text = m_assets->vfs.readText("assets:/ui/icons.json"))
                    {
                        const auto j = UiJson::parse(*text, nullptr, false);
                        if (j.is_object() && j.contains("icons"))
                            for (const auto& [name, cp] : j["icons"].items()) names.emplace_back(name, str(&cp));
                    }
                for (const auto& [name, cp] : names) offer(name, cp);
                ImGui::EndChild();
                ImGui::EndPopup();
            }
        }
        if (type == "bar" || type == "slider") f.real("value", "Value", 0, 0.005f, 0, 1);
        if (type == "checkbox") f.boolean("checked", "Checked", false);
        if (type == "input") f.integer("max_length", "Max bytes", 200, 1, 4000);
        if (type != "panel" && type != "window" && type != "list") f.color("color", type == "bar" ? "Bar colour" : "Colour", "(style's)");
        f.text("tooltip", "Tooltip");
    }
    if (type == "image" && ImGui::CollapsingHeader("Image", ImGuiTreeNodeFlags_DefaultOpen))
    {
        f.choice("image", "Image", images, "(none)");
        f.color("color", "Tint", "(none)");
        f.text("tooltip", "Tooltip");
    }
    if (ImGui::CollapsingHeader("Behaviour"))
    {
        f.boolean("visible", "Starts visible", true, "Off: hidden until the client shows it");
        f.boolean("enabled", "Enabled", true);
        f.boolean("pass_through", "Pass through", false, "Never takes the mouse (HUD overlays)");
        if (type == "window") f.boolean("draggable", "Draggable", true);
    }
    if (ImGui::CollapsingHeader("JSON"))
    {
        // The node as text: for keys the panel doesn't show, or bigger edits.
        static std::string text;
        static std::string forNode;
        const std::string current = n->dump(2);
        const std::string tag = screenFile + pathText(sel) + std::to_string(doc.revision());
        if (forNode != tag)
        {
            text = current;
            forNode = tag;
        }
        inputMultiline("##json", text, 14.0f);
        const UiJson parsed = UiJson::parse(text, nullptr, false);
        ImGui::BeginDisabled(parsed.is_discarded() || !parsed.is_object() || text == current);
        if (ImGui::Button("Apply")) doc.replaceNode(screenFile, sel, parsed, "Edit node JSON");
        ImGui::EndDisabled();
        if (parsed.is_discarded()) ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "Not valid JSON");
    }
    ImGui::PopItemWidth();
    ImGui::PopID();
    ImGui::End();
}

// ---- theme -------------------------------------------------------------------------------------

void UiTool::drawThemePanel()
{
    if (!ImGui::Begin("UI theme"))
    {
        ImGui::End();
        return;
    }
    const UiJson& theme = doc.state().theme;
    const UiJson* colors = key(&theme, "colors");
    ImGui::TextDisabled("theme.json%s", doc.fileChanged(edit::kUiThemeFile) ? " *" : "");

    // A row per entry: rename on Enter, an x to remove. Returns false if the entry went away.
    auto nameCell = [&](const std::string& section, const std::string& name)
    {
        std::string edited = name;
        ImGui::SetNextItemWidth(130);
        if (inputString("##name", edited, ImGuiInputTextFlags_EnterReturnsTrue) && edited != name) doc.renameTheme(section, name, edited);
        ImGui::SameLine();
    };
    auto removeCell = [&](const std::string& section, const std::string& name)
    {
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) return doc.setTheme(section, name, nullptr), false;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove %s", name.c_str());
        return true;
    };
    auto addRow = [&](const std::string& section, const UiJson& value)
    {
        ImGui::Separator();
        ImGui::SetNextItemWidth(130);
        inputString("##new", m_newName);
        ImGui::SameLine();
        const UiJson* sec = key(&theme, section);
        ImGui::BeginDisabled(m_newName.empty() || (sec && sec->contains(m_newName)));
        if (ImGui::Button("Add"))
        {
            doc.setTheme(section, m_newName, value);
            if (section == "styles") m_style = m_newName;
            m_newName.clear();
        }
        ImGui::EndDisabled();
    };
    auto mergeKey = [](const std::string& s) { return std::hash<std::string>{}(s) | 1ull; };

    if (ImGui::BeginTabBar("##theme"))
    {
        if (ImGui::BeginTabItem("Colours"))
        {
            if (colors)
                for (const auto& [name, v] : colors->items())
                {
                    ImGui::PushID(name.c_str());
                    nameCell("colors", name);
                    const ImVec4 cv = rgbaVec(ui::parseColor(str(&v)));
                    float c[4] = {cv.x, cv.y, cv.z, cv.w};
                    ImGui::SetNextItemWidth(-30);
                    const bool changed = ImGui::ColorEdit4("##c", c, ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf);
                    const bool alive = removeCell("colors", name);
                    ImGui::PopID();
                    if (changed) doc.setTheme("colors", name, hexOf(vecRgba(c)), mergeKey("colors" + name));
                    if (changed || !alive) break; // the list changed under the loop
                }
            addRow("colors", "#FFFFFF");
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Fonts"))
        {
            const auto files = assetFiles(m_assets->paths.assetsRoot, "fonts", {".ttf", ".otf"});
            if (const UiJson* fonts = key(&theme, "fonts"))
                for (const auto& [name, v] : fonts->items())
                {
                    ImGui::PushID(name.c_str());
                    nameCell("fonts", name);
                    const std::string file = str(key(&v, "file"));
                    ImGui::SetNextItemWidth(170);
                    bool changed = false;
                    UiJson nv = v;
                    if (ImGui::BeginCombo("##file", file.c_str()))
                    {
                        for (const auto& fl : files)
                            if (ImGui::Selectable(fl.c_str(), fl == file)) edit::UiDocument::insertOrdered(nv, "file", fl, edit::UiDocument::KeyOrder::Entry), changed = true;
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                    float size = static_cast<float>(num(key(&v, "size"), 16));
                    ImGui::SetNextItemWidth(-30);
                    if (ImGui::DragFloat("##size", &size, 0.1f, 6.0f, 120.0f, "%.0f px"))
                        edit::UiDocument::insertOrdered(nv, "size", number(std::round(size)), edit::UiDocument::KeyOrder::Entry), changed = true;
                    const bool alive = removeCell("fonts", name);
                    ImGui::PopID();
                    if (changed) doc.setTheme("fonts", name, nv, mergeKey("fonts" + name));
                    if (changed || !alive) break;
                }
            ImGui::TextDisabled("Needs \"body\"; \"icons\" is the icon font.");
            UiJson f = UiJson::object();
            f["file"] = "fonts/AlegreyaSans-Regular.ttf";
            f["size"] = 18;
            addRow("fonts", f);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Images"))
        {
            const auto files = assetFiles(m_assets->paths.assetsRoot, "ui/images", {".png"});
            if (const UiJson* images = key(&theme, "images"))
                for (const auto& [name, v] : images->items())
                {
                    ImGui::PushID(name.c_str());
                    nameCell("images", name);
                    const std::string file = str(key(&v, "file"));
                    UiJson nv = v;
                    bool changed = false;
                    ImGui::SetNextItemWidth(170);
                    if (ImGui::BeginCombo("##file", file.c_str()))
                    {
                        for (const auto& fl : files)
                            if (ImGui::Selectable(fl.c_str(), fl == file)) edit::UiDocument::insertOrdered(nv, "file", fl, edit::UiDocument::KeyOrder::Entry), changed = true;
                        ImGui::EndCombo();
                    }
                    const bool alive = removeCell("images", name);
                    // 9-slice margins: one number, or left, top, right, bottom.
                    const UiJson* sl = key(&v, "slice");
                    const bool four = sl && sl->is_array();
                    ImGui::Indent(142);
                    bool split = four;
                    if (ImGui::Checkbox("per side", &split))
                    {
                        const int m = four ? (*sl)[0].get<int>() : static_cast<int>(num(sl, 0));
                        nv["slice"] = split ? UiJson::array({m, m, m, m}) : UiJson(m);
                        changed = true;
                    }
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(-30);
                    if (four && sl->size() == 4)
                    {
                        int m[4];
                        for (int i = 0; i < 4; ++i) m[i] = (*sl)[static_cast<size_t>(i)].get<int>();
                        if (ImGui::DragInt4("slice", m, 0.2f, 0, 256)) nv["slice"] = UiJson::array({m[0], m[1], m[2], m[3]}), changed = true;
                    }
                    else
                    {
                        int m = static_cast<int>(num(sl, 0));
                        if (ImGui::DragInt("slice", &m, 0.2f, 0, 256)) edit::UiDocument::insertOrdered(nv, "slice", m, edit::UiDocument::KeyOrder::Entry), changed = true;
                    }
                    ImGui::Unindent(142);
                    ImGui::PopID();
                    if (changed) doc.setTheme("images", name, nv, mergeKey("images" + name));
                    if (changed || !alive) break;
                }
            ImGui::TextDisabled("slice: the 9-slice margin in pixels (0 stretches the whole image).");
            UiJson im = UiJson::object();
            im["file"] = "ui/images/panel.png";
            im["slice"] = 8;
            addRow("images", im);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Icons"))
        {
            ImGui::TextDisabled("Aliases: a code point (e9e4) or an RPG Awesome name.");
            if (const UiJson* icons = key(&theme, "icons"))
                for (const auto& [name, v] : icons->items())
                {
                    ImGui::PushID(name.c_str());
                    nameCell("icons", name);
                    std::string val = str(&v);
                    ImGui::SetNextItemWidth(-30);
                    const bool changed = inputString("##v", val, ImGuiInputTextFlags_EnterReturnsTrue);
                    const bool alive = removeCell("icons", name);
                    ImGui::PopID();
                    if (changed) doc.setTheme("icons", name, val);
                    if (changed || !alive) break;
                }
            addRow("icons", "e900");
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Styles"))
        {
            const UiJson* styles = key(&theme, "styles");
            ImGui::BeginChild("stylelist", ImVec2(150, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
            if (styles)
                for (const auto& [name, v] : styles->items())
                    if (ImGui::Selectable(name.c_str(), m_style == name)) m_style = name;
            ImGui::EndChild();
            ImGui::SameLine();
            ImGui::BeginChild("styleedit");
            if (styles && styles->contains(m_style)) drawStyleEditor(m_style);
            else ImGui::TextDisabled("Pick a style.");
            addRow("styles", UiJson::object());
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void UiTool::drawStyleEditor(const std::string& name)
{
    const UiJson& theme = doc.state().theme;
    Fields f;
    f.object = [this, name] { return key(key(&doc.state().theme, "styles"), name); };
    f.set = [this, name](const std::string& k, const UiJson& v, u64 m)
    {
        const UiJson* cur = key(key(&doc.state().theme, "styles"), name);
        UiJson s = cur ? *cur : UiJson::object();
        if (v.is_null()) s.erase(k);
        else edit::UiDocument::insertOrdered(s, k, v, edit::UiDocument::KeyOrder::Style);
        doc.setTheme("styles", name, s, m);
    };
    f.salt = std::hash<std::string>{}("style" + name);
    f.themeColors = key(&theme, "colors");
    ImGui::PushID(name.c_str());
    std::string renamed = name;
    ImGui::SetNextItemWidth(-110);
    if (inputString("Name", renamed, ImGuiInputTextFlags_EnterReturnsTrue) && renamed != name && doc.renameTheme("styles", name, renamed))
    {
        m_style = renamed;
        ImGui::PopID();
        return;
    }
    if (name != "default")
    {
        ImGui::SameLine();
        if (ImGui::SmallButton("Remove"))
        {
            doc.setTheme("styles", name, nullptr);
            ImGui::PopID();
            return;
        }
    }
    ImGui::TextDisabled("Unset fields come from its base (or \"default\").");
    ImGui::PushItemWidth(-110);
    std::vector<std::string> others;
    for (const auto& s : keysOf(key(&theme, "styles")))
        if (s != name) others.push_back(s);
    std::vector<std::string> images = keysOf(key(&theme, "images"));
    images.insert(images.begin(), std::string());
    f.choice("base", "Base", others, "(default)", "Another style this one starts from");
    f.choice("frame", "Frame", images, "(inherit)", "The 9-slice image behind it");
    f.choice("frame_hover", "Frame hover", images, "(inherit)");
    f.choice("frame_pressed", "Frame pressed", images, "(inherit)");
    f.choice("frame_disabled", "Frame disabled", images, "(inherit)");
    f.color("tint", "Frame tint", "(inherit)");
    f.choice("font", "Font", keysOf(key(&theme, "fonts")), "(inherit)");
    f.color("text", "Text", "(inherit)");
    f.color("text_hover", "Text hover", "(inherit)");
    f.color("text_disabled", "Text disabled", "(inherit)");
    f.color("fill", "Fill", "(inherit)");
    f.insets("padding", "Padding", "Left, top, right, bottom");
    ImGui::PopItemWidth();
    // Which screens use it, to know what an edit touches.
    std::string users;
    for (const auto& [file, j] : doc.state().screens)
        if (j.dump().find("\"style\":\"" + name + "\"") != std::string::npos) users += (users.empty() ? "" : ", ") + file;
    ImGui::TextWrapped("Used by: %s", users.empty() ? "(no screen file; maybe code)" : users.c_str());
    ImGui::PopID();
}

} // namespace bq::editor
