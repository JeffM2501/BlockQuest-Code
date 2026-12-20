#pragma once
// Editing core for the Editor's Classes tab (Stage 14 milestone 11; docs/TOOLS_EDITOR.md): a
// classes file (assets/data/classes/*.json: progression, classes, kits, talent_trees) or a sets
// file (assets/data/items/sets.json: sets, with their affixes and seals), held as JSON so keys
// the tab doesn't know survive, with undo through EditDocument.
#include "bq/edit/EditDocument.h"

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bq
{
class BlockRegistry;
class ItemDatabase;
namespace vfs
{
class Vfs;
}
} // namespace bq

namespace bq::edit
{

using ClassJson = nlohmann::ordered_json;

enum class ClassSection : u8 { Classes, Kits, Talents, Sets };
const char* nameOf(ClassSection s);        // "Classes", "Kits", "Talents", "Sets"
const char* sectionKey(ClassSection s);    // "classes", "kits", "talent_trees", "sets"
inline constexpr ClassSection kClassSections[] = {ClassSection::Classes, ClassSection::Kits, ClassSection::Talents, ClassSection::Sets};

class ClassesDocument : public EditDocument<ClassJson>
{
public:
    void newFile();                                       // { "classes": [] }
    bool load(std::string_view text, std::string* error); // replaces the state, clears history
    // Top-level keys one per line; classes, kits and sets one block each (their maps and lists on
    // lines of their own); talent trees a branch a line and a talent a line; other lists an entry a
    // line. LF, trailing newline.
    std::string save() const;

    bool has(ClassSection s) const;
    // Entry ids in file order (talents: every talent of every tree).
    std::vector<std::string> ids(ClassSection s) const;
    const ClassJson* entry(ClassSection s, const std::string& id) const;
    // A talent's tree (its tier 2 class) and branch ids; empty when there's no such talent.
    std::pair<std::string, std::string> talentPlace(const std::string& id) const;
    // A tree's branch ids, and the trees' classes.
    std::vector<std::string> trees() const;
    std::vector<std::string> branches(const std::string& tree) const;

    // A key of an entry; a null value removes it. Edits with the same non-zero mergeKey in a row
    // are one undo step. False when nothing changed (or there's no such entry, or the id is taken).
    bool set(ClassSection s, const std::string& id, const std::string& key, const ClassJson& value, u64 mergeKey = 0);
    // A new entry with this id (classes, kits, sets: at the end; a talent: at the end of the branch,
    // on `row`). False if the id is taken or the tree or branch doesn't exist.
    bool add(ClassSection s, const std::string& id);
    bool addTalent(const std::string& tree, const std::string& branch, const std::string& id, int row);
    bool remove(ClassSection s, const std::string& id);

    // Every script the file names: talents' keystones and set bonuses' (where, path).
    std::vector<std::pair<std::string, std::string>> scripts() const;

    // What the game would refuse it for (empty: it loads), with the game's readers: the combat
    // data (every classes, abilities, statuses, creatures and spawns file in `vfs` but `self`, and
    // this text) when it holds combat sections, the item data (likewise) when it holds item
    // sections; and every script it names must be in `vfs`.
    std::vector<std::string> problems(const vfs::Vfs& vfs, const std::string& self, const BlockRegistry* blocks, const ItemDatabase& items) const;

private:
    ClassJson* find(ClassJson& root, ClassSection s, const std::string& id);
    const ClassJson* find(const ClassJson& root, ClassSection s, const std::string& id) const;
};

} // namespace bq::edit
