#pragma once
// Hints for new players (Stage 17 milestone 6, docs/HINTS.md): short texts from
// assets:/data/hints/hints.json, each tied to something: a quest under way, having no quest yet, or
// something that just happened. One shows at a time. A hint that was followed, dismissed or read is
// not shown again. Which one shows, and when, is decided here; the client draws it (ui/HintUi.cpp).
#include "bq/core/Types.h"

#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bq::vfs
{
class Vfs;
}

namespace bq
{

class Inventory;
class QuestDatabase;
class QuestLog;

// What a hint can wait for. Quest and Start last until they're over; the rest happen once.
enum class HintOn : u8
{
    Quest,     // "quest": id: it is in the log with something left to do
    Start,     // "on": "start": no quest taken or done yet
    LevelUp,   // "on": "level_up"
    LowHealth, // "on": "low_health": under a third, in a fight or out of one
    Died,      // "on": "died"
    BagFull,   // "on": "bag_full"
};
const char* nameOf(HintOn o);

struct HintDef
{
    std::string id, text; // the text may name keys: {key:interact}
    HintOn on = HintOn::Quest;
    std::string quest;
    double seconds = 20.0; // how long one that happens stays (3..120)
};

class HintDatabase
{
public:
    void parse(std::string_view json, const std::string& source, std::vector<std::string>& errors);
    // The quests exist, and so do the keys the texts name.
    void validate(const QuestDatabase& quests, std::vector<std::string>& errors) const;
    // assets:/data/hints/*.json (none is fine). False with the first error.
    bool load(const vfs::Vfs& vfs, const QuestDatabase& quests, std::string* error);
    const std::vector<HintDef>& hints() const { return m_hints; }
    const HintDef* find(std::string_view id) const;
    const HintDef* forQuest(std::string_view quest) const;

private:
    std::vector<HintDef> m_hints;
};

class HintTracker
{
public:
    explicit HintTracker(const HintDatabase* db = nullptr) : m_db(db) {}

    // Something happened: its hint shows from the next update, if it hasn't been seen.
    void happened(HintOn on);
    // Once a frame while in the world. The hint to show now, or null.
    const HintDef* update(double now, const QuestLog& log, const QuestDatabase& quests, const Inventory* bag);
    void dismiss(); // the one showing: for good
    void leave();   // out of the world: nothing shows, and nothing counts as followed

    const std::set<std::string>& seen() const { return m_seen; }
    void setSeen(std::set<std::string> ids) { m_seen = std::move(ids), leave(); }
    bool changed() { return std::exchange(m_changed, false); } // `seen` grew since the last call

private:
    void done(const std::string& id);

    const HintDatabase* m_db;
    std::set<std::string> m_seen;
    std::vector<HintOn> m_happened;
    std::string m_lasting, m_passing; // ids: a quest's hint, and one over it that goes by itself
    double m_until = 0.0;
    bool m_changed = false;
};

} // namespace bq
