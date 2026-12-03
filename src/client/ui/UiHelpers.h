#pragma once
// Small builders for UI nodes made in code (list rows, menus); the screens' fixed layout lives in
// assets/ui/screens/*.json (docs/GAME_UI.md).
#include "bq/ui/Ui.h"

#include <functional>
#include <memory>
#include <string>

namespace bq::client::uih
{

inline std::unique_ptr<ui::Node> node(ui::NodeType t, std::string style = {})
{
    auto n = std::make_unique<ui::Node>();
    n->type = t;
    n->style = std::move(style);
    return n;
}

inline std::unique_ptr<ui::Node> label(std::string text, std::string style = {}, ui::Color color = 0)
{
    auto n = node(ui::NodeType::Label, std::move(style));
    n->text = std::move(text);
    n->color = color;
    return n;
}

inline std::unique_ptr<ui::Node> wrapped(std::string text, float width, std::string style = {})
{
    auto n = label(std::move(text), std::move(style));
    n->wrap = true;
    n->size.x = width;
    return n;
}

inline std::unique_ptr<ui::Node> button(std::string text, std::function<void()> onClick, std::string style = "button")
{
    auto n = node(ui::NodeType::Button, std::move(style));
    n->text = std::move(text);
    n->textAlign = ui::Align::Center;
    n->onClick = std::move(onClick);
    return n;
}

inline std::unique_ptr<ui::Node> stack(ui::Stack s, float spacing = 6.0f, ui::Align cross = ui::Align::Start)
{
    auto n = node(ui::NodeType::Panel);
    n->stack = s;
    n->spacing = spacing;
    n->cross = cross;
    n->padding = ui::Insets{};
    return n;
}

inline std::unique_ptr<ui::Node> row(float spacing = 6.0f) { return stack(ui::Stack::Row, spacing, ui::Align::Center); }
inline std::unique_ptr<ui::Node> column(float spacing = 4.0f) { return stack(ui::Stack::Column, spacing); }

inline std::unique_ptr<ui::Node> bar(float value, ui::Color color, std::string text, glm::vec2 size)
{
    auto n = node(ui::NodeType::Bar, "bar");
    n->value = value;
    n->color = color;
    n->text = std::move(text);
    n->size = size;
    return n;
}

// Replaces a node's children only when `key` changed (rebuilding every frame would lose hover).
inline bool changed(ui::Node& n, const std::string& key)
{
    if (n.userText == key) return false;
    n.userText = key;
    n.clearChildren();
    return true;
}

} // namespace bq::client::uih
