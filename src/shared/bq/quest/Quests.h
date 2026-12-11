#pragma once
// Quests (docs/QUESTS.md): definitions from assets:/data/quests and a player's quest log.
//
// A quest is given by one thing in the world: an NPC you talk to, a mob that offers it when you
// kill it, a block you use, or an item you read from your bag. It may be handed in to an NPC or a
// block, or (no turn_in) it completes by itself once its objectives are met. Shared by the server,
// which owns the log, and the client, which shows it and marks NPCs from the same definitions.
#include "bq/core/Types.h"
#include "bq/items/Inventory.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bq
{
class BlockRegistry;
class CombatDatabase;
class ItemDatabase;
class StampLibrary;
class TownDatabase;
namespace vfs { class Vfs; }

enum class QuestSourceKind : u8 { Npc = 0, Creature = 1, Block = 2, Item = 3 };
const char* nameOf(QuestSourceKind k);

// What a quest is attached to: "npc" (a creature with npc: true), "creature" (a mob), "block" or
// "item" (a stackable item), by id.
struct QuestSource
{
    QuestSourceKind kind = QuestSourceKind::Npc;
    std::string id;
    bool is(QuestSourceKind k, std::string_view what) const { return kind == k && id == what; }
};

// Visit: be inside a place (a POI stamp or town part's footprint, or a town's square); a count
// above 1 needs that many different places of the kind. Script: a key that only Lua advances
// (bq.quests.advance).
enum class ObjectiveKind : u8 { Kill = 0, Gather = 1, Craft = 2, Collect = 3, Talk = 4, Use = 5, Visit = 6, Script = 7 };
const char* nameOf(ObjectiveKind k);

struct QuestObjective
{
    ObjectiveKind kind = ObjectiveKind::Kill;
    std::string target; // creature, item, block, place (stamp or town type) id, or a script key
    u32 count = 1;
    std::string text;   // shown in the log ("" = made from the kind, target and count)
    // "party": party members near whoever made the progress get it too. Default: kill, visit,
    // talk and use; not gather, craft or script (collect: never, the bag counts).
    bool party = false;
};

// The `party` default for an objective kind.
bool partySharedByDefault(ObjectiveKind k);

struct QuestReward
{
    u32 xp = 0;
    u64 gold = 0;
    std::vector<ItemStack> items;
    // Finished gear, one piece each (uid 0: the server numbers them when it gives them). In the
    // file: {"gear": id, "parts": {slot: "part:material"}, "affixes": [...], "upgrade": n}.
    std::vector<GearInstance> gear;
};

// The reward line: "150 XP, 25 gold, 2 x Leather, Swift Steel Sword +1" ("" for none).
std::string rewardText(const QuestReward& r, const ItemDatabase& items, const char* sep = ", ");

struct QuestDef
{
    std::string id, name;
    std::string text;          // the offer: what the giver says
    std::string progressText;  // turning in before it's done ("" = a stock line)
    std::string completeText;  // handing it in
    QuestSource giver;
    std::optional<QuestSource> turnIn; // npc or block; none = completes when the objectives are met
    int level = 1;                     // lowest level offered at
    std::vector<std::string> prerequisites; // "requires": quests that must be complete first
    std::vector<QuestObjective> objectives;
    QuestReward reward;
    bool repeatable = false;
    std::string source; // the file it came from ("assets:/data/quests/starter.json")
};

class QuestDatabase
{
public:
    void parse(std::string_view json, const std::string& sourceName, std::vector<std::string>& errors);
    // Cross-references (creatures, items, blocks, places, other quests). Null databases skip their
    // checks; a visit target must be a stamp or a town type when either is given.
    void validate(const ItemDatabase* items, const CombatDatabase* combat, const BlockRegistry* blocks, std::vector<std::string>& errors,
        const StampLibrary* stamps = nullptr, const TownDatabase* towns = nullptr) const;
    // Every assets:/data/quests/*.json (none is fine). False with the first error.
    bool load(const vfs::Vfs& vfs, const ItemDatabase* items, const CombatDatabase* combat, const BlockRegistry* blocks, std::string* error,
        const StampLibrary* stamps = nullptr, const TownDatabase* towns = nullptr);

    // Puts each reward gear's parts in its template's slot order (as a workbench builds it; the
    // first part names the piece). load() does it; call it after validate() otherwise.
    void orderGearParts(const ItemDatabase& items);
    // Adds an already-parsed quest (the Editor checks one file alongside the game's others).
    void add(QuestDef q);
    const QuestDef* find(std::string_view id) const;
    const std::vector<QuestDef>& quests() const { return m_quests; }
    bool empty() const { return m_quests.empty(); }
    // Quests given by / handed in at this thing.
    std::vector<const QuestDef*> givenBy(QuestSourceKind kind, std::string_view id) const;
    std::vector<const QuestDef*> turnedInAt(QuestSourceKind kind, std::string_view id) const;
    // Anything about this block for quests (a giver, a turn-in or a use objective): the client
    // sends UseBlock for it.
    bool blockMatters(std::string_view block) const;
    // Does any quest have a visit objective (the server checks where players are only then)?
    bool anyVisits() const { return m_anyVisits; }

private:
    std::vector<QuestDef> m_quests;
    bool m_anyVisits = false;
};

// "wolf_den" -> "Wolf den" (default names for blocks, places and script keys).
std::string prettyId(std::string_view id);

// The log line for an objective: its own text, or e.g. "Kill Wolf".
std::string objectiveText(const QuestObjective& o, const ItemDatabase* items, const CombatDatabase* combat);

inline constexpr u32 kMaxVisitCount = 50; // a visit objective remembers each place it counted

struct ActiveQuest
{
    std::string id;
    std::vector<u32> progress; // per objective (Collect: unused, the bag counts)
    // Per objective: the places a visit objective has counted (placement keys), so each counts
    // once. Empty for every other kind; may be shorter than `progress`.
    std::vector<std::vector<u64>> visited;
    friend bool operator==(const ActiveQuest&, const ActiveQuest&) = default;
};

// A player's quests: those in progress and those done. Pure rules, no I/O.
class QuestLog
{
public:
    static constexpr size_t kMaxActive = 20;

    std::vector<ActiveQuest> active;
    std::vector<std::string> done; // sorted

    const ActiveQuest* find(std::string_view id) const;
    bool isDone(std::string_view id) const;
    // Why `q` can't be offered now ("" = it can): too low, needs another quest, in progress, done.
    std::string offerBlocker(const QuestDef& q, int level) const;
    bool accept(const QuestDef& q);
    bool abandon(std::string_view id);
    // Something happened (a kill, a gather, ...): adds `n` to every matching objective still short.
    // `viaParty`: a party member made it, so only objectives with `party` count. True if any
    // progress changed.
    bool progress(const QuestDatabase& db, ObjectiveKind kind, std::string_view target, u32 n, bool viaParty = false);
    // Standing in a place of kind `target` (a stamp or town type), whose placement is `place`:
    // each visit objective for it still short counts it once. True if any progress changed.
    bool visit(const QuestDatabase& db, std::string_view target, u64 place, bool viaParty = false);
    // The objective's count so far (Collect: what the bag holds).
    u32 count(const QuestDef& q, const ActiveQuest& a, size_t objective, const Inventory* bag) const;
    bool objectivesMet(const QuestDef& q, const ActiveQuest& a, const Inventory* bag) const;
    // A script set the count of one objective (bq.quests.setProgress): clamped to 0..count. Not
    // collect. True if it changed.
    bool setProgress(const QuestDef& q, size_t objective, u32 value);
    // In progress -> done (a repeatable quest is not remembered as done).
    void complete(const QuestDef& q);

    // JSON for the character record; unknown quests and bad progress are dropped on reading.
    std::string toJson() const;
    static QuestLog fromJson(std::string_view json, const QuestDatabase& db);
    friend bool operator==(const QuestLog&, const QuestLog&) = default;
};

} // namespace bq
