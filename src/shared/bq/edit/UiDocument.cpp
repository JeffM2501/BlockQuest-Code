#include "bq/edit/UiDocument.h"
#include "bq/edit/VfxDocument.h"

#include <algorithm>
#include <cctype>
#include <functional>

namespace bq::edit
{

namespace
{

constexpr size_t kLineWidth = 120;

const std::vector<std::string>& orderOf(UiDocument::KeyOrder order)
{
    static const std::vector<std::string> node = {"id", "type", "style", "anchor", "pivot", "offset", "size", "min", "max", "fill", "stack",
        "spacing", "align", "padding", "scroll", "text", "wrap", "text_align", "font", "color", "icon", "image", "value", "tooltip",
        "max_length", "checked", "visible", "enabled", "pass_through", "draggable"};
    static const std::vector<std::string> style = {"base", "frame", "frame_hover", "frame_pressed", "frame_disabled", "tint", "padding",
        "font", "text", "text_hover", "text_disabled", "fill"};
    static const std::vector<std::string> theme = {"fonts", "colors", "images", "icons", "styles"};
    static const std::vector<std::string> screen = {"name", "layer", "visible", "root"};
    static const std::vector<std::string> entry = {"file", "size", "slice"};
    switch (order)
    {
        case UiDocument::KeyOrder::Style: return style;
        case UiDocument::KeyOrder::Theme: return theme;
        case UiDocument::KeyOrder::Screen: return screen;
        case UiDocument::KeyOrder::Entry: return entry;
        default: return node;
    }
}

std::string quoted(const std::string& k) { return UiJson(k).dump(-1, ' ', false, UiJson::error_handler_t::replace); }

// "k": v items laid out from column `col`: on one line when they fit, else wrapped with the
// continuation lines indented to `wrapIndent`. Returns the text and the column it ends at.
std::string wrapItems(const std::vector<std::string>& items, size_t& col, size_t wrapIndent)
{
    std::string out;
    for (size_t i = 0; i < items.size(); ++i)
    {
        const std::string& it = items[i];
        if (i > 0)
        {
            out += ",";
            ++col;
            if (col + 1 + it.size() > kLineWidth)
            {
                out += "\n" + std::string(wrapIndent, ' ');
                col = wrapIndent;
            }
            else
            {
                out += " ";
                ++col;
            }
        }
        out += it;
        col += it.size();
    }
    return out;
}

// One node starting at column `col`, its children one per line at `indent` + 2.
std::string formatNode(const UiJson& n, size_t indent, size_t col)
{
    if (!n.is_object()) return vfxInline(n);
    std::vector<std::string> items;
    const UiJson* children = nullptr;
    for (const auto& [k, v] : n.items())
    {
        if (k == "children" && v.is_array() && !v.empty())
        {
            children = &v;
            continue;
        }
        items.push_back(quoted(k) + ": " + vfxInline(v));
    }
    if (children) items.push_back("\"children\": ["); // wrapped like the other keys
    std::string out = "{ ";
    col += 2;
    out += wrapItems(items, col, indent + 2);
    if (!children)
    {
        out += items.empty() ? "}" : " }";
        return out;
    }
    out += "\n";
    for (size_t i = 0; i < children->size(); ++i)
    {
        out += std::string(indent + 2, ' ') + formatNode((*children)[i], indent + 2, indent + 2);
        out += i + 1 < children->size() ? ",\n" : " ] }";
    }
    return out;
}

bool plainName(const std::string& s)
{
    if (s.empty() || s == kUiThemeFile) return false;
    return std::all_of(s.begin(), s.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-'; });
}

} // namespace

// ---- load and files ----------------------------------------------------------------------------

bool UiDocument::load(const std::string& themeText, const std::map<std::string, std::string>& screenTexts, std::string* error)
{
    UiSet set;
    set.theme = UiJson::parse(themeText, nullptr, false);
    if (set.theme.is_discarded() || !set.theme.is_object())
    {
        if (error) *error = "theme.json: not a JSON object";
        return false;
    }
    for (const auto& [file, text] : screenTexts)
    {
        auto j = UiJson::parse(text, nullptr, false);
        if (j.is_discarded() || !j.is_object() || !j.contains("root"))
        {
            if (error) *error = file + ".json: not a screen (needs a \"root\" node)";
            return false;
        }
        set.screens[file] = std::move(j);
    }
    reset(std::move(set));
    m_saved.clear();
    m_saved[kUiThemeFile] = fileText(kUiThemeFile);
    for (const auto& [file, j] : state().screens) m_saved[file] = fileText(file);
    return true;
}

std::string UiDocument::fileText(const std::string& file) const
{
    if (file == kUiThemeFile) return formatTheme(state().theme);
    auto it = state().screens.find(file);
    return it == state().screens.end() ? std::string() : formatScreen(it->second);
}

bool UiDocument::fileChanged(const std::string& file) const
{
    auto it = m_saved.find(file);
    return it == m_saved.end() || it->second != fileText(file);
}

std::vector<std::string> UiDocument::changedFiles() const
{
    std::vector<std::string> out;
    if (fileChanged(kUiThemeFile)) out.push_back(kUiThemeFile);
    for (const auto& [file, j] : state().screens)
        if (fileChanged(file)) out.push_back(file);
    return out;
}

void UiDocument::markFileSaved(const std::string& file)
{
    m_saved[file] = fileText(file);
    if (changedFiles().empty()) markSaved();
}

std::string UiDocument::formatScreen(const UiJson& j)
{
    if (!j.is_object()) return j.dump() + "\n";
    std::string out = "{\n";
    size_t i = 0;
    for (const auto& [k, v] : j.items())
    {
        const std::string head = "  " + quoted(k) + ": ";
        out += head + (k == "root" ? formatNode(v, 2, head.size()) : vfxInline(v));
        out += ++i < j.size() ? ",\n" : "\n";
    }
    return out + "}\n";
}

std::string UiDocument::formatTheme(const UiJson& j)
{
    if (!j.is_object()) return j.dump() + "\n";
    std::string out = "{\n";
    size_t i = 0;
    for (const auto& [section, entries] : j.items())
    {
        out += "  " + quoted(section) + ": ";
        if (!entries.is_object() || entries.empty()) out += vfxInline(entries);
        else if (section == "icons")
        { // name: code point, packed into lines
            std::vector<std::string> items;
            for (const auto& [k, v] : entries.items()) items.push_back(quoted(k) + ": " + vfxInline(v));
            size_t col = 4;
            out += "{\n    " + wrapItems(items, col, 4) + "\n  }";
        }
        else
        { // one entry a line, the values lined up
            size_t width = 0;
            for (const auto& [k, v] : entries.items()) width = std::max(width, quoted(k).size() + 1);
            out += "{\n";
            size_t n = 0;
            for (const auto& [k, v] : entries.items())
            {
                std::string head = "    " + quoted(k) + ":";
                head += std::string(4 + width + 1 - head.size(), ' ');
                std::string value;
                if (v.is_object() && !v.empty())
                {
                    std::vector<std::string> items;
                    for (const auto& [vk, vv] : v.items()) items.push_back(quoted(vk) + ": " + vfxInline(vv));
                    size_t col = head.size() + 2;
                    value = "{ " + wrapItems(items, col, head.size() + 2) + " }";
                }
                else value = vfxInline(v);
                out += head + value + (++n < entries.size() ? ",\n" : "\n");
            }
            out += "  }";
        }
        out += ++i < j.size() ? ",\n" : "\n";
    }
    return out + "}\n";
}

// ---- screens -----------------------------------------------------------------------------------

const UiJson* UiDocument::screen(const std::string& file) const
{
    auto it = state().screens.find(file);
    return it == state().screens.end() ? nullptr : &it->second;
}

bool UiDocument::addScreen(const std::string& file)
{
    if (!plainName(file) || screen(file)) return false;
    UiJson j = UiJson::object();
    j["name"] = file;
    j["layer"] = 2;
    UiJson root = UiJson::object();
    root["id"] = file;
    root["type"] = "window";
    root["style"] = "window";
    root["anchor"] = "center";
    UiJson body = UiJson::object();
    body["type"] = "panel";
    body["stack"] = "column";
    body["spacing"] = 8;
    UiJson title = UiJson::object();
    title["type"] = "label";
    title["style"] = "title";
    title["text"] = file;
    body["children"] = UiJson::array({title});
    root["children"] = UiJson::array({body});
    j["root"] = root;
    edit("Add screen " + file).screens[file] = std::move(j);
    return true;
}

bool UiDocument::setScreenKey(const std::string& file, const std::string& key, const UiJson& value, u64 mergeKey)
{
    const UiJson* s = screen(file);
    if (!s || key == "root") return false;
    auto it = s->find(key);
    if (value.is_null() ? it == s->end() : (it != s->end() && *it == value)) return false;
    UiJson& j = edit("Set " + key, mergeKey).screens[file];
    if (value.is_null()) j.erase(key);
    else insertOrdered(j, key, value, KeyOrder::Screen);
    return true;
}

// ---- nodes -------------------------------------------------------------------------------------

UiJson* UiDocument::nodeIn(UiJson& screen, const NodePath& path)
{
    if (!screen.is_object() || !screen.contains("root")) return nullptr;
    UiJson* n = &screen["root"];
    for (int i : path)
    {
        if (!n->is_object()) return nullptr;
        auto it = n->find("children");
        if (it == n->end() || !it->is_array() || i < 0 || static_cast<size_t>(i) >= it->size()) return nullptr;
        n = &(*it)[static_cast<size_t>(i)];
    }
    return n;
}

const UiJson* UiDocument::node(const std::string& file, const NodePath& path) const
{
    const UiJson* s = screen(file);
    return s ? nodeIn(const_cast<UiJson&>(*s), path) : nullptr;
}

bool UiDocument::setKey(const std::string& file, const NodePath& path, const std::string& key, const UiJson& value, u64 mergeKey)
{
    const UiJson* n = node(file, path);
    if (!n || !n->is_object() || key == "children") return false;
    auto it = n->find(key);
    if (value.is_null() ? it == n->end() : (it != n->end() && *it == value)) return false;
    UiJson* m = nodeIn(edit("Set " + key, mergeKey).screens[file], path);
    if (value.is_null()) m->erase(key);
    else insertOrdered(*m, key, value);
    return true;
}

bool UiDocument::replaceNode(const std::string& file, const NodePath& path, const UiJson& value, const std::string& label)
{
    const UiJson* n = node(file, path);
    if (!n || !value.is_object() || *n == value) return false;
    *nodeIn(edit(label).screens[file], path) = value;
    return true;
}

NodePath UiDocument::insertNode(const std::string& file, const NodePath& parent, int index, const UiJson& value, const std::string& label)
{
    const UiJson* p = node(file, parent);
    if (!p || !p->is_object() || !value.is_object()) return {};
    const auto it = p->find("children");
    const int count = it != p->end() && it->is_array() ? static_cast<int>(it->size()) : 0;
    if (index < 0 || index > count) index = count;
    UiJson* m = nodeIn(edit(label).screens[file], parent);
    if (!m->contains("children") || !(*m)["children"].is_array()) insertOrdered(*m, "children", UiJson::array());
    auto& kids = (*m)["children"];
    kids.insert(kids.begin() + index, value);
    NodePath out = parent;
    out.push_back(index);
    return out;
}

bool UiDocument::removeNode(const std::string& file, const NodePath& path)
{
    if (path.empty() || !node(file, path)) return false; // the root stays
    NodePath parent(path.begin(), path.end() - 1);
    UiJson* p = nodeIn(edit("Delete node").screens[file], parent);
    auto& kids = (*p)["children"];
    kids.erase(kids.begin() + path.back());
    if (kids.empty()) p->erase("children");
    return true;
}

NodePath UiDocument::moveNode(const std::string& file, const NodePath& path, const NodePath& parent, int index)
{
    const UiJson* n = node(file, path);
    const UiJson* p = node(file, parent);
    if (path.empty() || !n || !p) return {};
    if (parent.size() >= path.size() && std::equal(path.begin(), path.end(), parent.begin())) return {}; // into itself
    const UiJson moved = *n;
    // Where the new parent ends up once the node has left its old place.
    NodePath target = parent;
    const NodePath oldParent(path.begin(), path.end() - 1);
    if (target.size() > oldParent.size() && std::equal(oldParent.begin(), oldParent.end(), target.begin()) &&
        target[oldParent.size()] > path.back())
        --target[oldParent.size()];
    if (target == oldParent && index > path.back()) --index;
    if (target == oldParent && index == path.back()) return path;
    UiSet& s = edit("Move node");
    UiJson* op = nodeIn(s.screens[file], oldParent);
    auto& oldKids = (*op)["children"];
    oldKids.erase(oldKids.begin() + path.back());
    if (oldKids.empty()) op->erase("children");
    UiJson* np = nodeIn(s.screens[file], target);
    if (!np->contains("children") || !(*np)["children"].is_array()) insertOrdered(*np, "children", UiJson::array());
    auto& kids = (*np)["children"];
    if (index < 0 || index > static_cast<int>(kids.size())) index = static_cast<int>(kids.size());
    kids.insert(kids.begin() + index, moved);
    target.push_back(index);
    return target;
}

NodePath UiDocument::duplicateNode(const std::string& file, const NodePath& path)
{
    const UiJson* n = node(file, path);
    if (path.empty() || !n) return {};
    UiJson copy = *n;
    // Ids name one node: the copy gets a fresh one.
    std::function<void(UiJson&)> strip = [&](UiJson& j)
    {
        if (!j.is_object()) return;
        if (auto it = j.find("id"); it != j.end() && it->is_string()) *it = it->get<std::string>() + "_copy";
        if (auto it = j.find("children"); it != j.end() && it->is_array())
            for (auto& c : *it) strip(c);
    };
    strip(copy);
    return insertNode(file, NodePath(path.begin(), path.end() - 1), path.back() + 1, copy, "Duplicate node");
}

// ---- theme -------------------------------------------------------------------------------------

bool UiDocument::setTheme(const std::string& section, const std::string& name, const UiJson& value, u64 mergeKey)
{
    const UiJson& t = state().theme;
    const auto sec = t.find(section);
    const UiJson* cur = nullptr;
    if (sec != t.end() && sec->is_object())
        if (auto it = sec->find(name); it != sec->end()) cur = &*it;
    if (value.is_null() ? cur == nullptr : (cur && *cur == value)) return false;
    UiJson& theme = edit((value.is_null() ? "Remove " : "Set ") + section + " " + name, mergeKey).theme;
    if (!theme.contains(section) || !theme[section].is_object()) insertOrdered(theme, section, UiJson::object(), KeyOrder::Theme);
    UiJson& s = theme[section];
    if (value.is_null()) s.erase(name);
    else if (s.contains(name)) s[name] = value;
    else s[name] = value; // new entries go last
    return true;
}

bool UiDocument::renameTheme(const std::string& section, const std::string& from, const std::string& to)
{
    const UiJson& t = state().theme;
    const auto sec = t.find(section);
    if (to.empty() || from == to || sec == t.end() || !sec->is_object() || !sec->contains(from) || sec->contains(to)) return false;
    UiJson& s = edit("Rename " + from).theme[section];
    UiJson renamed = UiJson::object();
    for (auto& [k, v] : s.items()) renamed[k == from ? to : k] = std::move(v);
    s = std::move(renamed);
    return true;
}

void UiDocument::insertOrdered(UiJson& obj, const std::string& key, const UiJson& value, KeyOrder order)
{
    if (!obj.is_object()) return;
    if (auto it = obj.find(key); it != obj.end())
    {
        *it = value;
        return;
    }
    const auto& keys = orderOf(order);
    auto rank = [&](const std::string& k) -> size_t
    {
        if (k == "children") return keys.size() + 1; // always last
        auto it = std::find(keys.begin(), keys.end(), k);
        return it == keys.end() ? keys.size() : static_cast<size_t>(it - keys.begin());
    };
    const size_t r = rank(key);
    UiJson out = UiJson::object();
    bool placed = false;
    for (auto& [k, v] : obj.items())
    {
        if (!placed && rank(k) > r)
        {
            out[key] = value;
            placed = true;
        }
        out[k] = std::move(v);
    }
    if (!placed) out[key] = value;
    obj = std::move(out);
}

} // namespace bq::edit
