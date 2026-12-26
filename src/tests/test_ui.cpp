// Stage 6B game UI (docs/GAME_UI.md): text, layout, input, data and drawing, all without a GPU.
#include <doctest.h>

#include "bq/game/GameContent.h"
#include "bq/items/ActionBar.h"
#include "bq/ui/Minimap.h"
#include "bq/ui/SoftRaster.h"
#include "bq/ui/Ui.h"
#include "bq/vfs/AssetSystem.h"

#include <glm/geometric.hpp>

using namespace bq;
using namespace bq::ui;

namespace
{

vfs::AssetSystem& assets()
{
    static vfs::AssetSystem a;
    static bool ready = vfs::initAssetSystem(a, CommandLine{}, nullptr, vfs::AssetMode::Loose);
    REQUIRE(ready);
    return a;
}

// A small theme over the real fonts and one real image.
const char* kTheme = R"({
  "fonts": { "body": { "file": "fonts/AlegreyaSans-Regular.ttf", "size": 20 }, "small": { "file": "fonts/AlegreyaSans-Regular.ttf", "size": 14 },
             "icons": { "file": "fonts/rpgawesome.ttf", "size": 20 } },
  "colors": { "gold": "#D4AF37" },
  "images": { "panel": { "file": "ui/images/panel.png", "slice": 8 } },
  "icons": { "sword": "e946" },
  "styles": { "default": { "font": "body" }, "panel": { "frame": "panel", "padding": 10 }, "tooltip": { "frame": "panel", "padding": 4, "font": "small" } }
})";

Ui& loadTest(Ui& ui, const std::string& screen)
{
    std::string err;
    REQUIRE_MESSAGE(ui.loadFrom(kTheme, {{"test.json", screen}}, &assets().vfs, &err), err);
    ui.setViewport({800, 600}, 1.0f);
    ui.show("test", true);
    ui.layout();
    return ui;
}

} // namespace

TEST_CASE("UI text: UTF-8, the edit model")
{
    std::string s;
    appendUtf8(s, 0x41);
    appendUtf8(s, 0xE9);
    appendUtf8(s, 0x20AC);
    appendUtf8(s, 0x1F600);
    size_t i = 0;
    CHECK(decodeUtf8(s, i) == 0x41);
    CHECK(decodeUtf8(s, i) == 0xE9);
    CHECK(decodeUtf8(s, i) == 0x20AC);
    CHECK(decodeUtf8(s, i) == 0x1F600);
    CHECK(i == s.size());
    std::string bad = "\xC3";
    i = 0;
    CHECK(decodeUtf8(bad, i) == 0xFFFD);

    TextEdit e;
    e.maxBytes = 10;
    e.insert("hello");
    e.insert(" world!"); // stops at 10 bytes
    CHECK(e.text() == "hello worl");
    e.left(false, true);
    CHECK(e.caret() == 6);
    e.backspace(true);
    CHECK(e.text() == "worl");
    e.end(false);
    e.left(true);
    e.left(true);
    CHECK(e.selection() == "rl");
    e.insert("\xC3\xA9"); // é replaces the selection
    CHECK(e.text() == "wo\xC3\xA9");
    e.backspace();
    CHECK(e.text() == "wo"); // a whole character, never half
    e.selectAll();
    CHECK(e.cut() == "wo");
    CHECK(e.text().empty());
    e.insert("a\x01"
             "b");
    CHECK(e.text() == "ab"); // control characters are dropped
    e.maxBytes = 3;
    e.end(false);
    e.insert("\xC3\xA9"); // would split the character at the limit
    CHECK(e.text() == "ab");
}

