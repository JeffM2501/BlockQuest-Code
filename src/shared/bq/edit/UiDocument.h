#pragma once
// Editing core for the Editor's UI tab (docs/TOOLS_EDITOR.md, docs/GAME_UI.md): the whole game UI
// at once, assets/ui/theme.json and every assets/ui/screens/*.json, held as JSON so keys the tab
// doesn't know survive, with undo through EditDocument. A node is found by its path: child
// indices from the screen's root. Saving writes only the files whose contents changed, in a
// fixed layout (fileText): short nodes on one line, children one per line.
#include "bq/edit/EditDocument.h"

#include <nlohmann/json.hpp>

#include <map>
#include <string>
#include <vector>

namespace bq::edit
{

using UiJson = nlohmann::ordered_json;
using NodePath = std::vector<int>;

struct UiSet
{
    UiJson theme = UiJson::object();
    std::map<std::string, UiJson> screens; // by file name without ".json" ("hud")
};

// The name of the theme in file lists ("theme" can't be a screen's file name).
inline constexpr const char* kUiThemeFile = "theme";

class UiDocument : public EditDocument<UiSet>
{
public:
    UiDocument() : EditDocument<UiSet>(96) {}

    // Replaces everything and clears the history; no file counts as changed.
    bool load(const std::string& themeText, const std::map<std::string, std::string>& screenTexts, std::string* error);

    // ---- files
    // The text a file would be saved as: kUiThemeFile or a screen's file name.
    std::string fileText(const std::string& file) const;
    // Files whose saved text would differ from what was loaded or last saved.
    std::vector<std::string> changedFiles() const;
    bool fileChanged(const std::string& file) const;
    // After writing a file: it no longer counts as changed (and the document is clean once none do).
    void markFileSaved(const std::string& file);
    static std::string formatScreen(const UiJson& screen);
    static std::string formatTheme(const UiJson& theme);

    // ---- screens
    const UiJson* screen(const std::string& file) const;
    // A new screen file with a window root; false if the name is taken or not a plain name.
    bool addScreen(const std::string& file);
    // A top-level key of the screen file ("name", "layer", "visible"); null removes it.
    bool setScreenKey(const std::string& file, const std::string& key, const UiJson& value, u64 mergeKey = 0);

    // ---- nodes
    const UiJson* node(const std::string& file, const NodePath& path) const;
    // Sets one key of a node (null removes it). New keys go where the shipped files put them.
    // Edits with the same non-zero mergeKey in a row (a drag) are one undo step.
    bool setKey(const std::string& file, const NodePath& path, const std::string& key, const UiJson& value, u64 mergeKey = 0);
    bool replaceNode(const std::string& file, const NodePath& path, const UiJson& value, const std::string& label);
    // Inserts `value` as child `index` of `parent` (-1 = last). Returns its path (empty on failure).
    NodePath insertNode(const std::string& file, const NodePath& parent, int index, const UiJson& value, const std::string& label);
    bool removeNode(const std::string& file, const NodePath& path);
    // Moves a node under `parent` at `index` (-1 = last); refuses to move a node into itself.
    // Returns its new path (empty on failure).
    NodePath moveNode(const std::string& file, const NodePath& path, const NodePath& parent, int index);
    NodePath duplicateNode(const std::string& file, const NodePath& path);

    // ---- theme
    // A theme entry: `section` "colors", "fonts", "images", "icons", "styles"; null removes it.
    bool setTheme(const std::string& section, const std::string& name, const UiJson& value, u64 mergeKey = 0);
    bool renameTheme(const std::string& section, const std::string& from, const std::string& to);

    // Puts `key` into `obj` at the position the shipped files use (or replaces its value).
    enum class KeyOrder { Node, Style, Theme, Screen, Entry };
    static void insertOrdered(UiJson& obj, const std::string& key, const UiJson& value, KeyOrder order = KeyOrder::Node);

private:
    static UiJson* nodeIn(UiJson& screen, const NodePath& path);
    std::map<std::string, std::string> m_saved; // formatted text when loaded or saved, by file
};

} // namespace bq::edit
