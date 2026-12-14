#pragma once
// Editing core for the Editor's Quests tab (docs/QUESTS.md, docs/TOOLS_EDITOR.md): one
// assets/data/quests/*.json file held as JSON, so keys the tab doesn't know about survive, with
// undo through EditDocument. Saving writes the layout the shipped files use: one key per line in
// each quest, one objective per line.
#include "bq/edit/EditDocument.h"
#include "bq/quest/Quests.h"

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace bq::edit
{

using QuestJson = nlohmann::ordered_json;

class QuestDocument : public EditDocument<QuestJson>
{
public:
    void newFile();                                       // { "quests": [ one new quest ] }
    bool load(std::string_view text, std::string* error); // replaces the state, clears history
    std::string save() const;                             // formatted text (LF, trailing newline)

    std::vector<std::string> questIds() const;
    const QuestJson* quest(const std::string& id) const;

    // Quests. False when the id is taken / missing.
    bool addQuest(const std::string& id);
    bool duplicateQuest(const std::string& from, const std::string& to);
    // Also renames it where this file's other quests require it and in this file's chains.
    bool renameQuest(const std::string& from, const std::string& to);
    bool removeQuest(const std::string& id);
    bool moveQuest(const std::string& id, int delta);
    // A quest key ("name", "giver", "objectives", ...); a null value removes it. Edits with the same
    // non-zero mergeKey in a row (typing) are one undo step. False when nothing changed.
    bool set(const std::string& id, const std::string& key, const QuestJson& value, u64 mergeKey = 0);

    // Stage 11: the file's "chains" ([{id, name, quests}], an empty array when it has none), and
    // replacing them (an empty array removes the key). False when nothing changed.
    QuestJson chains() const;
    bool setChains(const QuestJson& chains, u64 mergeKey = 0);

    // Reads the state with the game's reader and checks it against the game's creatures, items
    // and blocks (and places, when given), alongside `others` (the game's quests from other files, for "requires" and
    // duplicate ids). With factions, also the standings and reputation rewards. False with errors when the game would refuse it.
    bool validate(const std::vector<QuestDef>& others, const ItemDatabase* items, const CombatDatabase* combat, const BlockRegistry* blocks,
        std::vector<std::string>& errors, QuestDatabase* out = nullptr, const StampLibrary* stamps = nullptr, const TownDatabase* towns = nullptr,
        const FactionDatabase* factions = nullptr) const;
};

// A new quest: an NPC's kill quest, ready to edit.
QuestJson newQuestJson(const std::string& id);

} // namespace bq::edit