TEST_CASE("UI text: fonts measure and wrap")
{
    auto bytes = assets().vfs.read("assets:/fonts/AlegreyaSans-Regular.ttf");
    REQUIRE(bytes);
    auto file = FontFile::load(std::move(*bytes));
    REQUIRE(file);
    FontFace face(file, 20.0f);
    CHECK(face.lineHeight() > 18.0f);
    CHECK(face.ascent() > 0.0f);
    CHECK(face.descent() < 0.0f);
    const float hello = face.width("Hello");
    CHECK(hello > 30.0f);
    CHECK(face.width("Hello Hello") > hello * 2.0f);
    // Wrapping at spaces, then inside a word that's too long alone.
    const auto lines = wrapText(face, "one two three four five six", face.width("one two three") + 1.0f);
    REQUIRE(lines.size() >= 2);
    CHECK(lines[0].end - lines[0].begin == std::string_view("one two three").size());
    const auto longWord = wrapText(face, "abcdefghijklmnopqrstuvwxyz", face.width("abcdef"));
    CHECK(longWord.size() > 3);
    CHECK(wrapText(face, "a\n\nb", 0.0f).size() == 3);
    const glm::vec2 m = measureText(face, "x\ny", 0.0f);
    CHECK(m.y == doctest::Approx(face.lineHeight() * 2.0f));
    Atlas atlas(256);
    const Glyph& g = face.glyph('A', atlas);
    CHECK(g.rect.w > 0);
    CHECK(g.advance > 0.0f);
    CHECK(face.glyph(' ', atlas).rect.w == 0);
    CHECK(FontFile::load({1, 2, 3}) == nullptr);
}

TEST_CASE("UI layout: anchors, stacks, fill, padding, min / max, scroll")
{
    Ui ui;
    loadTest(ui, R"({ "name": "test", "root": { "type": "panel", "children": [
        { "id": "corner", "type": "panel", "anchor": "bottom_right", "size": [100, 50] },
        { "id": "centre", "type": "panel", "anchor": "center", "size": [200, 100] },
        { "id": "col", "type": "panel", "style": "panel", "offset": [20, 30], "stack": "column", "spacing": 5, "children": [
          { "id": "a", "type": "spacer", "size": [80, 20] },
          { "id": "b", "type": "spacer", "size": [40, 30] },
          { "id": "row", "type": "panel", "stack": "row", "spacing": 4, "size": [200, 0], "children": [
            { "id": "r1", "type": "spacer", "size": [30, 10] },
            { "id": "r2", "type": "spacer", "fill": "w", "size": [0, 10] },
            { "id": "r3", "type": "spacer", "size": [30, 10] } ] } ] },
        { "id": "min", "type": "panel", "offset": [0, 400], "min": [60, 60], "max": [70, 0] },
        { "id": "list", "type": "list", "stack": "column", "offset": [400, 100], "size": [100, 100], "children": [
          { "id": "l1", "type": "spacer", "size": [90, 80] }, { "id": "l2", "type": "spacer", "size": [90, 80] } ] }
    ] } })");
    Node* root = ui.screen("test");
    auto rect = [&](const char* id)
    { return root->find(id)->rect; };
    CHECK(rect("corner").x == doctest::Approx(700));
    CHECK(rect("corner").y == doctest::Approx(550));
    CHECK(rect("centre").x == doctest::Approx(300));
    CHECK(rect("centre").y == doctest::Approx(250));
    // Column: padding 10, spacing 5; its width is the widest child.
    CHECK(rect("a").x == doctest::Approx(30));
    CHECK(rect("a").y == doctest::Approx(40));
    CHECK(rect("b").y == doctest::Approx(65));
    CHECK(rect("col").w == doctest::Approx(220));
    // Row: the fill child takes what's left: 200 - 30 - 30 - 2 * 4.
    CHECK(rect("r2").w == doctest::Approx(132));
    CHECK(rect("r3").x == doctest::Approx(rect("r2").x + 132 + 4));
    CHECK(rect("min").w == doctest::Approx(60));
    CHECK(rect("min").h == doctest::Approx(60));
    // The list scrolls its content (160 tall in a 100-tall box), clamped to the content.
    Node* list = root->find("list");
    CHECK(list->contentH == doctest::Approx(160));
    list->scrollY = 1000.0f;
    ui.layout();
    CHECK(list->scrollY == doctest::Approx(60));
    CHECK(rect("l1").y == doctest::Approx(100 - 60));
    // Clipped children can't be clicked: l1 is scrolled above the list.
    root->find("l1")->onClick = [] {};
    ui.mouseMove({450, 45});
    CHECK_FALSE(ui.wantsMouse());
}

