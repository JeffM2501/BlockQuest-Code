#pragma once
// The game UI (Stage 6B, docs/GAME_UI.md, ADR-0025): a retained tree of nodes laid out from JSON
// screens (assets:/ui/screens) and styled by a theme (assets:/ui/theme.json). Behaviour is bound
// from C++ by node id. Everything here is GPU- and SDL-free: the client feeds it input and draws
// the DrawList it produces, so layout, input and text are unit-tested.
#include "bq/core/Types.h"
#include "bq/ui/Font.h"
#include "bq/ui/TextEdit.h"

#include <glm/vec2.hpp>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace bq::vfs
{
class Vfs;
}

namespace bq::ui
{

using Color = u32; // RGBA, 0xRRGGBBAA

struct Insets
{
    float l = 0, t = 0, r = 0, b = 0;
};

struct Rect
{
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(glm::vec2 p) const { return p.x >= x && p.y >= y && p.x < x + w && p.y < y + h; }
    Rect inset(const Insets& i) const { return {x + i.l, y + i.t, std::max(0.0f, w - i.l - i.r), std::max(0.0f, h - i.t - i.b)}; }
    Rect intersect(const Rect& o) const;
};

enum class NodeType : u8 { Panel, Window, Label, Image, Icon, Button, Slot, Bar, List, TextInput, Checkbox, Spacer, Slider };
enum class Stack : u8 { None, Row, Column };
enum class Align : u8 { Start, Center, End, Stretch };

// A named look from the theme. Unset fields fall back to the theme's "default" style.
struct Style
{
    std::string frame, frameHover, framePressed, frameDisabled; // image names (9-slice)
    Color tint = 0xFFFFFFFF;
    std::string font = "body";
    Color text = 0xFFFFFFFF, textDisabled = 0x888888FF, textHover = 0;
    Insets padding;
    Color fill = 0; // bars: the filled part; panels: a flat colour when there's no frame
};

struct DrawList;

// Lifts dark colours towards grey so an icon drawn in them reads on a dark slot.
Color iconTint(Color c);

struct Image
{
    IRect rect;     // in the atlas
    Insets slice;   // 9-slice margins in pixels (0: stretch the whole image)
    glm::vec2 size{0.0f};
};

struct Node
{
    // Identity and look.
    NodeType type = NodeType::Panel;
    std::string id, style;
    // Layout (logical pixels).
    glm::vec2 anchor{0.0f}, pivot{0.0f}, offset{0.0f};
    glm::vec2 size{0.0f};          // <= 0: from the content
    bool fillW = false, fillH = false;
    glm::vec2 minSize{0.0f}, maxSize{0.0f};
    Stack stack = Stack::None;
    float spacing = 0.0f;
    std::optional<Insets> padding; // overrides the style's
    Align cross = Align::Start;    // stacks: children across the main axis
    Align textAlign = Align::Start;
    bool scroll = false;           // lists: children scroll vertically
    // Content.
    std::string text, image, icon, tooltip;
    std::string keyText, keyTooltip; // text and tooltip as the file has them, where they name a key (Ui::setKeyText)
    std::string badge, corner;     // slots: top-right (upgrade "+2") and bottom-right (stack count)
    float cooldown = 0.0f;         // slots: 0..1 of a cooldown sweep still to go
    Color color = 0;               // overrides the style's text / fill colour (0 = style)
    float value = 0.0f;            // bars and sliders 0..1
    bool wrap = false, checked = false, visible = true, enabled = true;
    bool masked = false;           // text inputs: draw '*' per character instead of plaintext
    bool draggable = false;        // windows: drag by the title area
    bool passThrough = false;      // never takes the mouse (HUD overlays)
    std::string fontOverride;
    // Behaviour (bound from C++).
    std::function<void()> onClick, onRightClick, onDoubleClick;
    std::function<void(const std::string&)> onSubmit, onChange; // text inputs (checkboxes: "1" / "0")
    std::function<void(float)> onSlide;                         // sliders: while dragged, 0..1
    std::function<void(Node& from)> onDrop;                    // slots: something dragged onto this
    std::function<std::vector<std::string>()> tooltipLines;    // rich tooltips, built on hover
    std::function<void(DrawList&, const Rect&)> onDraw;        // extra drawing over the content (the minimap's markers)
    i32 user = 0;                  // free for bindings (slot refs, list indices)
    std::string userText;
    // Runtime.
    Rect rect;
    glm::vec2 measured{0.0f};
    float scrollY = 0.0f, contentH = 0.0f;
    TextEdit edit;                 // text inputs
    Node* parent = nullptr;
    std::vector<std::unique_ptr<Node>> children;

