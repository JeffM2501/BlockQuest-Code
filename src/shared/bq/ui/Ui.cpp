#include "bq/game/KeyBinds.h"
#include "bq/ui/Ui.h"

#include "bq/render/AtlasPacker.h"
#include "bq/vfs/Vfs.h"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace bq::ui
{

using json = nlohmann::json;

namespace
{

constexpr float kTitleGrab = 30.0f;  // windows: the top strip you drag them by
constexpr float kDragStart = 5.0f;   // pixels before a press on a slot becomes a drag
constexpr double kTooltipDelay = 0.35;
constexpr double kDoubleClick = 0.35;

glm::vec2 vec2Of(const json& j, glm::vec2 fallback)
{
    if (j.is_array() && j.size() == 2 && j[0].is_number() && j[1].is_number()) return {j[0].get<float>(), j[1].get<float>()};
    if (j.is_number()) return {j.get<float>(), j.get<float>()};
    return fallback;
}

Insets insetsOf(const json& j)
{
    if (j.is_number())
    {
        const float v = j.get<float>();
        return {v, v, v, v};
    }
    if (j.is_array() && j.size() == 2) return {j[0].get<float>(), j[1].get<float>(), j[0].get<float>(), j[1].get<float>()};
    if (j.is_array() && j.size() == 4) return {j[0].get<float>(), j[1].get<float>(), j[2].get<float>(), j[3].get<float>()};
    return {};
}

std::optional<NodeType> typeOf(std::string_view s)
{
    static const std::pair<const char*, NodeType> kTypes[] = {{"panel", NodeType::Panel}, {"window", NodeType::Window}, {"label", NodeType::Label},
        {"image", NodeType::Image}, {"icon", NodeType::Icon}, {"button", NodeType::Button}, {"slot", NodeType::Slot}, {"bar", NodeType::Bar},
        {"list", NodeType::List}, {"input", NodeType::TextInput}, {"checkbox", NodeType::Checkbox}, {"spacer", NodeType::Spacer}, {"slider", NodeType::Slider}};
    for (const auto& [n, t] : kTypes)
        if (s == n) return t;
    return std::nullopt;
}

Align alignOf(std::string_view s)
{
    if (s == "center") return Align::Center;
    if (s == "end") return Align::End;
    if (s == "stretch") return Align::Stretch;
    return Align::Start;
}

// Named anchor points ("top_left", "center", "bottom_right", ...) or [x, y].
glm::vec2 anchorOf(const json& j, glm::vec2 fallback)
{
    if (!j.is_string()) return vec2Of(j, fallback);
    const std::string s = j.get<std::string>();
    glm::vec2 a{0.0f};
    if (s.find("right") != std::string::npos) a.x = 1.0f;
    else if (s.find("left") == std::string::npos) a.x = 0.5f;
    if (s.find("bottom") != std::string::npos) a.y = 1.0f;
    else if (s.find("top") == std::string::npos) a.y = 0.5f;
    return a;
}

bool interactive(const Node& n)
{
    switch (n.type)
    {
        case NodeType::Button:
        case NodeType::Slot:
        case NodeType::TextInput:
        case NodeType::Checkbox:
        case NodeType::Slider:
        case NodeType::Window:
        case NodeType::List: return true;
        default: return n.onClick || n.onRightClick || !n.tooltip.empty() || n.tooltipLines;
    }
}

std::unique_ptr<Node> nodeFrom(const json& j, std::string& err)
{
    if (!j.is_object())
    {
        err = "a node must be an object";
        return nullptr;
    }
    auto n = std::make_unique<Node>();
    const auto t = typeOf(j.value("type", std::string("panel")));
    if (!t)
    {
        err = "unknown node type '" + j.value("type", std::string()) + "'";
        return nullptr;
    }
    n->type = *t;
    n->id = j.value("id", std::string());
    n->style = j.value("style", std::string());
    if (j.contains("anchor"))
    {
        n->anchor = anchorOf(j["anchor"], {0, 0});
        n->pivot = n->anchor; // a node anchored bottom-right sits inside the corner by default
    }
    if (j.contains("pivot")) n->pivot = anchorOf(j["pivot"], n->pivot);
    n->offset = vec2Of(j.value("offset", json()), {0, 0});
    n->size = vec2Of(j.value("size", json()), {0, 0});
    const std::string fill = j.value("fill", std::string());
    n->fillW = fill == "w" || fill == "both";
    n->fillH = fill == "h" || fill == "both";
    n->minSize = vec2Of(j.value("min", json()), {0, 0});
    n->maxSize = vec2Of(j.value("max", json()), {0, 0});
    const std::string stack = j.value("stack", std::string());
    n->stack = stack == "row" ? Stack::Row : stack == "column" ? Stack::Column :
                                                                 Stack::None;
    n->spacing = j.value("spacing", 0.0f);
    if (j.contains("padding")) n->padding = insetsOf(j["padding"]);
    n->cross = alignOf(j.value("align", std::string()));
    n->textAlign = alignOf(j.value("text_align", std::string(n->type == NodeType::Button ? "center" : "start")));
    n->scroll = j.value("scroll", n->type == NodeType::List);
    n->text = j.value("text", std::string());
    n->image = j.value("image", std::string());
    n->icon = j.value("icon", std::string());
    n->tooltip = j.value("tooltip", std::string());
    n->color = parseColor(j.value("color", std::string()), 0);
    n->value = j.value("value", 0.0f);
    n->wrap = j.value("wrap", false);
    n->checked = j.value("checked", false);
    n->visible = j.value("visible", true);
    n->enabled = j.value("enabled", true);
    n->draggable = j.value("draggable", n->type == NodeType::Window);
    n->passThrough = j.value("pass_through", false);
    n->fontOverride = j.value("font", std::string());
    // Set from C++ in the game; read here so a dumped tree (dumpScreen) keeps them.
    n->badge = j.value("badge", std::string());
    n->corner = j.value("corner", std::string());
    n->cooldown = j.value("cooldown", 0.0f);
    if (n->type == NodeType::TextInput)
    {
        n->edit.maxBytes = j.value("max_length", 200u);
        n->masked = j.value("masked", false);
    }
    for (const auto& c : j.value("children", json::array()))
    {
        auto child = nodeFrom(c, err);
        if (!child)
        {
            if (!n->id.empty()) err = n->id + ": " + err;
            return nullptr;
        }
        n->add(std::move(child));
    }
    return n;
}

const char* typeName(NodeType t)
{
    static const char* const kNames[] = {"panel", "window", "label", "image", "icon", "button", "slot", "bar", "list", "input", "checkbox", "spacer", "slider"};
    return kNames[static_cast<int>(t)];
}

const char* alignName(Align a)
{
    switch (a)
    {
        case Align::Center: return "center";
        case Align::End: return "end";
        case Align::Stretch: return "stretch";
        default: return "start";
    }
}

std::string hexColor(Color c)
{
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%08X", c);
    return buf;
}

// A node as nodeFrom reads it: what it is now, including what bindings set (text, children).
json nodeJson(const Node& n)
{
    json j = json::object();
    j["type"] = typeName(n.type);
    if (!n.id.empty()) j["id"] = n.id;
    if (!n.style.empty()) j["style"] = n.style;
    auto pair = [](glm::vec2 v) { return json::array({v.x, v.y}); };
    if (n.anchor != glm::vec2(0.0f)) j["anchor"] = pair(n.anchor);
    if (n.pivot != n.anchor) j["pivot"] = pair(n.pivot);
    if (n.offset != glm::vec2(0.0f)) j["offset"] = pair(n.offset);
    if (n.size != glm::vec2(0.0f)) j["size"] = pair(n.size);
    if (n.minSize != glm::vec2(0.0f)) j["min"] = pair(n.minSize);
    if (n.maxSize != glm::vec2(0.0f)) j["max"] = pair(n.maxSize);
    if (n.fillW || n.fillH) j["fill"] = n.fillW && n.fillH ? "both" : n.fillW ? "w" : "h";
    if (n.stack != Stack::None) j["stack"] = n.stack == Stack::Row ? "row" : "column";
    if (n.spacing != 0.0f) j["spacing"] = n.spacing;
    if (n.padding) j["padding"] = json::array({n.padding->l, n.padding->t, n.padding->r, n.padding->b});
    if (n.cross != Align::Start) j["align"] = alignName(n.cross);
    j["text_align"] = alignName(n.textAlign);
    j["scroll"] = n.scroll;
    for (const auto& [k, v] : {std::pair{"text", &n.text}, {"image", &n.image}, {"icon", &n.icon}, {"tooltip", &n.tooltip}, {"badge", &n.badge},
             {"corner", &n.corner}, {"font", &n.fontOverride}})
        if (!v->empty()) j[k] = *v;
    if (n.color) j["color"] = hexColor(n.color);
    if (n.value != 0.0f) j["value"] = n.value;
    if (n.cooldown != 0.0f) j["cooldown"] = n.cooldown;
    if (n.wrap) j["wrap"] = true;
    if (n.checked) j["checked"] = true;
    if (!n.visible) j["visible"] = false;
    if (!n.enabled) j["enabled"] = false;
    if (n.passThrough) j["pass_through"] = true;
    j["draggable"] = n.draggable;
    if (n.type == NodeType::TextInput)
    {
        j["max_length"] = n.edit.maxBytes;
        if (n.masked) j["masked"] = true;
    }
    if (!n.children.empty())
    {
        json kids = json::array();
        for (const auto& c : n.children) kids.push_back(nodeJson(*c));
        j["children"] = std::move(kids);
    }
    return j;
}

} // namespace

Color parseColor(std::string_view s, Color fallback)
{
    if (s.size() != 7 && s.size() != 9) return fallback;
    if (s[0] != '#') return fallback;
    u32 v = 0;
    for (size_t i = 1; i < s.size(); ++i)
    {
        const char c = s[i];
        const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 :
            c >= 'A' && c <= 'F'                                            ? c - 'A' + 10 :
                                                                              -1;
        if (d < 0) return fallback;
        v = (v << 4) | static_cast<u32>(d);
    }
    return s.size() == 7 ? (v << 8) | 0xFF : v;
}

Rect Rect::intersect(const Rect& o) const
{
    const float x0 = std::max(x, o.x), y0 = std::max(y, o.y);
    const float x1 = std::min(x + w, o.x + o.w), y1 = std::min(y + h, o.y + o.h);
    return {x0, y0, std::max(0.0f, x1 - x0), std::max(0.0f, y1 - y0)};
}

Node* Node::add(std::unique_ptr<Node> child)
{
    child->parent = this;
    children.push_back(std::move(child));
    return children.back().get();
}

Node* Node::find(std::string_view want)
{
    if (id == want) return this;
    for (auto& c : children)
        if (Node* f = c->find(want)) return f;
    return nullptr;
}

Ui::Ui()
    : m_keyText([](std::string_view s) { return expandKeys(s, KeyBinds()); })
{
}
Ui::~Ui() = default;

// ---- loading ----------------------------------------------------------------------------------

void Ui::fillKeys(Node& n, const KeyText& now, const KeyText* before)
{
    for (const auto& [text, source] : {std::pair{&n.text, &n.keyText}, {&n.tooltip, &n.keyTooltip}})
    {
        if (!before && source->empty() && text->find("{key:") != std::string::npos) *source = *text;
        else if (source->empty() || (before && *text != (*before)(*source))) continue; // a binding has written its own since
        *text = now(*source);
    }
    for (auto& c : n.children) fillKeys(*c, now, before);
}

void Ui::setKeyText(KeyText f)
{
    for (auto& s : m_screens)
        if (s.root) fillKeys(*s.root, f, &m_keyText);
    m_keyText = std::move(f);
}

bool Ui::parseTheme(const std::string& text, const vfs::Vfs* vfs, std::string& err)
{
    const auto j = json::parse(text, nullptr, false);
    if (!j.is_object())
    {
        err = "theme.json: not a JSON object";
        return false;
    }
    m_atlas.clear();
    m_fonts.clear();
    m_images.clear();
    m_styles.clear();
    m_colors.clear();
    m_icons.clear();
    m_bakedScale = 0.0f;
    try
    {
        const json colors = j.value("colors", json::object()), fonts = j.value("fonts", json::object()), images = j.value("images", json::object()),
                   icons = j.value("icons", json::object());
        for (const auto& [name, c] : colors.items()) m_colors[name] = parseColor(c.get<std::string>());
        for (const auto& [name, f] : fonts.items())
        {
            const std::string file = f.value("file", std::string());
            auto bytes = vfs ? vfs->read("assets:/" + file) : std::nullopt;
            if (!bytes)
            {
                err = "theme.json: font '" + name + "': cannot read " + file;
                return false;
            }
            std::string ferr;
            auto ff = FontFile::load(std::move(*bytes), &ferr);
            if (!ff)
            {
                err = "theme.json: font '" + name + "': " + ferr;
                return false;
            }
            m_fonts[name] = FontDef{ff, f.value("size", 16.0f), nullptr};
        }
        for (const auto& [name, im] : images.items())
        {
            const std::string file = im.value("file", std::string());
            auto bytes = vfs ? vfs->read("assets:/" + file) : std::nullopt;
            std::string perr;
            auto png = bytes ? decodePng(*bytes, name, &perr) : std::nullopt;
            if (!png)
            {
                err = "theme.json: image '" + name + "': cannot load " + file + (perr.empty() ? "" : " (" + perr + ")");
                return false;
            }
            auto r = m_atlas.allocate(png->width, png->height);
            if (!r)
            {
                err = "theme.json: the UI atlas is full at image '" + name + "'";
                return false;
            }
            m_atlas.blitRgba(*r, png->rgba.data());
            Image img{*r, insetsOf(im.value("slice", json(0))), {static_cast<float>(png->width), static_cast<float>(png->height)}};
            if (img.slice.l + img.slice.r > img.size.x || img.slice.t + img.slice.b > img.size.y)
            {
                err = "theme.json: image '" + name + "': slice margins are larger than the image";
                return false;
            }
            m_images[name] = img;
        }
        auto styleFrom = [&](const json& s, const Style& base)
        {
            Style st = base;
            st.frame = s.value("frame", base.frame);
            st.frameHover = s.value("frame_hover", st.frame == base.frame ? base.frameHover : st.frame);
            st.framePressed = s.value("frame_pressed", st.frame == base.frame ? base.framePressed : st.frameHover);
            st.frameDisabled = s.value("frame_disabled", st.frame == base.frame ? base.frameDisabled : st.frame);
            if (s.contains("tint")) st.tint = color(s["tint"].get<std::string>(), parseColor(s["tint"].get<std::string>()));
            st.font = s.value("font", base.font);
            if (s.contains("text")) st.text = color(s["text"].get<std::string>(), parseColor(s["text"].get<std::string>()));
            if (s.contains("text_disabled")) st.textDisabled = color(s["text_disabled"].get<std::string>(), parseColor(s["text_disabled"].get<std::string>()));
            if (s.contains("text_hover")) st.textHover = color(s["text_hover"].get<std::string>(), parseColor(s["text_hover"].get<std::string>()));
            if (s.contains("fill")) st.fill = color(s["fill"].get<std::string>(), parseColor(s["fill"].get<std::string>()));
            if (s.contains("padding")) st.padding = insetsOf(s["padding"]);
            return st;
        };
        const json styles = j.value("styles", json::object());
        const Style base = styles.contains("default") ? styleFrom(styles["default"], Style{}) : Style{};
        m_styles["default"] = base;
        for (const auto& [name, s] : styles.items())
            if (name != "default") m_styles[name] = styleFrom(s, s.contains("base") && m_styles.contains(s["base"].get<std::string>()) ? m_styles[s["base"].get<std::string>()] : base);
        for (const auto& [name, st] : m_styles)
            for (const std::string* img : {&st.frame, &st.frameHover, &st.framePressed, &st.frameDisabled})
                if (!img->empty() && !m_images.contains(*img))
                {
                    err = "theme.json: style '" + name + "' uses unknown image '" + *img + "'";
                    return false;
                }
        for (const auto& [name, cp] : icons.items())
        {
            // A codepoint ("e9c5") or one of RPG Awesome's names ("crossed-swords").
            const u32 v = cp.is_string() ? iconCodepoint(cp.get<std::string>()) : cp.get<u32>();
            if (!v)
            {
                err = "theme.json: icon '" + name + "' is not a codepoint or a known icon name";
                return false;
            }
            m_icons[name] = v;
        }
    }
    catch (const std::exception& e)
    {
        err = std::string("theme.json: ") + e.what();
        return false;
    }
    if (!m_fonts.contains("body"))
    {
        err = "theme.json: needs a 'body' font";
        return false;
    }
    return true;
}

bool Ui::loadFrom(const std::string& themeJson, const std::map<std::string, std::string>& screens, const vfs::Vfs* vfs, std::string* error)
{
    std::string err;
    std::map<std::string, std::pair<bool, int>> keep; // visibility and order survive a reload
    std::map<std::string, glm::vec2> positions = windowPositions();
    for (const auto& s : m_screens) keep[s.name] = {s.visible, s.order};
    if (vfs)
        if (const auto names = vfs->readText("assets:/ui/icons.json"))
        {
            const auto j = json::parse(*names, nullptr, false);
            if (!j.is_object() || !j.contains("icons") || !j["icons"].is_object())
            {
                if (error) *error = "icons.json: expected { \"icons\": { name: \"codepoint\" } }";
                return false;
            }
            m_iconNames.clear();
            for (const auto& [name, cp] : j["icons"].items())
                if (cp.is_string()) m_iconNames[name] = static_cast<u32>(std::stoul(cp.get<std::string>(), nullptr, 16));
        }
    if (!parseTheme(themeJson, vfs, err))
    {
        if (error) *error = err;
        return false;
    }
    std::vector<Screen> loaded;
    for (const auto& [file, text] : screens)
    {
        const auto j = json::parse(text, nullptr, false);
        if (!j.is_object() || !j.contains("root"))
        {
            if (error) *error = file + ": needs a \"root\" node";
            return false;
        }
        Screen s;
        s.name = j.value("name", file);
        s.root = nodeFrom(j["root"], err);
        if (!s.root)
        {
            if (error) *error = file + ": " + err;
            return false;
        }
        fillKeys(*s.root, m_keyText);
        s.visible = j.value("visible", false);
        s.order = j.value("layer", 0) * 1000 + m_nextOrder++;
        if (auto k = keep.find(s.name); k != keep.end()) std::tie(s.visible, s.order) = k->second;
        loaded.push_back(std::move(s));
    }
    m_screens = std::move(loaded);
    m_hover = m_pressed = m_focus = m_dragFrom = m_moving = m_lastClickNode = m_tooltipFor = nullptr;
    m_dragActive = false;
    setWindowPositions(positions);
    rebakeFonts();
    return true;
}

bool Ui::setScreen(const std::string& text, std::string* error)
{
    const auto j = json::parse(text, nullptr, false);
    if (!j.is_object() || !j.contains("root"))
    {
        if (error) *error = "a screen needs a \"root\" node";
        return false;
    }
    std::string err;
    Screen s;
    s.name = j.value("name", std::string());
    s.root = nodeFrom(j["root"], err);
    if (!s.root)
    {
        if (error) *error = err;
        return false;
    }
    fillKeys(*s.root, m_keyText);
    s.visible = j.value("visible", false);
    s.order = j.value("layer", 0) * 1000 + m_nextOrder++;
    for (auto& old : m_screens)
        if (old.name == s.name)
        {
            s.visible = old.visible;
            s.order = j.value("layer", 0) * 1000 + old.order % 1000; // a new layer moves it
            old = std::move(s);
            layout(); // drops pointers into the old tree
            return true;
        }
    m_screens.push_back(std::move(s));
    return true;
}

std::string Ui::dumpScreen(std::string_view name) const
{
    for (const auto& s : m_screens)
        if (s.name == name && s.root)
        {
            json j = json::object();
            j["name"] = s.name;
            j["root"] = nodeJson(*s.root);
            return j.dump(1);
        }
    return {};
}

std::vector<std::string> Ui::screenNames() const
{
    std::vector<std::string> out;
    for (const auto& s : m_screens) out.push_back(s.name);
    return out;
}

bool Ui::load(const vfs::Vfs& vfs, std::string* error)
{
    const auto theme = vfs.readText("assets:/ui/theme.json");
    if (!theme)
    {
        if (error) *error = "missing assets:/ui/theme.json";
        return false;
    }
    std::map<std::string, std::string> screens;
    for (const auto& path : vfs.list("assets:/ui/screens"))
        if (path.ends_with(".json")) screens[path] = vfs.readText(path).value_or("");
    return loadFrom(*theme, screens, &vfs, error);
}

std::unique_ptr<Node> Ui::build(const std::string& text, std::string* error) const
{
    const auto j = json::parse(text, nullptr, false);
    std::string err = "not JSON";
    auto n = j.is_discarded() ? nullptr : nodeFrom(j, err);
    if (!n && error) *error = err;
    if (n) fillKeys(*n, m_keyText);
    return n;
}

std::unique_ptr<Node> Ui::clone(const Node& src) const
{
    auto n = std::make_unique<Node>();
    n->type = src.type;
    n->id = src.id;
    n->style = src.style;
    n->anchor = src.anchor;
    n->pivot = src.pivot;
    n->offset = src.offset;
    n->size = src.size;
    n->fillW = src.fillW;
    n->fillH = src.fillH;
    n->minSize = src.minSize;
    n->maxSize = src.maxSize;
    n->stack = src.stack;
    n->spacing = src.spacing;
    n->padding = src.padding;
    n->cross = src.cross;
    n->textAlign = src.textAlign;
    n->scroll = src.scroll;
    n->text = src.text;
    n->image = src.image;
    n->icon = src.icon;
    n->tooltip = src.tooltip;
    n->keyText = src.keyText;
    n->keyTooltip = src.keyTooltip;
    n->color = src.color;
    n->value = src.value;
    n->wrap = src.wrap;
    n->checked = src.checked;
    n->visible = src.visible;
    n->enabled = src.enabled;
    n->draggable = src.draggable;
    n->passThrough = src.passThrough;
    n->fontOverride = src.fontOverride;
    n->badge = src.badge;
    n->corner = src.corner;
    n->edit.maxBytes = src.edit.maxBytes;
    n->onDraw = src.onDraw;
    for (const auto& c : src.children) n->add(clone(*c));
    return n;
}

// ---- lookups ----------------------------------------------------------------------------------

Ui::Screen* Ui::screenOf(Node* n)
{
    while (n && n->parent) n = n->parent;
    for (auto& s : m_screens)
        if (s.root.get() == n) return &s;
    return nullptr;
}

Node* Ui::screen(std::string_view name)
{
    for (auto& s : m_screens)
        if (s.name == name) return s.root.get();
    return nullptr;
}

void Ui::show(std::string_view name, bool vis)
{
    for (auto& s : m_screens)
        if (s.name == name && s.visible != vis)
        {
            s.visible = vis;
            if (vis) s.order = (s.order / 1000) * 1000 + m_nextOrder++;
            else
            {
                if (m_focus && screenOf(m_focus) == &s) setFocus(nullptr);
                // The mouse isn't on it any more, though it hasn't moved: no tooltip left behind, and
                // a click there reaches the game.
                for (Node** p : {&m_hover, &m_pressed, &m_moving})
                    if (*p && screenOf(*p) == &s) *p = nullptr;
            }
        }
}

bool Ui::visible(std::string_view name)
{
    for (auto& s : m_screens)
        if (s.name == name) return s.visible;
    return false;
}

void Ui::bringToFront(std::string_view name)
{
    for (auto& s : m_screens)
        if (s.name == name) s.order = (s.order / 1000) * 1000 + m_nextOrder++;
}

const Image* Ui::image(std::string_view name) const
{
    auto it = m_images.find(std::string(name));
    return it == m_images.end() ? nullptr : &it->second;
}

FontFace* Ui::font(std::string_view name)
{
    auto it = m_fonts.find(std::string(name));
    if (it == m_fonts.end()) it = m_fonts.find("body");
    if (it == m_fonts.end()) return nullptr;
    if (!it->second.face || m_bakedScale != m_scale) rebakeFonts();
    return it->second.face.get();
}

const Style& Ui::style(std::string_view name) const
{
    if (auto it = m_styles.find(name); it != m_styles.end()) return it->second;
    static const Style kNone;
    auto d = m_styles.find("default");
    return d == m_styles.end() ? kNone : d->second;
}

Color Ui::color(std::string_view name, Color fallback) const
{
    auto it = m_colors.find(name);
    return it == m_colors.end() ? fallback : it->second;
}

u32 Ui::iconCodepoint(std::string_view name) const
{
    if (auto it = m_icons.find(name); it != m_icons.end()) return it->second;
    if (auto it = m_iconNames.find(name); it != m_iconNames.end()) return it->second;
    // "e9c5" style hex works too.
    if (!name.empty() && name.size() <= 6 && name.find_first_not_of("0123456789abcdefABCDEF") == std::string_view::npos)
        return static_cast<u32>(std::stoul(std::string(name), nullptr, 16));
    return 0;
}

void Ui::rebakeFonts()
{
    // New glyphs go into the same atlas; a scale change rebuilds it with the images.
    if (m_bakedScale != 0.0f && m_bakedScale != m_scale)
    {
        std::vector<std::pair<std::string, std::vector<u8>>> imgs;
        for (auto& [name, img] : m_images)
        {
            std::vector<u8> px(static_cast<size_t>(img.rect.w) * img.rect.h * 4);
            for (i32 y = 0; y < img.rect.h; ++y)
                std::copy_n(&m_atlas.pixels()[(static_cast<size_t>(img.rect.y + y) * m_atlas.size() + img.rect.x) * 4], img.rect.w * 4,
                    &px[static_cast<size_t>(y) * img.rect.w * 4]);
            imgs.emplace_back(name, std::move(px));
        }
        m_atlas.clear();
        for (auto& [name, px] : imgs)
        {
            Image& img = m_images[name];
            if (auto r = m_atlas.allocate(img.rect.w, img.rect.h))
            {
                img.rect = *r;
                m_atlas.blitRgba(*r, px.data());
            }
        }
    }
    for (auto& [_, f] : m_fonts) f.face = std::make_unique<FontFace>(f.file, std::round(f.size * m_scale));
    m_bakedScale = m_scale;
}

glm::vec2 Ui::measure(std::string_view fontName, std::string_view text, float wrapWidth)
{
    FontFace* f = font(fontName);
    if (!f) return {0, 0};
    const glm::vec2 m = measureText(*f, text, wrapWidth > 0.0f ? wrapWidth * m_scale : 0.0f);
    return m / m_scale;
}

Insets Ui::paddingOf(const Node& n) const
{
    return n.padding ? *n.padding : style(n.style.empty() ? "default" : n.style).padding;
}

std::map<std::string, glm::vec2> Ui::windowPositions() const
{
    std::map<std::string, glm::vec2> out;
    for (const auto& s : m_screens)
        if (s.root && s.root->type == NodeType::Window && !s.root->id.empty()) out[s.root->id] = s.root->offset;
    return out;
}

void Ui::setWindowPositions(const std::map<std::string, glm::vec2>& p)
{
    for (auto& s : m_screens)
        if (s.root && s.root->type == NodeType::Window)
            if (auto it = p.find(s.root->id); it != p.end()) s.root->offset = it->second;
}

// ---- layout -----------------------------------------------------------------------------------

namespace
{

// A window's top-left corner, moved so the whole window is inside the area; one bigger than the
// area keeps its top-left corner in the area's.
glm::vec2 keepOnScreen(glm::vec2 at, glm::vec2 size, glm::vec2 areaAt, glm::vec2 areaSize)
{
    at.x = std::max(areaAt.x, std::min(at.x, areaAt.x + areaSize.x - size.x));
    at.y = std::max(areaAt.y, std::min(at.y, areaAt.y + areaSize.y - size.y));
    return at;
}

} // namespace

void Ui::setViewport(glm::vec2 physical, float scale)
{
    m_physical = physical;
    m_scale = std::clamp(scale, 0.25f, 4.0f); // below 1 only in the Editor's preview
    m_logical = physical / m_scale;
    if (m_bakedScale != m_scale) rebakeFonts();
}

void Ui::measureNode(Node& n)
{
    for (auto& c : n.children)
        if (c->visible) measureNode(*c);
    const Insets pad = paddingOf(n);
    const Style& st = style(n.style.empty() ? "default" : n.style);
    const std::string& fontName = n.fontOverride.empty() ? st.font : n.fontOverride;
    glm::vec2 content{0.0f};
    switch (n.type)
    {
        case NodeType::Label:
        case NodeType::Button:
        case NodeType::Checkbox:
        {
            const float wrapW = n.wrap ? (n.size.x > 0 ? n.size.x : n.maxSize.x) - pad.l - pad.r : 0.0f;
            content = n.text.empty() ? glm::vec2(0.0f, measure(fontName, "Ag").y) : measure(fontName, n.text, wrapW);
            if (!n.icon.empty())
            {
                const glm::vec2 ic = measure("icons", "\xEE\x80\x80"); // any glyph: the icon font's line box
                content.x += ic.y + (n.text.empty() ? 0.0f : 6.0f);
                content.y = std::max(content.y, ic.y);
            }
            if (n.type == NodeType::Checkbox) content.x += content.y + 6.0f;
            break;
        }
        case NodeType::Icon: content = glm::vec2(measure(n.fontOverride.empty() ? "icons" : n.fontOverride, "\xEE\x80\x80").y); break;
        case NodeType::Image:
            if (const Image* img = image(n.image)) content = img->size;
            break;
        case NodeType::Slot: content = {40.0f - pad.l - pad.r, 40.0f - pad.t - pad.b}; break;
        case NodeType::TextInput: content = {160.0f, measure(fontName, "Ag").y}; break;
        case NodeType::Bar: content = {100.0f, 12.0f}; break;
        case NodeType::Slider: content = {160.0f, 20.0f}; break;
        default: break;
    }
    if (n.stack != Stack::None || n.type == NodeType::Panel || n.type == NodeType::Window || n.type == NodeType::List || n.type == NodeType::Slot)
    {
        glm::vec2 kids{0.0f};
        int count = 0;
        for (auto& c : n.children)
        {
            if (!c->visible) continue;
            const glm::vec2 m{c->fillW && n.stack != Stack::Row ? 0.0f : c->measured.x, c->fillH && n.stack != Stack::Column ? 0.0f : c->measured.y};
            if (n.stack == Stack::Row)
            {
                kids.x += m.x;
                kids.y = std::max(kids.y, m.y);
            }
            else if (n.stack == Stack::Column)
            {
                kids.y += m.y;
                kids.x = std::max(kids.x, m.x);
            }
            else
            {
                kids.x = std::max(kids.x, std::abs(c->offset.x) + m.x);
                kids.y = std::max(kids.y, std::abs(c->offset.y) + m.y);
            }
            ++count;
        }
        if (count > 1 && n.stack == Stack::Row) kids.x += n.spacing * static_cast<float>(count - 1);
        if (count > 1 && n.stack == Stack::Column) kids.y += n.spacing * static_cast<float>(count - 1);
        content = glm::max(content, kids);
    }
    glm::vec2 m = content + glm::vec2(pad.l + pad.r, pad.t + pad.b);
    if (n.size.x > 0) m.x = n.size.x;
    if (n.size.y > 0) m.y = n.size.y;
    if (n.minSize.x > 0) m.x = std::max(m.x, n.minSize.x);
    if (n.minSize.y > 0) m.y = std::max(m.y, n.minSize.y);
    if (n.maxSize.x > 0) m.x = std::min(m.x, n.maxSize.x);
    if (n.maxSize.y > 0) m.y = std::min(m.y, n.maxSize.y);
    if (n.type == NodeType::List && n.size.y <= 0 && n.maxSize.y <= 0) m.y = std::min(m.y, 300.0f);
    n.measured = m;
}

void Ui::arrange(Node& n, const Rect& r)
{
    n.rect = r;
    const Rect inner = r.inset(paddingOf(n));
    std::vector<Node*> kids;
    for (auto& c : n.children)
        if (c->visible) kids.push_back(c.get());
    if (n.stack == Stack::None)
    {
        float contentBottom = 0.0f;
        for (Node* c : kids)
        {
            glm::vec2 size{c->fillW ? inner.w : c->measured.x, c->fillH ? inner.h : c->measured.y};
            if (c->fillW && c->maxSize.x > 0) size.x = std::min(size.x, c->maxSize.x);
            if (c->fillH && c->maxSize.y > 0) size.y = std::min(size.y, c->maxSize.y);
            glm::vec2 at = glm::vec2(inner.x, inner.y) + c->anchor * glm::vec2(inner.w, inner.h) + c->offset - c->pivot * size;
            if (c->type == NodeType::Window) // keep windows on screen
            {
                at = keepOnScreen(at, size, {inner.x, inner.y}, {inner.w, inner.h});
            }
            if (n.scroll) at.y -= n.scrollY;
            arrange(*c, {at.x, at.y, size.x, size.y});
            contentBottom = std::max(contentBottom, at.y + size.y + n.scrollY - inner.y);
        }
        n.contentH = contentBottom;
    }
    else
    {
        const bool row = n.stack == Stack::Row;
        const float mainSpace = row ? inner.w : inner.h;
        float fixed = 0.0f;
        int fills = 0;
        for (Node* c : kids)
        {
            if (row ? c->fillW : c->fillH) ++fills;
            else fixed += row ? c->measured.x : c->measured.y;
        }
        if (kids.size() > 1) fixed += n.spacing * static_cast<float>(kids.size() - 1);
        const float share = fills > 0 && !n.scroll ? std::max(0.0f, mainSpace - fixed) / static_cast<float>(fills) : 0.0f;
        float cursor = row ? inner.x : inner.y - (n.scroll ? n.scrollY : 0.0f);
        float used = 0.0f; // not cursor - start: "scroll to the end" is a huge scrollY, where floats are 64 apart
        for (Node* c : kids)
        {
            const bool fillMain = row ? c->fillW : c->fillH;
            const bool fillCross = row ? c->fillH : c->fillW;
            float main = fillMain ? (n.scroll ? (row ? c->measured.x : c->measured.y) : share) : (row ? c->measured.x : c->measured.y);
            const float crossSpace = row ? inner.h : inner.w;
            float cross = fillCross || n.cross == Align::Stretch ? crossSpace : (row ? c->measured.y : c->measured.x);
            float crossAt = row ? inner.y : inner.x;
            if (n.cross == Align::Center && !fillCross) crossAt += (crossSpace - cross) * 0.5f;
            if (n.cross == Align::End && !fillCross) crossAt += crossSpace - cross;
            const Rect cr = row ? Rect{cursor + c->offset.x, crossAt + c->offset.y, main, cross} : Rect{crossAt + c->offset.x, cursor + c->offset.y, cross, main};
            arrange(*c, cr);
            cursor += main + n.spacing;
            used += main + n.spacing;
        }
        n.contentH = row ? inner.h : used - (kids.empty() ? 0.0f : n.spacing);
    }
    if (n.scroll)
    {
        const float maxScroll = std::max(0.0f, n.contentH - inner.h);
        if (n.scrollY > maxScroll)
        {
            n.scrollY = maxScroll;
            arrange(n, r); // once more with the clamped offset
        }
    }
}

void Ui::layout()
{
    // Bindings rebuild lists by replacing children: drop pointers to nodes that are gone.
    {
        std::vector<const Node*> all;
        std::function<void(const Node&)> walk = [&](const Node& n)
        {
            all.push_back(&n);
            for (const auto& c : n.children) walk(*c);
        };
        for (const auto& s : m_screens)
            if (s.root) walk(*s.root);
        std::sort(all.begin(), all.end());
        auto alive = [&](Node* p)
        { return p && std::binary_search(all.begin(), all.end(), p); };
        for (Node** p : {&m_hover, &m_pressed, &m_focus, &m_dragFrom, &m_moving, &m_lastClickNode, &m_tooltipFor})
            if (*p && !alive(*p)) *p = nullptr;
        if (!m_dragFrom) m_dragActive = false;
    }
    std::stable_sort(m_screens.begin(), m_screens.end(), [](const Screen& a, const Screen& b)
    {
        return a.order < b.order;
    });
    for (auto& s : m_screens)
    {
        if (!s.visible || !s.root) continue;
        measureNode(*s.root);
        // A screen root fills the viewport unless it's a window (then it sits at its own size).
        Node& root = *s.root;
        if (root.type == NodeType::Window)
        {
            const glm::vec2 size = root.measured;
            glm::vec2 at = root.anchor * m_logical + root.offset - root.pivot * size;
            at = keepOnScreen(at, size, {0.0f, 0.0f}, m_logical);
            arrange(root, {at.x, at.y, size.x, size.y});
        }
        else
        {
            arrange(root, {0.0f, 0.0f, m_logical.x, m_logical.y});
        }
    }
}

// ---- input ------------------------------------------------------------------------------------

Node* Ui::hit(Node& n, glm::vec2 p)
{
    if (!n.visible) return nullptr;
    if (n.scroll && !n.rect.contains(p)) return nullptr; // clipped children can't be clicked
    for (auto it = n.children.rbegin(); it != n.children.rend(); ++it)
        if (Node* h = hit(**it, p)) return h;
    if (n.passThrough || !n.rect.contains(p)) return nullptr;
    const bool framed = !n.style.empty() && (!style(n.style).frame.empty() || style(n.style).fill != 0);
    return interactive(n) || ((n.type == NodeType::Panel) && framed) ? &n : nullptr;
}

Node* Ui::hitAll(glm::vec2 p)
{
    for (auto it = m_screens.rbegin(); it != m_screens.rend(); ++it)
        if (it->visible && it->root)
            if (Node* h = hit(*it->root, p)) return h;
    return nullptr;
}

bool Ui::wantsMouse() const { return m_hover != nullptr || m_pressed != nullptr || m_moving != nullptr; }

void Ui::setFocus(Node* n)
{
    if (n && n->type != NodeType::TextInput) n = nullptr;
    m_focus = n;
}

bool Ui::mouseMove(glm::vec2 physical)
{
    const glm::vec2 p = physical / m_scale;
    const glm::vec2 delta = p - m_mouse;
    m_mouse = p;
    if (m_moving)
    {
        // Windows are dragged by moving their offset (their anchor stays).
        m_moving->offset += delta;
        return true;
    }
    if (m_pressed && m_pressed->type == NodeType::Slider)
    {
        slideTo(*m_pressed, p.x);
        return true;
    }
    if (m_pressed && m_pressed->type == NodeType::Slot && !m_dragActive && glm::length(p - m_pressAt) > kDragStart)
    {
        m_dragActive = true;
        m_dragFrom = m_pressed;
    }
    Node* h = hitAll(p);
    if (h != m_hover)
    {
        m_hover = h;
        m_hoverSince = m_now;
    }
    return h != nullptr || m_pressed != nullptr;
}

// The knob is as wide as it is on screen (kKnob), so the ends are reached with it fully inside.
constexpr float kKnob = 10.0f;

void Ui::slideTo(Node& n, float x)
{
    const Rect in = n.rect.inset(paddingOf(n));
    const float v = std::clamp((x - in.x - kKnob * 0.5f) / std::max(1.0f, in.w - kKnob), 0.0f, 1.0f);
    if (v == n.value) return;
    n.value = v;
    if (n.onSlide) n.onSlide(v);
}

bool Ui::mouseButton(int button, bool down)
{
    Node* h = hitAll(m_mouse);
    if (button == 1)
    {
        if (down && h && h->enabled && h->onRightClick)
        {
            h->onRightClick();
            return true;
        }
        return h != nullptr;
    }
    if (button != 0) return h != nullptr;
    if (down)
    {
        m_pressed = h;
        m_pressAt = m_mouse;
        setFocus(h && h->type == NodeType::TextInput && h->enabled ? h : nullptr);
        if (h)
        {
            if (Screen* s = screenOf(h)) s->order = (s->order / 1000) * 1000 + m_nextOrder++;
            if (h->type == NodeType::Slider && h->enabled) slideTo(*h, m_mouse.x);
            // Dragging a window by its title strip (or any non-interactive part of it).
            Node* win = h;
            while (win && win->type != NodeType::Window) win = win->parent;
            if (win && win->draggable && (h == win || (h->type == NodeType::Panel)) && m_mouse.y < win->rect.y + kTitleGrab) m_moving = win;
        }
        return h != nullptr;
    }
    // Release.
    Node* pressed = m_pressed;
    m_pressed = nullptr;
    m_moving = nullptr;
    if (m_dragActive)
    {
        m_dragActive = false;
        Node* from = m_dragFrom;
        m_dragFrom = nullptr;
        if (h && h != from && h->enabled && h->onDrop && from) h->onDrop(*from);
        return true;
    }
    if (pressed && pressed == h && h->enabled)
    {
        if (h->type == NodeType::Checkbox)
        {
            h->checked = !h->checked;
            if (h->onChange) h->onChange(h->checked ? "1" : "0");
        }
        const bool dbl = m_lastClickNode == h && m_now - m_lastClick < kDoubleClick;
        m_lastClickNode = h;
        m_lastClick = m_now;
        if (onActivate && (h->type == NodeType::Checkbox || h->onClick || (dbl && h->onDoubleClick))) onActivate(*h);
        if (dbl && h->onDoubleClick) h->onDoubleClick();
        else if (h->onClick) h->onClick();
    }
    return h != nullptr || pressed != nullptr;
}

bool Ui::mouseWheel(float dy)
{
    for (Node* n = hitAll(m_mouse); n; n = n->parent)
        if (n->scroll)
        {
            n->scrollY = std::max(0.0f, n->scrollY - dy * 40.0f);
            return true;
        }
    return m_hover != nullptr;
}

bool Ui::key(const KeyEvent& k)
{
    if (!m_focus) return false;
    TextEdit& e = m_focus->edit;
    const std::string before = e.text();
    switch (k.key)
    {
        case Key::Enter:
            if (m_focus->onSubmit) m_focus->onSubmit(e.text());
            break;
        case Key::Escape: setFocus(nullptr); return true;
        case Key::Backspace: e.backspace(k.ctrl); break;
        case Key::Delete: e.del(k.ctrl); break;
        case Key::Left: e.left(k.shift, k.ctrl); break;
        case Key::Right: e.right(k.shift, k.ctrl); break;
        case Key::Home: e.home(k.shift); break;
        case Key::End: e.end(k.shift); break;
        case Key::A:
            if (k.ctrl) e.selectAll();
            break;
        case Key::C:
            if (k.ctrl && setClipboard && e.hasSelection() && !m_focus->masked) setClipboard(std::string(e.selection()));
            break;
        case Key::X:
            if (k.ctrl && setClipboard && e.hasSelection() && !m_focus->masked) setClipboard(e.cut());
            break;
        case Key::V:
            if (k.ctrl && getClipboard) e.insert(getClipboard());
            break;
        default: break;
    }
    if (m_focus && e.text() != before && m_focus->onChange) m_focus->onChange(e.text());
    return true; // a focused input owns the keyboard
}

bool Ui::text(std::string_view utf8)
{
    if (!m_focus) return false;
    m_focus->edit.insert(utf8);
    if (m_focus->onChange) m_focus->onChange(m_focus->edit.text());
    return true;
}

// ---- drawing ----------------------------------------------------------------------------------

void Ui::pushClip(DrawList& out, const Rect& r)
{
    const IRect c{static_cast<i32>(std::floor(r.x * m_scale)), static_cast<i32>(std::floor(r.y * m_scale)), static_cast<i32>(std::ceil(r.w * m_scale)),
        static_cast<i32>(std::ceil(r.h * m_scale))};
    if (!out.commands.empty())
    {
        DrawCommand& last = out.commands.back();
        if (last.clip.x == c.x && last.clip.y == c.y && last.clip.w == c.w && last.clip.h == c.h) return;
        if (last.count == 0)
        {
            last.clip = c;
            return;
        }
    }
    out.commands.push_back({static_cast<u32>(out.vertices.size()), 0, c});
}

void Ui::quad(DrawList& out, const Rect& r, float u0, float v0, float u1, float v1, Color c)
{
    if (r.w <= 0 || r.h <= 0) return;
    if (out.commands.empty()) pushClip(out, {0, 0, m_logical.x, m_logical.y});
    const float x0 = r.x * m_scale, y0 = r.y * m_scale, x1 = (r.x + r.w) * m_scale, y1 = (r.y + r.h) * m_scale;
    const DrawVertex v[6] = {{x0, y0, u0, v0, c}, {x1, y0, u1, v0, c}, {x1, y1, u1, v1, c}, {x0, y0, u0, v0, c}, {x1, y1, u1, v1, c}, {x0, y1, u0, v1, c}};
    out.vertices.insert(out.vertices.end(), std::begin(v), std::end(v));
    out.commands.back().count += 6;
}

void Ui::drawRect(DrawList& out, const Rect& r, Color c)
{
    const IRect w = m_atlas.white();
    const float s = static_cast<float>(m_atlas.size());
    const float u = (static_cast<float>(w.x) + 1.0f) / s, v = (static_cast<float>(w.y) + 1.0f) / s;
    quad(out, r, u, v, u, v, c);
}

// An icon colour that reads on a dark slot: dark item colours (coal, iron) are lifted towards
// grey, keeping their hue and alpha.
Color iconTint(Color c)
{
    const float r = static_cast<float>(c >> 24), g = static_cast<float>((c >> 16) & 0xFF), b = static_cast<float>((c >> 8) & 0xFF);
    const float lum = 0.299f * r + 0.587f * g + 0.114f * b;
    constexpr float kMin = 120.0f;
    if (lum >= kMin) return c;
    const float t = (kMin - lum) / (255.0f - lum);
    auto mix = [&](float v)
    { return static_cast<u32>(std::clamp(v + (255.0f - v) * t, 0.0f, 255.0f)); };
    return mix(r) << 24 | mix(g) << 16 | mix(b) << 8 | (c & 0xFFu);
}

void Ui::drawTriangle(DrawList& out, glm::vec2 a, glm::vec2 b, glm::vec2 c, Color color)
{
    if (out.commands.empty()) pushClip(out, {0, 0, m_logical.x, m_logical.y});
    const IRect w = m_atlas.white();
    const float s = static_cast<float>(m_atlas.size());
    const float u = (static_cast<float>(w.x) + 1.0f) / s, v = (static_cast<float>(w.y) + 1.0f) / s;
    for (const glm::vec2 p : {a, b, c}) out.vertices.push_back({p.x * m_scale, p.y * m_scale, u, v, color});
    out.commands.back().count += 3;
}

bool Ui::setImagePixels(const std::string& name, i32 w, i32 h, const u8* rgba)
{
    auto it = m_images.find(name);
    if (it == m_images.end() || it->second.rect.w != w || it->second.rect.h != h)
    {
        const auto r = m_atlas.allocate(w, h);
        if (!r) return false;
        it = m_images.insert_or_assign(name, Image{*r, {}, {static_cast<float>(w), static_cast<float>(h)}}).first;
    }
    m_atlas.blitRgba(it->second.rect, rgba);
    return true;
}

void Ui::drawFrame(DrawList& out, std::string_view name, const Rect& r, Color tint)
{
    const Image* img = image(name);
    if (!img) return;
    const float s = static_cast<float>(m_atlas.size());
    const float ax = static_cast<float>(img->rect.x), ay = static_cast<float>(img->rect.y);
    const Insets& sl = img->slice;
    if (sl.l + sl.r + sl.t + sl.b <= 0.0f)
    {
        quad(out, r, ax / s, ay / s, (ax + img->size.x) / s, (ay + img->size.y) / s, tint);
        return;
    }
    // 9-slice: corners keep their size (in logical pixels), edges and centre stretch.
    const float xs[4] = {r.x, r.x + sl.l, r.x + r.w - sl.r, r.x + r.w};
    const float ys[4] = {r.y, r.y + sl.t, r.y + r.h - sl.b, r.y + r.h};
    const float us[4] = {ax, ax + sl.l, ax + img->size.x - sl.r, ax + img->size.x};
    const float vs[4] = {ay, ay + sl.t, ay + img->size.y - sl.b, ay + img->size.y};
    for (int yi = 0; yi < 3; ++yi)
        for (int xi = 0; xi < 3; ++xi)
            quad(out, {xs[xi], ys[yi], xs[xi + 1] - xs[xi], ys[yi + 1] - ys[yi]}, us[xi] / s, vs[yi] / s, us[xi + 1] / s, vs[yi + 1] / s, tint);
}

void Ui::drawImage(DrawList& out, std::string_view name, const Rect& r, Color tint) { drawFrame(out, name, r, tint); }

void Ui::drawGlyphs(DrawList& out, FontFace& face, glm::vec2 pen, std::string_view text, Color color)
{
    const float s = static_cast<float>(m_atlas.size());
    float x = pen.x * m_scale;
    const float baseline = std::round((pen.y) * m_scale + face.ascent());
    u32 prev = 0;
    for (size_t i = 0; i < text.size();)
    {
        const u32 cp = decodeUtf8(text, i);
        if (cp == '\n') continue;
        if (prev) x += face.kerning(prev, cp);
        const Glyph& g = face.glyph(cp, m_atlas);
        if (g.rect.w > 0)
        {
            const float gx = std::round(x + g.offset.x), gy = baseline + g.offset.y;
            const Rect r{gx / m_scale, gy / m_scale, static_cast<float>(g.rect.w) / m_scale, static_cast<float>(g.rect.h) / m_scale};
            quad(out, r, static_cast<float>(g.rect.x) / s, static_cast<float>(g.rect.y) / s, static_cast<float>(g.rect.x + g.rect.w) / s,
                static_cast<float>(g.rect.y + g.rect.h) / s, color);
        }
        x += g.advance;
        prev = cp;
    }
}

void Ui::drawText(DrawList& out, const std::string& fontName, glm::vec2 at, std::string_view text, Color color, Align align)
{
    FontFace* f = font(fontName);
    if (!f) return;
    const float w = f->width(text) / m_scale;
    if (align == Align::Center) at.x -= w * 0.5f;
    if (align == Align::End) at.x -= w;
    drawGlyphs(out, *f, at, text, color);
}

void Ui::drawNode(DrawList& out, Node& n, const Rect& clip, double time)
{
    if (!n.visible) return;
    const Rect visibleR = n.rect.intersect(clip);
    if (visibleR.w <= 0 || visibleR.h <= 0) return;
    const Style& st = style(n.style.empty() ? "default" : n.style);
    const bool hovered = &n == m_hover && n.enabled;
    const bool pressed = &n == m_pressed && hovered;
    // Frame.
    std::string_view frame = st.frame;
    if (!n.enabled && !st.frameDisabled.empty()) frame = st.frameDisabled;
    else if (pressed && !st.framePressed.empty()) frame = st.framePressed;
    else if (hovered && !st.frameHover.empty()) frame = st.frameHover;
    if (!frame.empty()) drawFrame(out, frame, n.rect, st.tint);
    else if (st.fill && n.type != NodeType::Bar) drawRect(out, n.rect, st.fill);
    if (n.type == NodeType::Slot)
    {
        // The item's picture (Stage 7: drawn from its model) or icon in its colour (or a colour
        // swatch with its initials when it has neither), the stack count, an upgrade badge, a
        // cooldown shade.
        const Rect in = n.rect.inset({n.rect.w * 0.16f, n.rect.h * 0.16f, n.rect.w * 0.16f, n.rect.h * 0.16f});
        const Image* picture = n.image.empty() ? nullptr : image(n.image);
        const u32 cp = picture || n.icon.empty() ? 0 : iconCodepoint(n.icon);
        FontFace* iconFace = cp ? (font("slot_icon") ? font("slot_icon") : font("icons")) : nullptr;
        if (picture)
        {
            if (n.color) drawRect(out, n.rect.inset({3, 3, 3, 3}), (n.color & 0xFFFFFF00u) | 0x2Cu);
            if (n.checked) drawRect(out, n.rect.inset({2, 2, 2, 2}), color("slot_selected", 0xD4AF3740));
            drawImage(out, n.image, n.rect.inset({n.rect.w * 0.08f, n.rect.h * 0.08f, n.rect.w * 0.08f, n.rect.h * 0.08f}));
        }
        else if (cp && iconFace)
        {
            const Color tint = n.color ? iconTint(n.color) : st.text;
            const u32 alpha = tint & 0xFFu;
            if (n.color) drawRect(out, n.rect.inset({3, 3, 3, 3}), (n.color & 0xFFFFFF00u) | (alpha * 0x2Cu / 0xFFu));
            if (n.checked) drawRect(out, n.rect.inset({2, 2, 2, 2}), color("slot_selected", 0xD4AF3740));
            // Centred on the glyph's own box (icon fonts don't sit on the text baseline).
            const Glyph& g = iconFace->glyph(cp, m_atlas);
            const glm::vec2 c{(n.rect.x + n.rect.w * 0.5f) * m_scale, (n.rect.y + n.rect.h * 0.5f) * m_scale};
            const glm::vec2 pen{(c.x - g.offset.x - static_cast<float>(g.rect.w) * 0.5f) / m_scale,
                (c.y - g.offset.y - static_cast<float>(g.rect.h) * 0.5f - iconFace->ascent()) / m_scale};
            std::string str;
            appendUtf8(str, cp);
            drawGlyphs(out, *iconFace, pen + glm::vec2(1.5f, 1.5f), str, alpha * 0xC0u / 0xFFu);
            drawGlyphs(out, *iconFace, pen, str, tint);
        }
        else
        {
            if (n.color) drawRect(out, in, n.color);
            if (n.checked) drawRect(out, n.rect.inset({2, 2, 2, 2}), color("slot_selected", 0xD4AF3740));
            if (!n.text.empty())
            {
                FontFace* f = font("small");
                if (f) drawGlyphs(out, *f, {in.x + 2.0f, in.y + 1.0f}, n.text, n.color ? 0x000000D0 : st.textDisabled);
            }
        }
        if (!n.badge.empty()) drawText(out, "small", {n.rect.x + n.rect.w - 3.0f, n.rect.y + 1.0f}, n.badge, color("gold", 0xD4AF37FF), Align::End);
        if (!n.corner.empty())
        {
            const float lh = font("small") ? font("small")->lineHeight() / m_scale : 14.0f;
            drawText(out, "small", {n.rect.x + n.rect.w - 3.0f + 1.0f, n.rect.y + n.rect.h - lh - 1.0f}, n.corner, 0x000000C0, Align::End);
            drawText(out, "small", {n.rect.x + n.rect.w - 3.0f, n.rect.y + n.rect.h - lh - 2.0f}, n.corner, 0xFFFFFFFF, Align::End);
        }
        if (n.cooldown > 0.0f) drawRect(out, {n.rect.x, n.rect.y + n.rect.h * (1.0f - n.cooldown), n.rect.w, n.rect.h * n.cooldown}, 0x000000A0);
        if (!n.enabled) drawRect(out, n.rect, 0x00000070);
    }

    const Insets pad = paddingOf(n);
    const Rect inner = n.rect.inset(pad);
    const std::string& fontName = n.fontOverride.empty() ? st.font : n.fontOverride;
    const Color textColor = n.color ? n.color : !n.enabled ? st.textDisabled :
        (hovered && st.textHover)                          ? st.textHover :
                                                             st.text;
    FontFace* face = font(fontName);
    switch (n.type)
    {
        case NodeType::Bar:
        {
            const float v = std::clamp(n.value, 0.0f, 1.0f);
            const Rect fill{inner.x, inner.y, inner.w * v, inner.h};
            if (image("bar_fill")) drawFrame(out, "bar_fill", fill, n.color ? n.color : (st.fill ? st.fill : 0xC0392BFF));
            else drawRect(out, fill, n.color ? n.color : (st.fill ? st.fill : 0xC0392BFF));
            if (!n.text.empty() && face)
            {
                const glm::vec2 at{inner.x + inner.w * 0.5f, inner.y + (inner.h - face->lineHeight() / m_scale) * 0.5f};
                drawText(out, fontName, at + glm::vec2(1.0f, 1.0f), n.text, 0x000000C0, Align::Center);
                drawText(out, fontName, at, n.text, st.text, Align::Center);
            }
            break;
        }
        case NodeType::Slider:
        {
            const float v = std::clamp(n.value, 0.0f, 1.0f);
            const float mid = inner.y + inner.h * 0.5f, x = inner.x + v * (inner.w - kKnob);
            const Color gold = n.color ? n.color : color("gold", 0xD4AF37FF);
            const Rect track{inner.x, mid - 5.0f, inner.w, 10.0f};
            if (image("bar_back")) drawFrame(out, "bar_back", track, 0xFFFFFFFF);
            else drawRect(out, track, 0x00000080);
            drawRect(out, {inner.x + 2.0f, mid - 2.0f, x - inner.x, 4.0f}, (gold & 0xFFFFFF00u) | (n.enabled ? 0xB0u : 0x50u));
            drawRect(out, {x, mid - 9.0f, kKnob, 18.0f}, 0x1A1510FF);
            drawRect(out, {x + 1.0f, mid - 8.0f, kKnob - 2.0f, 16.0f}, !n.enabled ? 0x6A6050FF : (hovered || &n == m_pressed) ? 0xF2D27AFF : gold);
            break;
        }
        case NodeType::Image:
            if (!n.image.empty()) drawImage(out, n.image, inner, n.color ? n.color : 0xFFFFFFFF);
            break;
        case NodeType::Icon:
        {
            FontFace* icons = font(n.fontOverride.empty() ? "icons" : n.fontOverride);
            const u32 cp = iconCodepoint(n.icon);
            if (icons && cp)
            {
                std::string s;
                appendUtf8(s, cp);
                const float w = icons->width(s) / m_scale, h = icons->lineHeight() / m_scale;
                drawGlyphs(out, *icons, {inner.x + (inner.w - w) * 0.5f, inner.y + (inner.h - h) * 0.5f}, s, n.color ? n.color : st.text);
            }
            break;
        }
        case NodeType::Label:
        case NodeType::Button:
        case NodeType::Checkbox:
        case NodeType::TextInput:
        {
            if (!face) break;
            float x = inner.x;
            const float lh = face->lineHeight() / m_scale;
            if (n.type == NodeType::Checkbox)
            {
                const Rect box{x, inner.y + (inner.h - lh) * 0.5f + 2.0f, lh - 4.0f, lh - 4.0f};
                if (image("checkbox")) drawFrame(out, n.checked ? "checkbox_on" : "checkbox", box, 0xFFFFFFFF);
                else
                {
                    drawRect(out, box, 0x00000080);
                    if (n.checked) drawRect(out, box.inset({3, 3, 3, 3}), color("gold", 0xD4AF37FF));
                }
                x += lh + 6.0f;
            }
            if (!n.icon.empty())
            {
                FontFace* icons = font("icons");
                const u32 cp = iconCodepoint(n.icon);
                if (icons && cp)
                {
                    std::string s;
                    appendUtf8(s, cp);
                    const float ih = icons->lineHeight() / m_scale;
                    float ix = x;
                    if (n.text.empty()) ix = inner.x + (inner.w - icons->width(s) / m_scale) * 0.5f;
                    drawGlyphs(out, *icons, {ix, inner.y + (inner.h - ih) * 0.5f}, s, textColor);
                    x += ih + 6.0f;
                }
            }
            if (n.type == NodeType::TextInput)
            {
                pushClip(out, inner.intersect(clip));
                const std::string& raw = n.edit.text();
                auto countChars = [](std::string_view sv)
                {
                    size_t count = 0;
                    for (unsigned char c : sv)
                        if ((c & 0xC0u) != 0x80u) ++count;
                    return count;
                };
                std::string maskedStorage;
                if (n.masked) maskedStorage.assign(countChars(raw), '*');
                const std::string& t = n.masked ? maskedStorage : raw;
                const size_t caretOff = n.masked ? countChars(std::string_view(raw).substr(0, n.edit.caret())) : n.edit.caret();
                const float y = inner.y + (inner.h - lh) * 0.5f;
                const float scroll = std::max(0.0f, face->width(std::string_view(t).substr(0, caretOff)) / m_scale - inner.w + 4.0f);
                if (n.edit.hasSelection())
                {
                    const size_t selStart = n.masked ? countChars(std::string_view(raw).substr(0, n.edit.selectionStart())) : n.edit.selectionStart();
                    const size_t selLen = n.masked ? countChars(n.edit.selection()) : n.edit.selection().size();
                    const std::string_view sel = std::string_view(t).substr(selStart, selLen);
                    const float sx = face->width(std::string_view(t).substr(0, selStart)) / m_scale, sw = face->width(sel) / m_scale;
                    drawRect(out, {x + sx - scroll, y, sw, lh}, color("selection", 0x4A7BD080));
                }
                if (raw.empty() && &n != m_focus && !n.text.empty()) drawGlyphs(out, *face, {x, y}, n.text, st.textDisabled); // placeholder
                else drawGlyphs(out, *face, {x - scroll, y}, t, textColor);
                if (&n == m_focus && std::fmod(time, 1.0) < 0.6)
                    drawRect(out, {x - scroll + face->width(std::string_view(t).substr(0, caretOff)) / m_scale, y + 2.0f, 1.5f, lh - 4.0f}, textColor);
                pushClip(out, clip);
                break;
            }
            if (n.text.empty()) break;
            const float wrapW = n.wrap ? inner.w * m_scale : 0.0f;
            const auto lines = wrapText(*face, n.text, wrapW);
            float y = inner.y + (n.type == NodeType::Label && n.wrap ? 0.0f : (inner.h - lh * static_cast<float>(lines.size())) * 0.5f);
            for (const auto& l : lines)
            {
                const std::string_view part = std::string_view(n.text).substr(l.begin, l.end - l.begin);
                const float w = l.width / m_scale;
                const float avail = inner.x + inner.w - x;
                float lx = x;
                if (n.textAlign == Align::Center) lx = x + (avail - w) * 0.5f;
                if (n.textAlign == Align::End) lx = x + avail - w;
                drawGlyphs(out, *face, {lx, y}, part, textColor);
                y += lh;
            }
            break;
        }
        default: break;
    }
    if (n.onDraw) n.onDraw(out, inner);
    // Children (lists clip theirs).
    const Rect childClip = n.scroll ? inner.intersect(clip) : clip;
    if (n.scroll) pushClip(out, childClip);
    for (auto& c : n.children) drawNode(out, *c, childClip, time);
    if (n.scroll)
    {
        pushClip(out, clip);
        if (n.contentH > inner.h + 0.5f) // scroll thumb
        {
            const float frac = inner.h / n.contentH;
            const float th = std::max(16.0f, inner.h * frac);
            const float ty = inner.y + (inner.h - th) * (n.scrollY / std::max(1.0f, n.contentH - inner.h));
            drawRect(out, {inner.x + inner.w - 3.0f, ty, 3.0f, th}, color("scroll", 0xD4AF3790));
        }
    }
}

void Ui::draw(DrawList& out, double time)
{
    m_now = time;
    out.clear();
    const Rect all{0.0f, 0.0f, m_logical.x, m_logical.y};
    pushClip(out, all);
    if (worldLayer) worldLayer(out);
    pushClip(out, all);
    for (auto& s : m_screens)
        if (s.visible && s.root) drawNode(out, *s.root, all, time);

    // The slot being dragged follows the cursor.
    if (m_dragActive && m_dragFrom)
    {
        const Rect saved = m_dragFrom->rect;
        arrange(*m_dragFrom, {m_mouse.x - saved.w * 0.5f, m_mouse.y - saved.h * 0.5f, saved.w, saved.h});
        Node* hoverSaved = m_hover;
        m_hover = nullptr;
        drawNode(out, *m_dragFrom, all, time);
        m_hover = hoverSaved;
        arrange(*m_dragFrom, saved);
    }

    // Tooltip.
    if (m_hover && !m_pressed && time - m_hoverSince >= kTooltipDelay && (!m_hover->tooltip.empty() || m_hover->tooltipLines))
    {
        std::vector<std::string> lines = m_hover->tooltipLines ? m_hover->tooltipLines() : std::vector<std::string>{};
        if (lines.empty() && !m_hover->tooltip.empty()) lines.push_back(m_hover->tooltip);
        if (!lines.empty())
        {
            const Style& ts = style("tooltip");
            FontFace* f = font(ts.font);
            if (f)
            {
                const float lh = f->lineHeight() / m_scale;
                float w = 0.0f;
                for (const auto& l : lines) w = std::max(w, f->width(l) / m_scale);
                const Insets p = ts.padding;
                Rect r{m_mouse.x + 16.0f, m_mouse.y + 16.0f, w + p.l + p.r, lh * static_cast<float>(lines.size()) + p.t + p.b};
                if (r.x + r.w > m_logical.x) r.x = m_mouse.x - r.w - 8.0f;
                if (r.y + r.h > m_logical.y) r.y = m_logical.y - r.h;
                if (!ts.frame.empty()) drawFrame(out, ts.frame, r, ts.tint);
                else drawRect(out, r, ts.fill ? ts.fill : 0x101010E0);
                float y = r.y + p.t;
                for (size_t i = 0; i < lines.size(); ++i)
                {
                    drawGlyphs(out, *f, {r.x + p.l, y}, lines[i], i == 0 ? color("tooltip_title", ts.text) : ts.text);
                    y += lh;
                }
            }
        }
    }
    while (!out.commands.empty() && out.commands.back().count == 0) out.commands.pop_back();
}

} // namespace bq::ui