TEST_CASE("UI input: clicks, focus and typing, drag and drop, windows, menus of nodes going away")
{
    Ui ui;
    loadTest(ui, R"({ "name": "test", "root": { "type": "panel", "children": [
        { "id": "win", "type": "window", "style": "panel", "offset": [100, 100], "children": [
          { "type": "panel", "stack": "column", "spacing": 4, "children": [
            { "type": "label", "text": "Title" },
            { "id": "ok", "type": "button", "text": "OK", "size": [80, 30] },
            { "id": "off", "type": "button", "text": "Off", "size": [80, 30], "enabled": false },
            { "id": "name", "type": "input", "size": [150, 30] },
            { "type": "panel", "stack": "row", "spacing": 4, "children": [
              { "id": "s1", "type": "slot", "size": [40, 40] }, { "id": "s2", "type": "slot", "size": [40, 40] } ] } ] } ] } ] } })");
    Node* root = ui.screen("test");
    int clicks = 0, offClicks = 0;
    std::string submitted, changed;
    std::string dropped;
    root->find("ok")->onClick = [&]
    { ++clicks; };
    root->find("off")->onClick = [&]
    { ++offClicks; };
    root->find("name")->onSubmit = [&](const std::string& t)
    { submitted = t; };
    root->find("name")->onChange = [&](const std::string& t)
    { changed = t; };
    root->find("s2")->onDrop = [&](Node& from)
    { dropped = from.id; };
    auto centre = [&](const char* id)
    { const Rect r = root->find(id)->rect; return glm::vec2(r.x + r.w * 0.5f, r.y + r.h * 0.5f); };
    auto click = [&](glm::vec2 p)
    {
        ui.mouseMove(p);
        ui.mouseButton(0, true);
        ui.mouseButton(0, false);
    };
    click(centre("ok"));
    CHECK(clicks == 1);
    CHECK(ui.wantsMouse());
    ui.show("test", false); // closed under a mouse that hasn't moved: it wants nothing any more
    CHECK_FALSE(ui.wantsMouse());
    ui.show("test", true);
    click(centre("off"));
    CHECK(offClicks == 0);
    // Press on OK, release elsewhere: no click.
    ui.mouseMove(centre("ok"));
    ui.mouseButton(0, true);
    ui.mouseMove({5, 5});
    ui.mouseButton(0, false);
    CHECK(clicks == 1);

    // Typing goes to the focused input; Enter submits; Escape lets go of the keyboard.
    CHECK_FALSE(ui.wantsKeyboard());
    CHECK_FALSE(ui.text("x"));
    click(centre("name"));
    CHECK(ui.wantsKeyboard());
    CHECK(ui.text("hi"));
    CHECK(changed == "hi");
    ui.key({Key::Backspace});
    CHECK(changed == "h");
    ui.getClipboard = []
    { return std::string("ya"); };
    ui.key({Key::V, false, true});
    ui.key({Key::Enter});
    CHECK(submitted == "hya");
    ui.key({Key::Escape});
    CHECK_FALSE(ui.wantsKeyboard());
    click({5, 5}); // clicking away also unfocuses
    CHECK(ui.focus() == nullptr);

    // Dragging a slot onto another.
    ui.mouseMove(centre("s1"));
    ui.mouseButton(0, true);
    ui.mouseMove(centre("s1") + glm::vec2(10, 0));
    CHECK(ui.dragging() == root->find("s1"));
    ui.mouseMove(centre("s2"));
    ui.mouseButton(0, false);
    CHECK(dropped == "s1");
    CHECK(ui.dragging() == nullptr);

    // Windows drag by their top strip, and keep their position through a reload.
    Node* win = root->find("win");
    const glm::vec2 before{win->rect.x, win->rect.y};
    ui.mouseMove(before + glm::vec2(60, 6));
    ui.mouseButton(0, true);
    ui.mouseMove(before + glm::vec2(160, 56));
    ui.mouseButton(0, false);
    ui.layout();
    CHECK(win->rect.x == doctest::Approx(before.x + 100));
    CHECK(win->rect.y == doctest::Approx(before.y + 50));
    // (Positions are saved for windows that are a screen's root: see windowPositions.)

    // Nodes removed by a binding never leave dangling pointers behind.
    ui.mouseMove(centre("ok"));
    ui.mouseButton(0, true);
    win->clearChildren();
    ui.layout();
    ui.mouseButton(0, false);
    CHECK(clicks == 1);
    DrawList dl;
    ui.draw(dl, 10.0);
}

