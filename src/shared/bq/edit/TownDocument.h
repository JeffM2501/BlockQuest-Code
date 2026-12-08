#pragma once
// Editing core for the Editor's Town tab (docs/TOWNS.md, docs/TOOLS_EDITOR.md): one town type
// (assets/data/towns/types/<id>.town.json) held as JSON, so keys the tab doesn't know about
// survive, with undo through EditDocument. Saving writes the layout the shipped files use: one
// key per line, `params` one parameter per line.
#include "bq/edit/EditDocument.h"
#include "bq/worldgen/TownData.h"

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace bq::edit
{

using TownJson = nlohmann::ordered_json;

class TownDocument : public EditDocument<TownJson>
{
public:
    void newFile();                                       // a small walled town
    bool load(std::string_view text, std::string* error); // replaces the state, clears history
    std::string save() const;                             // formatted text (LF, trailing newline)

    std::string id() const;
    // A top-level value (nullptr when absent).
    const TownJson* value(const std::string& key) const;
    // Sets a top-level key; a null value removes it. Edits with the same non-zero mergeKey in a
    // row (a drag) are one undo step. False when nothing changed.
    bool set(const std::string& key, const TownJson& value, u64 mergeKey = 0);

    // Reads the state with the game's reader and resolves it against `base` (its scripts and
    // themes). False with errors when the game would refuse it.
    bool validate(const TownDatabase& base, TownDef& out, std::vector<std::string>& errors) const;
};

} // namespace bq::edit
