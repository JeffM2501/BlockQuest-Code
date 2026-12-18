#pragma once
// NPC dialogue trees (Stage 11 milestone 8; docs/DIALOGUE.md). assets:/data/dialogue/*.json:
// each dialogue belongs to one or more npc creatures and is a graph of nodes, each a line the npc
// says and the player's choices. Choices can need conditions (level, class, a quest's state,
// standing, the hour, an item) and run actions (open the npc's quests and services, its shop,
// accept a quest, or tell Lua). The server walks the graph; the client only shows a node.
#include "bq/core/Types.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bq
{

class CombatDatabase;
class FactionDatabase;
class Inventory;
class ItemDatabase;
class QuestDatabase;
class QuestLog;
namespace vfs
{
class Vfs;
}

inline constexpr size_t kMaxDialogueChoices = 12;   // per node
inline constexpr size_t kMaxDialogueText = 1024;    // a node's line
inline constexpr size_t kMaxDialogueChoiceText = 200;

// A quest's state for a condition: never taken (none), on it (active), on it with the objectives
// met (ready), handed in (done), or one the player could take now (available: level and
// prerequisites; not standing).
enum class DialogueQuestState : u8 { None, Active, Ready, Done, Available };
const char* nameOf(DialogueQuestState s);

// What a condition is checked against: the player as the server sees them.
struct DialogueContext
{
    int level = 1;
    std::string cls;
    const QuestLog* log = nullptr;
    const QuestDatabase* quests = nullptr;
    const Inventory* bag = nullptr;
    const FactionDatabase* factions = nullptr;
    std::function<i32(std::string_view)> standing; // with a faction (0 when unset)
    double hour = 12.0;                            // game time of day, 0..24
};

// Every field that is set must hold. In the file: {"level": 3} (at least), {"max_level": 9},
// {"class": "fighter"}, {"quest": "id", "state": "done"}, {"standing": {"faction": f, "tier": t}}
// (at least that tier), {"hours": [18, 6]} (wraps past midnight), {"item": "id", "count": 2}, and
// {"not": {...}}.
struct DialogueCondition
{
    int minLevel = 0, maxLevel = 0; // 0 = no bound
    std::string cls;
    std::string quest;
    DialogueQuestState questState = DialogueQuestState::Done;
    std::string faction, tier;
    std::optional<std::pair<double, double>> hours;
    std::string item;
    u32 itemCount = 1;
    std::vector<DialogueCondition> negated; // "not": holds when none of these holds (0 or 1 entries)

    bool empty() const;
    bool holds(const DialogueContext& ctx) const;
};

enum class DialogueActionKind : u8
{
    Services,    // "services": the npc's usual window (quests, shop, bind, heal, travel)
    Shop,        // "shop": straight to its shop
    AcceptQuest, // {"accept_quest": id}: take the quest (the usual checks)
    Script,      // {"script": key}: OnDialogueAction for Lua
    Charter,     // "charter" (Stage 12): ends the conversation and opens the company charter form
    Hall,        // "hall" (Stage 12): ends the conversation and opens this clerk's company hall ledger
    Respec,      // "respec" (Stage 14): ends the conversation and opens the talents, with resets for gold
};
const char* nameOf(DialogueActionKind k);

struct DialogueAction
{
    DialogueActionKind kind = DialogueActionKind::Services;
    std::string arg; // quest id / script key
};

struct DialogueChoice
{
    std::string text;
    DialogueCondition when; // "if"
    std::string next;       // node id; "" = the conversation ends (unless an action opens a window)
    std::vector<DialogueAction> actions; // "do"
};

struct DialogueNode
{
    std::string id;
    std::string text; // "{name}" becomes the player's name
    std::vector<DialogueChoice> choices;
};

struct DialogueStart
{
    DialogueCondition when;
    std::string node;
};

struct DialogueDef
{
    std::string id;
    std::vector<std::string> npcs;     // creature ids (each an npc; each in one dialogue at most)
    std::vector<DialogueStart> start;  // the first whose condition holds; none: no dialogue now
    std::vector<DialogueNode> nodes;
    std::string source;

    const DialogueNode* node(std::string_view nodeId) const;
    // The node to open on, or null when no start holds.
    const DialogueNode* opening(const DialogueContext& ctx) const;
};

class DialogueDatabase
{
public:
    void parse(std::string_view json, const std::string& sourceName, std::vector<std::string>& errors);
    // Cross-references; null databases skip their checks.
    void validate(const CombatDatabase* combat, const QuestDatabase* quests, const FactionDatabase* factions, const ItemDatabase* items,
        std::vector<std::string>& errors) const;
    // Every assets:/data/dialogue/*.json (none is fine). False with the first error.
    bool load(const vfs::Vfs& vfs, const CombatDatabase* combat, const QuestDatabase* quests, const FactionDatabase* factions,
        const ItemDatabase* items, std::string* error);

    const DialogueDef* find(std::string_view id) const;
    const DialogueDef* forNpc(std::string_view creature) const;
    const std::vector<DialogueDef>& dialogues() const { return m_dialogues; }
    bool empty() const { return m_dialogues.empty(); }

private:
    std::vector<DialogueDef> m_dialogues;
};

// ---- rumors (milestone 9; docs/DIALOGUE.md#rumors) -------------------------------------------
// assets:/data/rumors/*.json: lines a player overhears in town, near townsfolk, at a tavern or at
// a market. Each is heard once per character; most carry a lead, a hint at a quest shown in the
// quest log until the quest is taken.

inline constexpr size_t kMaxRumorText = 400;
inline constexpr size_t kMaxRumorsHeard = 1024; // per character

// Where a rumor can be overheard (a mask).
enum RumorPlace : u8
{
    kRumorTownsfolk = 1, // near a walking townsperson (not a guard)
    kRumorTavern = 2,    // near a town's tavern (its night spot)
    kRumorMarket = 4,    // near a merchant
    kRumorAnywhere = 7,
};

struct RumorDef
{
    std::string id;
    std::string text;           // what is overheard
    u8 where = kRumorAnywhere;  // "where": ["townsfolk", "tavern", "market"]; default all
    DialogueCondition when;     // "if"
    std::string leadQuest;      // "lead": {"quest": id, "text": ...}: shown until the quest is taken or done
    std::string leadText;
    std::string source;
};

class RumorDatabase
{
public:
    void parse(std::string_view json, const std::string& sourceName, std::vector<std::string>& errors);
    void validate(const CombatDatabase* combat, const QuestDatabase* quests, const FactionDatabase* factions, const ItemDatabase* items,
        std::vector<std::string>& errors) const;
    // Every assets:/data/rumors/*.json (none is fine). False with the first error.
    bool load(const vfs::Vfs& vfs, const CombatDatabase* combat, const QuestDatabase* quests, const FactionDatabase* factions, const ItemDatabase* items,
        std::string* error);
    const RumorDef* find(std::string_view id) const;
    const std::vector<RumorDef>& rumors() const { return m_rumors; }
    bool empty() const { return m_rumors.empty(); }
    // What this player could overhear at `places` now: not heard yet (`heard` sorted), its
    // condition holds, and its lead's quest neither taken nor done.
    std::vector<const RumorDef*> hearable(const DialogueContext& ctx, u8 places, const std::vector<std::string>& heard) const;
    // Whether a heard rumor's lead is still open (its quest not taken or done).
    static bool leadOpen(const RumorDef& r, const QuestLog& log);

private:
    std::vector<RumorDef> m_rumors;
};

// "{name}" -> the player's name.
std::string dialogueText(std::string_view text, std::string_view playerName);

} // namespace bq