TEST_CASE("UI lists: scrolled to the end with a huge offset, the last row is in view")
{
    Ui ui;
    loadTest(ui, R"({ "name": "test", "root": { "type": "panel", "children": [
        { "id": "l", "type": "list", "stack": "column", "spacing": 1, "size": [100, 90] } ] } })");
    Node* l = ui.screen("test")->find("l");
    for (int i = 0; i < 7; ++i)
    {
        auto row = std::make_unique<Node>();
        row->type = NodeType::Panel;
        row->size = {80.0f, 22.0f};
        l->add(std::move(row));
    }
    l->scrollY = 1e9f; // as the chat does
    ui.layout();
    CHECK(l->contentH == doctest::Approx(7 * 22 + 6));
    const Rect last = l->children.back()->rect;
    CHECK(last.y + last.h <= l->rect.y + l->rect.h + 0.5f);
    CHECK(last.y + last.h > l->rect.y + l->rect.h - 20.0f); // and nothing past it but the padding
}

TEST_CASE("UI sliders: a click and a drag set them, to both ends and past them")
{
    Ui ui;
    loadTest(ui, R"({ "name": "test", "root": { "type": "panel", "children": [
        { "id": "vol", "type": "slider", "offset": [50, 50], "size": [200, 20], "value": 0.5 },
        { "id": "off", "type": "slider", "offset": [50, 100], "size": [200, 20], "enabled": false } ] } })");
    Node* n = ui.screen("test")->find("vol");
    CHECK(n->value == 0.5f);
    float last = -1.0f;
    int calls = 0;
    n->onSlide = [&](float v)
    {
        last = v;
        ++calls;
    };
    const Rect r = n->rect;
    const float y = r.y + r.h * 0.5f;
    ui.mouseMove({r.x + 55.0f, y}); // a quarter of the way, with a 10 px knob
    CHECK(calls == 0);
    CHECK(ui.mouseButton(0, true));
    CHECK(last > 0.2f);
    CHECK(last < 0.3f);
    ui.mouseMove({r.x + 900.0f, y + 300.0f}); // off the end and off the slider: still held
    CHECK(last == 1.0f);
    ui.mouseMove({r.x - 900.0f, y});
    CHECK(last == 0.0f);
    ui.mouseButton(0, false);
    const int before = calls;
    ui.mouseMove({r.x + 100.0f, y}); // let go
    CHECK(calls == before);
    CHECK(n->value == 0.0f);
    Node* off = ui.screen("test")->find("off");
    ui.mouseMove({off->rect.x + 100.0f, off->rect.y + 10.0f});
    ui.mouseButton(0, true);
    ui.mouseButton(0, false);
    CHECK(off->value == 0.0f);
}

