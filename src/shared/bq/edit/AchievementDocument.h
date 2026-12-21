#pragma once
// Editing core for the Editor's Achievements tab (Stage 15 milestone 12; docs/TOOLS_EDITOR.md,
// docs/ACHIEVEMENTS.md): an achievements file (assets/data/achievements/*.json), its categories
// and achievements, held as JSON so keys the tab doesn't know survive, with undo through
// EditDocument.
#include "bq/edit/EditDocument.h"

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace bq
{
struct GameContent;
namespace vfs
{
class Vfs;
}
} // namespace bq

namespace bq::edit
{

using AchJson = nlohmann::ordered_json;

class AchievementDocument : public EditDocument<AchJson>
{
public:
    void newFile();                                       // no categories, no achievements
    bool load(std::string_view text, std::string* error); // replaces the state, clears history
    std::string save() const;                             // one category and one achievement per line (LF, trailing newline)

    std::vector<std::string> ids() const;      // achievements, in file order
    std::vector<std::string> categories() const; // category ids, in file order
    const AchJson* entry(const std::string& id) const;
    const AchJson* category(const std::string& id) const;

    // A new achievement in `category` (a count of 1 kill, 10 points), after the last one; false
    // when the id is taken or empty.
    bool add(const std::string& id, const std::string& category);
    bool duplicate(const std::string& id, const std::string& newId);
    bool remove(const std::string& id);
    bool move(const std::string& id, int delta);
    // A key ("name", "kind", "of", "n", ...; "id" renames it, refused when taken); a null value
    // removes it. Edits with the same non-zero mergeKey in a row are one undo step. False when
    // nothing changed.
    bool set(const std::string& id, const std::string& key, const AchJson& value, u64 mergeKey = 0);

    bool addCategory(const std::string& id, const std::string& name);
    bool setCategoryName(const std::string& id, const std::string& name, u64 mergeKey = 0);
    // Only an empty category: false while an achievement here is in it.
    bool removeCategory(const std::string& id);

    // What the game would refuse it for: every other achievements file in `vfs` (not `self`, this
    // file's assets:/ name) and this text through the game's reader, then the content checks
    // against `content` (what an `of` names, stat targets).
    std::vector<std::string> problems(const vfs::Vfs& vfs, const std::string& self, const GameContent& content) const;
};

// What `of` can name for a kind: the ids and tags the content check accepts, sorted.
std::vector<std::string> achievementOfOptions(const GameContent& content, std::string_view kind);

} // namespace bq::edit
