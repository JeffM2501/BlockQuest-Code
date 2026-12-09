// The Editor's UI tab document (bq/edit/UiDocument): the shipped files survive the save layout,
// node edits, moves and undo, and only changed files count as changed.
#include <doctest.h>
#include "bq/edit/UiDocument.h"
#include "bq/ui/Ui.h"
#include "bq/vfs/AssetSystem.h"

using namespace bq;
using namespace bq::edit;

namespace
{

vfs::AssetSystem& assets()
{
    static vfs::AssetSystem a;
    static bool ready = vfs::initAssetSystem(a, CommandLine{}, nullptr, vfs::AssetMode::Loose);
    REQUIRE(ready);
    return a;
}

struct Shipped
{
    std::string theme;
    std::map<std::string, std::string> screens;
};

Shipped shipped()
{
    Shipped s;
    s.theme = assets().vfs.readText("assets:/ui/theme.json").value_or("");
    for (const auto& path : assets().vfs.list("assets:/ui/screens"))
        if (path.ends_with(".json"))
        {
            std::string stem = path.substr(path.find_last_of('/') + 1);
            stem.resize(stem.size() - 5);
            s.screens[stem] = assets().vfs.readText(path).value_or("");
        }
    return s;
}

const char* kScreen = R"({ "name": "test", "layer": 1, "root": { "type": "panel", "children": [
  { "id": "a", "type": "label", "text": "A" },
  { "id": "b", "type": "panel", "stack": "row", "children": [ { "id": "b1", "type": "label" }, { "id": "b2", "type": "label" } ] },
  { "id": "c", "type": "button", "text": "C" } ] } })";