    Node* add(std::unique_ptr<Node> child);
    Node* find(std::string_view id);
    void clearChildren() { children.clear(); }
};

struct DrawVertex
{
    float x, y, u, v;
    Color color;
};
struct DrawCommand
{
    u32 first = 0, count = 0; // vertex range (triangles)
    IRect clip;               // scissor in physical pixels
};
struct DrawList
{
    std::vector<DrawVertex> vertices;
    std::vector<DrawCommand> commands;
    void clear()
    {
        vertices.clear();
        commands.clear();
    }
};

enum class Key : u8 { None, Enter, Escape, Tab, Backspace, Delete, Left, Right, Up, Down, Home, End, A, C, V, X };
struct KeyEvent
{
    Key key = Key::None;
    bool shift = false, ctrl = false;
};

class Ui
{
public:
    Ui();
    ~Ui();

    // Loads the theme, fonts, images and every screen. Errors name the file. On a reload the
    // screens' visibility and window positions are kept.
    bool load(const vfs::Vfs& vfs, std::string* error = nullptr);
    // Theme and screens from strings (tests).
    bool loadFrom(const std::string& themeJson, const std::map<std::string, std::string>& screenJson, const vfs::Vfs* vfs,
        std::string* error = nullptr);

    // Screens: each is a root node, drawn in `order` (later on top). Hidden screens take no input.
    Node* screen(std::string_view name);
    void show(std::string_view name, bool visible);
    bool visible(std::string_view name);
    void toggle(std::string_view name) { show(name, !visible(name)); }
    void bringToFront(std::string_view name);
    // Adds a screen from its JSON text, or replaces the one with the same name (keeping its
    // visibility and order). The Editor's UI tab rebuilds the screen it edits this way.
    bool setScreen(const std::string& screenJson, std::string* error = nullptr);
    std::vector<std::string> screenNames() const;
    // A screen as it is now, bindings' changes included (text, generated children), as screen
    // JSON. The client writes these with --ui-dump for the Editor's preview (sample data).
    std::string dumpScreen(std::string_view name) const;
    // Builds a node subtree from a JSON object (list rows from templates).
    std::unique_ptr<Node> build(const std::string& json, std::string* error = nullptr) const;
    std::unique_ptr<Node> clone(const Node& n) const;

    // Window size in physical pixels and the UI scale (fonts are re-baked when it changes).
    void setViewport(glm::vec2 physical, float scale);
    float scale() const { return m_scale; }
    glm::vec2 logicalSize() const { return m_logical; }
    void layout();

    // Input (logical = physical / scale is done here). Each returns true if the UI used it.
    bool mouseMove(glm::vec2 physical);
    bool mouseButton(int button, bool down); // 0 left, 1 right
    bool mouseWheel(float dy);
    bool key(const KeyEvent& k);
    bool text(std::string_view utf8);
    bool wantsMouse() const;     // the cursor is over UI (or dragging)
    bool wantsKeyboard() const { return m_focus != nullptr; }
    Node* focus() const { return m_focus; }
    Node* hovered() const { return m_hover; } // the node under the cursor, if any
    void setFocus(Node* n);
    // Fills in the player's keys: texts and tooltips of the screens may say {key:inventory}
    // (docs/SETTINGS.md#keys). Call it again when the keys change. Without it they read as the defaults.
    using KeyText = std::function<std::string(std::string_view)>;
    void setKeyText(KeyText f);
    std::function<std::string()> getClipboard;
    std::function<void(const std::string&)> setClipboard;
    // Called when a click activates a node (a button, checkbox or anything with onClick): the
    // client plays the click sound here.
    std::function<void(const Node&)> onActivate;
    // Dragging (slots): what's being dragged, for drawing it under the cursor.
    Node* dragging() const { return m_dragActive ? m_dragFrom : nullptr; }