TEST_CASE("UI data: every shipped screen and the theme load; bad data is refused")
{
    Ui ui;
    std::string err;
    REQUIRE_MESSAGE(ui.load(assets().vfs, &err), err);
    for (const char* s : {"hud", "inventory", "crafting", "character", "class_picker", "actions", "respawn", "dungeon", "chat", "party", "party_invite",
             "player", "trade", "vendor", "duel", "menu", "minimap", "settings"})
        CHECK_MESSAGE(ui.screen(s) != nullptr, s);
    // Every named icon is a glyph the icon font has.
    FontFace* icons = ui.font("icons");
    REQUIRE(icons);
    for (const char* n : {"coins", "bag", "anvil", "character", "actions", "chat", "party", "crown", "skull", "close", "swords", "trade", "portal"})
    {
        const u32 cp = ui.iconCodepoint(n);
        CHECK_MESSAGE(cp != 0, n);
        CHECK_MESSAGE(icons->hasGlyph(cp), n);
    }
    // RPG Awesome's names (icons.json) resolve too.
    CHECK(ui.iconCodepoint("crossed-swords") == 0xE97D);
    CHECK(ui.iconCodepoint("no-such-icon") == 0);
    // Every icon the game data names exists in the font (items, parts, gear, abilities, actions).
    auto content = loadGameContent(assets().vfs, &err);
    REQUIRE_MESSAGE(content, err);
    auto has = [&](const std::string& what, const std::string& icon)
    {
        if (icon.empty()) return;
        const u32 cp = ui.iconCodepoint(icon);
        CHECK_MESSAGE((cp != 0 && icons->hasGlyph(cp)), what << ": unknown icon '" << icon << "'");
    };
    size_t named = 0;
    for (const auto& d : content->items.items()) has("item " + d.id, d.icon), named += !d.icon.empty();
    for (const auto& d : content->items.parts()) has("part " + d.id, d.icon), named += !d.icon.empty();
    for (const auto& d : content->items.gearTemplates()) has("gear " + d.id, d.icon), named += !d.icon.empty();
    for (const auto& d : content->combat.abilities()) has("ability " + d.id, d.icon);
    for (const auto& a : actionDefs()) has(std::string("action ") + a.id, a.icon ? a.icon : "");
    CHECK(named == content->items.items().size() + content->items.parts().size() + content->items.gearTemplates().size()); // every item has one
    // Drawing every screen works and stays within reason.
    for (const char* s : {"hud", "inventory", "crafting", "trade", "vendor", "chat"}) ui.show(s, true);
    ui.setViewport({1600, 900}, 1.5f);
    ui.layout();
    DrawList dl;
    ui.draw(dl, 1.0);
    CHECK(!dl.vertices.empty());
    CHECK(dl.vertices.size() % 6 == 0);

    Ui bad;
    auto refused = [&](const std::string& theme, const std::string& screen, const char* expect)
    {
        std::string e;
        CHECK_FALSE(bad.loadFrom(theme, {{"s.json", screen}}, &assets().vfs, &e));
        CHECK_MESSAGE(e.find(expect) != std::string::npos, e);
    };
    const std::string okScreen = R"({ "root": { "type": "panel" } })";
    refused(kTheme, R"({ "root": { "type": "gizmo" } })", "unknown node type");
    refused(kTheme, R"({ "nope": 1 })", "root");
    refused(R"({ "fonts": {} })", okScreen, "body");
    refused(R"({ "fonts": { "body": { "file": "fonts/missing.ttf" } } })", okScreen, "cannot read");
    refused(R"({ "fonts": { "body": { "file": "fonts/AlegreyaSans-Regular.ttf" } }, "images": { "x": { "file": "ui/images/nope.png" } } })", okScreen, "cannot load");
    refused(R"({ "fonts": { "body": { "file": "fonts/AlegreyaSans-Regular.ttf" } }, "images": { "x": { "file": "ui/images/checkbox.png", "slice": 12 } } })", okScreen, "slice");
    refused(R"({ "fonts": { "body": { "file": "fonts/AlegreyaSans-Regular.ttf" } }, "styles": { "s": { "frame": "ghost" } } })", okScreen, "unknown image");
}

TEST_CASE("UI masked text input: loads flag, keeps raw text, blocks copy/cut")
{
    Ui ui;
    loadTest(ui, R"({ "name": "login", "root": { "type": "panel", "children": [
        { "id": "pw", "type": "input", "style": "input", "masked": true, "text": "Password", "size": [180, 30] } ] } })");
    std::string clip;
    ui.setClipboard = [&](const std::string& s) { clip = s; };
    Node* pw = ui.screen("login")->find("pw");
    REQUIRE(pw != nullptr);
    CHECK(pw->masked);
    ui.setFocus(pw);
    ui.text("secret");
    CHECK(pw->edit.text() == "secret");
    ui.key({Key::A, false, true});
    ui.key({Key::C, false, true});
    CHECK(clip.empty()); // Ctrl+C must not leak a masked password
    ui.key({Key::X, false, true});
    CHECK(clip.empty());
    CHECK(pw->edit.text() == "secret");
    CHECK(ui.dumpScreen("login").find("\"masked\": true") != std::string::npos);
    ui.show("login", true);
    ui.layout();
    DrawList dl;
    ui.draw(dl, 0.0);
    CHECK(!dl.vertices.empty());
}