UiDocument small()
{
    UiDocument d;
    std::string err;
    REQUIRE_MESSAGE(d.load(R"({ "fonts": {}, "colors": { "gold": "#D4AF37" } })", {{"test", kScreen}}, &err), err);
    return d;
}

std::string idAt(const UiDocument& d, const NodePath& p)
{
    const UiJson* n = d.node("test", p);
    return n ? n->value("id", std::string()) : std::string("<none>");
}

} // namespace

TEST_CASE("UI document: the shipped files keep their contents through the save layout")
{
    const Shipped s = shipped();
    REQUIRE(!s.screens.empty());
    UiDocument d;
    std::string err;
    REQUIRE_MESSAGE(d.load(s.theme, s.screens, &err), err);
    CHECK(d.changedFiles().empty());
    CHECK_FALSE(d.dirty());

    // Same JSON after formatting, lines kept short, and the game loads the formatted text.
    std::map<std::string, std::string> formatted;
    for (const auto& [file, text] : s.screens)
    {
        const std::string out = d.fileText(file);
        CHECK_MESSAGE(UiJson::parse(out) == UiJson::parse(text), file);
        formatted[file + ".json"] = out;
        size_t start = 0;
        while (start < out.size())
        {
            const size_t end = out.find('\n', start);
            std::string line = out.substr(start, end - start);
            // Closing brackets may run over, and so may a single long value (a long tooltip).
            while (!line.empty() && (line.back() == ' ' || line.back() == ']' || line.back() == '}' || line.back() == ',')) line.pop_back();
            if (line.size() > 120) CHECK_MESSAGE(line.find("\", \"") == std::string::npos, file << ": " << line);
            start = end == std::string::npos ? out.size() : end + 1;
        }
    }
    const std::string theme = d.fileText(kUiThemeFile);
    CHECK(UiJson::parse(theme) == UiJson::parse(s.theme));
    ui::Ui game;
    REQUIRE_MESSAGE(game.loadFrom(theme, formatted, &assets().vfs, &err), err);
    CHECK(game.screen("inventory"));
    // Formatting twice changes nothing.
    UiDocument again;
    std::map<std::string, std::string> stems;
    for (const auto& [f, t] : formatted) stems[f.substr(0, f.size() - 5)] = t;
    REQUIRE(again.load(theme, stems, &err));
    for (const auto& [f, t] : stems) CHECK(again.fileText(f) == t);
}

TEST_CASE("UI document: node edits put keys in order, and only the edited file changes")
{
    UiDocument d = small();
    CHECK(d.setKey("test", {0}, "style", "title"));
    const UiJson* a = d.node("test", {0});
    REQUIRE(a);
    std::vector<std::string> keys;
    for (const auto& [k, v] : a->items()) keys.push_back(k);
    CHECK(keys == std::vector<std::string>{"id", "type", "style", "text"});
    CHECK_FALSE(d.setKey("test", {0}, "style", "title")); // no change, no undo step
    CHECK(d.changedFiles() == std::vector<std::string>{"test"});
    CHECK(d.setKey("test", {0}, "style", nullptr));
    CHECK(d.changedFiles().empty()); // back to what was loaded
    CHECK(d.dirty());                // (the history still moved)

    // A drag is one undo step.
    const size_t before = d.undoCount();
    for (int x = 1; x <= 5; ++x) d.setKey("test", {2}, "offset", UiJson::array({x, 0}), 42);
    CHECK(d.undoCount() == before + 1);
    d.breakMerge();
    d.undo();
    CHECK_FALSE(d.node("test", {2})->contains("offset"));
    d.redo();
    CHECK((*d.node("test", {2}))["offset"] == UiJson::array({5, 0}));

    // Screen keys and theme entries.
    CHECK(d.setScreenKey("test", "visible", true));
    CHECK(d.setTheme("colors", "silver", "#C0C0C0"));
    CHECK(d.renameTheme("colors", "silver", "grey"));
    CHECK(d.state().theme["colors"].contains("grey"));
    CHECK_FALSE(d.renameTheme("colors", "grey", "gold")); // taken
    const auto changed = d.changedFiles();
    CHECK(std::find(changed.begin(), changed.end(), std::string(kUiThemeFile)) != changed.end());
    d.markFileSaved(kUiThemeFile);
    d.markFileSaved("test");
    CHECK(d.changedFiles().empty());
    CHECK_FALSE(d.dirty());
}

TEST_CASE("UI document: inserting, moving, duplicating and deleting nodes")
{
    UiDocument d = small();
    // Insert into a node without children.
    UiJson n = UiJson::object();
    n["id"] = "new";
    n["type"] = "label";
    const NodePath p = d.insertNode("test", {2}, -1, n, "Add");
    CHECK(p == NodePath{2, 0});
    CHECK(idAt(d, p) == "new");

    // Move "a" to the end of the root: everything after it shifts up.
    CHECK(d.moveNode("test", {0}, {}, -1) == NodePath{2});
    CHECK(idAt(d, {0}) == "b");
    CHECK(idAt(d, {2}) == "a");
    // Move "b2" out of "b" to just before "c" (root index 1).
    CHECK(d.moveNode("test", {0, 1}, {}, 1) == NodePath{1});
    CHECK(idAt(d, {1}) == "b2");
    // Move a node into a container that comes after it in the same list.
    CHECK(d.moveNode("test", {1}, {2}, 0) == NodePath{1, 0}); // "b2" into "c" (now at 1)
    CHECK(idAt(d, {1}) == "c");
    CHECK(idAt(d, {1, 0}) == "b2");
    // Not into itself.
    CHECK(d.moveNode("test", {1}, {1, 0}, 0).empty());

    const NodePath dup = d.duplicateNode("test", {1});
    CHECK(dup == NodePath{2});
    CHECK(idAt(d, dup) == "c_copy");
    CHECK(idAt(d, {2, 0}) == "b2_copy");

    CHECK(d.removeNode("test", {2}));
    CHECK_FALSE(d.removeNode("test", {})); // the root stays
    CHECK(d.addScreen("shop"));
    CHECK_FALSE(d.addScreen("shop"));
    CHECK_FALSE(d.addScreen("theme"));
    CHECK_FALSE(d.addScreen("bad name"));
    ui::Ui game;
    std::string err;
    CHECK_MESSAGE(game.setScreen(d.fileText("shop"), &err), err);
    while (d.canUndo()) d.undo();
    CHECK(d.changedFiles().empty());
    CHECK(d.screen("shop") == nullptr);
}
