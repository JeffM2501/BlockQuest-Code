#pragma once
// Editing core for the Editor's Tables tab (docs/TOOLS_EDITOR.md): edits any assets/data/**/*.json
// table or config file (spawn_tables, loot_tables, vendors, creatures, abilities, statuses,
// classes, items, blocks, factions, skills, dungeons, worldgen, game.json, ...) held as ordered
// JSON so keys and comments-adjacent structure survive, with undo through EditDocument.
#include "bq/edit/EditDocument.h"

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace bq
{
struct GameContent;
}

namespace bq::edit
{

using TableJson = nlohmann::ordered_json;

class TableDocument : public EditDocument<TableJson>
{
public:
    void newFile(const std::string& arrayKey = "spawn_tables");
    bool load(std::string_view text, std::string* error); // replaces the state, clears history
    std::string save() const;                             // formatted text (LF, trailing newline)

    // Top-level array keys in document order.
    std::vector<std::string> arrayKeys() const;
    // Best default array key (first top-level array of objects, else first array, else empty).
    std::string primaryArrayKey() const;

    size_t rowCount(const std::string& arrayKey) const;
    const TableJson* row(const std::string& arrayKey, size_t index) const;
    std::string rowLabel(const std::string& arrayKey, size_t index) const;
    int findRowById(const std::string& arrayKey, const std::string& id) const;

    bool addRow(const std::string& arrayKey, const TableJson& value);
    bool duplicateRow(const std::string& arrayKey, size_t index, const std::string& newId = {});
    bool removeRow(const std::string& arrayKey, size_t index);
    bool moveRow(const std::string& arrayKey, size_t index, int delta);
    bool setRow(const std::string& arrayKey, size_t index, const TableJson& value, std::string label = "Edit row", u64 mergeKey = 0);
    // Null value removes `key` from the row object.
    bool setRowField(const std::string& arrayKey, size_t index, const std::string& key, const TableJson& value, u64 mergeKey = 0);

    // Root-level fields (used for config files like game.json, world.json, or metadata beside arrays).
    bool setRootField(const std::string& key, const TableJson& value, u64 mergeKey = 0);
    bool removeRootField(const std::string& key);

    // Validates known table types (spawn_tables, loot_tables, vendors, creatures, factions, ...)
    // against `content` (when non-null). Empty `errors` = valid.
    bool validate(const GameContent* content, std::string_view sourcePath, std::vector<std::string>& errors) const;
};

// A new spawn table entry ready to edit.
TableJson newSpawnTableJson(const std::string& id);

} // namespace bq::edit