TEST_CASE("UI drawing: 9-slice frames, text and the scale, rendered in software")
{
    Ui ui;
    loadTest(ui, R"({ "name": "test", "root": { "type": "panel", "children": [
        { "id": "box", "type": "panel", "style": "panel", "offset": [10, 10], "size": [120, 60], "children": [
          { "id": "text", "type": "label", "text": "Hi" } ] } ] } })");
    DrawList dl;
    ui.draw(dl, 0.0);
    // 9 quads of frame + 2 glyphs.
    CHECK(dl.vertices.size() == (9 + 2) * 6);
    const SoftImage img = rasterize(dl, ui.atlas(), 200, 100, 0x000000FF);
    auto px = [&](int x, int y)
    { return &img.rgba[(static_cast<size_t>(y) * 200 + x) * 4]; };
    CHECK(px(5, 5)[0] == 0);                                    // outside the box
    CHECK((px(70, 40)[0] > 0 || px(70, 40)[1] > 0));            // the panel's fill
    // Twice the scale: everything twice as big, glyphs re-baked (not stretched).
    const float w1 = ui.measure("body", "Hello").x;
    ui.setViewport({1600, 1200}, 2.0f);
    ui.layout();
    CHECK(ui.screen("test")->find("box")->rect.w == doctest::Approx(120)); // logical size unchanged
    CHECK(ui.measure("body", "Hello").x == doctest::Approx(w1).epsilon(0.1));
    ui.draw(dl, 0.0);
    CHECK(dl.vertices[0].x == doctest::Approx(20.0f)); // physical pixels
}

TEST_CASE("Minimap: tiles compose north-up around a point; colours average and shade")
{
    using namespace bq::ui;
    MinimapTiles tiles;
    MapTile a;
    a.px.assign(static_cast<size_t>(kMapTile * kMapTile), 0x00FF00FFu); // column (0, 0): green
    a.px[0] = 0xFF0000FFu;                                               // block (0, 0): red
    a.px[1] = 0;                                                         // block (1, 0): nothing there
    tiles.set({0, 0}, a);
    MapTile b;
    b.px.assign(static_cast<size_t>(kMapTile * kMapTile), 0x0000FFFFu); // column (-1, 0): blue
    tiles.set({-1, 0}, b);

    std::vector<u8> img;
    // 4 x 2 pixels centred on (0, 1), one block each: x -2..1, z 0..1.
    tiles.compose(0.0f, 1.0f, 1.0f, 4, 2, 0x10203040u, img);
    REQUIRE(img.size() == 4 * 2 * 4);
    auto px = [&](int x, int y)
    {
        const u8* p = &img[static_cast<size_t>((y * 4 + x) * 4)];
        return static_cast<u32>(p[0]) << 24 | static_cast<u32>(p[1]) << 16 | static_cast<u32>(p[2]) << 8 | p[3];
    };
    CHECK(px(0, 0) == 0x0000FFFFu); // x -2: the western column
    CHECK(px(1, 0) == 0x0000FFFFu);
    CHECK(px(2, 0) == 0xFF0000FFu); // (0, 0)
    CHECK(px(3, 0) == 0x10203040u); // (1, 0) has nothing: background
    CHECK(px(2, 1) == 0x00FF00FFu); // (0, 1): south is down
    tiles.compose(0.0f, -5.0f, 1.0f, 2, 2, 0x10203040u, img); // no tile north of the origin
    CHECK(px(0, 0) == 0x10203040u);

    tiles.set({5, 5}, a);
    tiles.dropOutside({0, 0}, 2);
    CHECK(tiles.size() == 2);
    CHECK(tiles.find({5, 5}) == nullptr);

    CHECK(shadeColor(0x80808080u, 1.5f) == 0xC0C0C080u);
    CHECK(shadeColor(0xF0F0F0FFu, 2.0f) == 0xFFFFFFFFu);
    CHECK(mixColor(0x000000FFu, 0xFF8040FFu, 0.5f) == 0x804020FFu);
    CHECK(mixColor(0x10203080u, 0xFFFFFFFFu, -1.0f) == 0x10203080u); // clamped; a's alpha kept
    CHECK(mixColor(0x10203080u, 0xFFFFFFFFu, 2.0f) == 0xFFFFFF80u);
    const u8 quad[4 * 4] = {255, 0, 0, 255, 0, 0, 255, 255, 0, 255, 0, 0, 255, 255, 255, 0};
    CHECK(averageColor(quad, 2, 0, 0, 2, 2) == 0x800080FFu); // the transparent pixels don't count
    const u8 clear[4] = {9, 9, 9, 0};
    CHECK(averageColor(clear, 1, 0, 0, 1, 1) == 0u);
}