    void draw(DrawList& out, double time);
    // Drawn before every screen (under the windows): world-anchored text such as combat numbers.
    std::function<void(DrawList&)> worldLayer;
    // Extra drawing for the HUD layer (floating text, bars in the world), in logical pixels.
    void drawText(DrawList& out, const std::string& font, glm::vec2 at, std::string_view text, Color color, Align align = Align::Start);
    void drawRect(DrawList& out, const Rect& r, Color color);
    void drawImage(DrawList& out, std::string_view image, const Rect& r, Color tint = 0xFFFFFFFF);
    void drawTriangle(DrawList& out, glm::vec2 a, glm::vec2 b, glm::vec2 c, Color color);
    // An image whose pixels the game paints (the minimap): made on first use, rewritten in place
    // after that. A theme reload forgets it (image() returns null until it's set again).
    bool setImagePixels(const std::string& name, i32 w, i32 h, const u8* rgba);

    Atlas& atlas() { return m_atlas; }
    const Image* image(std::string_view name) const;
    FontFace* font(std::string_view name);
    const Style& style(std::string_view name) const;
    Color color(std::string_view name, Color fallback = 0xFFFFFFFF) const;
    // An icon by name: the theme's aliases, then RPG Awesome's names (icons.json), then hex ("e9c5").
    // 0 if unknown.
    u32 iconCodepoint(std::string_view name) const;
    bool hasIcon(std::string_view name) const { return iconCodepoint(name) != 0; }
    glm::vec2 measure(std::string_view font, std::string_view text, float wrapWidth = 0.0f);

    // Window positions the player moved (saved / restored by the client).
    std::map<std::string, glm::vec2> windowPositions() const;
    void setWindowPositions(const std::map<std::string, glm::vec2>& p);

private:
    struct FontDef
    {
        std::shared_ptr<FontFile> file;
        float size = 16.0f;
        std::unique_ptr<FontFace> face; // baked at size * scale
    };
    struct Screen
    {
        std::string name;
        std::unique_ptr<Node> root;
        bool visible = false;
        int order = 0;
    };

    void measureNode(Node& n);
    void arrange(Node& n, const Rect& r);
    void drawNode(DrawList& out, Node& n, const Rect& clip, double time);
    void drawFrame(DrawList& out, std::string_view image, const Rect& r, Color tint);
    void drawGlyphs(DrawList& out, FontFace& face, glm::vec2 penLogical, std::string_view text, Color color);
    void quad(DrawList& out, const Rect& r, float u0, float v0, float u1, float v1, Color c);
    void pushClip(DrawList& out, const Rect& logical);
    Node* hit(Node& n, glm::vec2 p);
    Node* hitAll(glm::vec2 p);
    Screen* screenOf(Node* n);
    static void fillKeys(Node& n, const KeyText& now, const KeyText* before = nullptr);
    void slideTo(Node& n, float x); // a slider follows the cursor
    Insets paddingOf(const Node& n) const;
    void rebakeFonts();
    bool parseTheme(const std::string& json, const vfs::Vfs* vfs, std::string& err);

    KeyText m_keyText;
    Atlas m_atlas{2048};
    std::map<std::string, FontDef> m_fonts;
    std::map<std::string, Image> m_images;
    std::map<std::string, Style, std::less<>> m_styles;
    std::map<std::string, Color, std::less<>> m_colors;
    std::map<std::string, u32, std::less<>> m_icons;     // the theme's own names (aliases)
    std::map<std::string, u32, std::less<>> m_iconNames; // RPG Awesome's names (assets:/ui/icons.json)
    std::vector<Screen> m_screens;
    int m_nextOrder = 1;
    glm::vec2 m_physical{1280, 720}, m_logical{1280, 720};
    float m_scale = 1.0f, m_bakedScale = 0.0f;
    glm::vec2 m_mouse{-1.0f};
    Node* m_hover = nullptr;
    Node* m_pressed = nullptr;
    Node* m_focus = nullptr;
    Node* m_dragFrom = nullptr;
    Node* m_moving = nullptr; // a window being dragged
    glm::vec2 m_pressAt{0.0f}, m_moveGrab{0.0f};
    bool m_dragActive = false;
    double m_hoverSince = 0.0, m_now = 0.0, m_lastClick = -1.0;
    Node* m_lastClickNode = nullptr;
    Node* m_tooltipFor = nullptr;
};

Color parseColor(std::string_view s, Color fallback = 0xFFFFFFFF);

} // namespace bq::ui