TEST_CASE("SoftRaster: triangles between quads don't disturb the quads")
{
    using namespace bq::ui;
    Atlas atlas(64);
    const IRect w = atlas.white();
    const float u = (static_cast<float>(w.x) + 1.0f) / 64.0f, v = (static_cast<float>(w.y) + 1.0f) / 64.0f;
    DrawList list;
    list.commands.push_back({0, 0, {0, 0, 20, 10}});
    auto tri = [&](float x0, float y0, float x1, float y1, float x2, float y2, Color c)
    {
        for (const auto& p : {std::pair{x0, y0}, std::pair{x1, y1}, std::pair{x2, y2}}) list.vertices.push_back({p.first, p.second, u, v, c});
        list.commands.back().count += 3;
    };
    tri(0, 0, 10, 0, 0, 10, 0xFF0000FFu); // the top-left half of the left square: red
    const float x0 = 12, y0 = 2, x1 = 18, y1 = 8;
    const DrawVertex q[6] = {{x0, y0, u, v, 0x00FF00FFu}, {x1, y0, u, v, 0x00FF00FFu}, {x1, y1, u, v, 0x00FF00FFu}, {x0, y0, u, v, 0x00FF00FFu},
        {x1, y1, u, v, 0x00FF00FFu}, {x0, y1, u, v, 0x00FF00FFu}};
    list.vertices.insert(list.vertices.end(), std::begin(q), std::end(q));
    list.commands.back().count += 6;
    const SoftImage img = rasterize(list, atlas, 20, 10, 0x000000FFu);
    auto px = [&](int x, int y)
    {
        const u8* p = &img.rgba[static_cast<size_t>((y * 20 + x) * 4)];
        return static_cast<u32>(p[0]) << 24 | static_cast<u32>(p[1]) << 16 | static_cast<u32>(p[2]) << 8 | p[3];
    };
    CHECK(px(1, 1) == 0xFF0000FFu); // inside the triangle
    CHECK(px(8, 8) == 0x000000FFu); // the other half of the square
    CHECK(px(15, 5) == 0x00FF00FFu); // the quad after it
    CHECK(px(19, 9) == 0x000000FFu);
}

TEST_CASE("UI slots: a model picture when there is one, the glyph otherwise")
{
    Ui ui;
    loadTest(ui, R"({ "name": "test", "root": { "type": "panel", "children": [
        { "id": "slot", "type": "slot", "offset": [10, 10], "size": [48, 48] } ] } })");
    Node* slot = ui.screen("test")->find("slot");
    REQUIRE(slot);
    slot->icon = "sword";
    slot->color = 0x2060E0FF;
    DrawList glyph;
    ui.draw(glyph, 0.0);
    // A picture named but not made (a theme reload forgot it, or the part has no model): the glyph.
    slot->image = "model_icon:missing";
    DrawList fallback;
    ui.draw(fallback, 0.0);
    CHECK(fallback.vertices.size() == glyph.vertices.size());
    // Made: the picture instead of the glyph, in the middle of the slot.
    std::vector<u8> red(16 * 16 * 4);
    for (size_t i = 0; i < red.size(); i += 4)
    {
        red[i] = 255;
        red[i + 3] = 255;
    }
    REQUIRE(ui.setImagePixels("model_icon:sword", 16, 16, red.data()));
    slot->image = "model_icon:sword";
    DrawList picture;
    ui.draw(picture, 0.0);
    const SoftImage img = rasterize(picture, ui.atlas(), 100, 100, 0x000000FF);
    const u8* centre = &img.rgba[(static_cast<size_t>(34) * 100 + 34) * 4];
    CHECK(centre[0] > 200);
    CHECK(centre[1] < 60);
    CHECK(centre[2] < 60);
}
