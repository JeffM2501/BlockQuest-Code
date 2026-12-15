#pragma once
// Action bar (ADR-0015): a row of buttons for actions (interact, pick up, open windows, and from
// Stage 4 abilities), plus shortcuts to placeable items. The server owns each character's bar:
// it validates every edit, saves the bar by character name and sends it on join (ActionBarState).
// Clients draw it, run its actions and send edits as PlayerActions (SetBarSlot / SwapBarSlots).
#include "bq/core/Types.h"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bq
{

class CombatDatabase;
class Inventory;
class ItemDatabase;
struct AbilityDef;

inline constexpr int kActionBarSlots = 12; // keys 1-9, 0, -, =

enum class BarKind : u8 { Empty = 0, Action = 1, Item = 2, Ability = 3 }; // Ability: Stage 4
const char* nameOf(BarKind k);                       // "", "action", "item", "ability"
std::optional<BarKind> barKindFromString(std::string_view s);

struct BarSlot
{
    BarKind kind = BarKind::Empty;
    std::string id; // action id or stackable item id
    friend bool operator==(const BarSlot&, const BarSlot&) = default;
};
using ActionBar = std::array<BarSlot, kActionBarSlots>;

// Built-in actions. Their ids are what bars store, so they must stay stable.
struct ActionDef
{
    const char* id;
    const char* name;
    const char* description;
    u32 color;        // RGBA button colour
    const char* icon; // RPG Awesome icon name
};
std::span<const ActionDef> actionDefs();
const ActionDef* findAction(std::string_view id);

// Empty when the slot may go on a bar; otherwise why not. Items must be consumables (placeable
// props are placed from the crafting menu on the right of the HUD);
// abilities must exist in the combat data (whether the character knows one is checked on use).
std::string validateBarSlot(const BarSlot& s, const ItemDatabase& db, const CombatDatabase* combat = nullptr);

// A new character's bar: Auto Attack, its abilities, then Interact. The rest is free for skills.
ActionBar defaultActionBar(const Inventory& inv, const ItemDatabase& db, const std::vector<const AbilityDef*>& abilities = {});
// Put abilities the bar doesn't have yet into its first empty slots (new class, level up).
// Returns how many were added.
int addAbilitiesToBar(ActionBar& bar, const std::vector<const AbilityDef*>& abilities);
// Put Auto Attack on a bar that lacks it (bars saved before it existed): the first slot if it's
// free, else the first free one. True if it changed the bar.
bool ensureAutoAttack(ActionBar& bar);

// Save format: {"version": 1, "slots": [{"action": "interact"}, {"item": "workbench"}, null, ...]}.
std::string actionBarToJson(const ActionBar& bar);
// Entries that are malformed or no longer valid (removed actions or items) load as empty slots.
std::optional<ActionBar> actionBarFromJson(std::string_view text, const ItemDatabase& db, const CombatDatabase* combat = nullptr);

} // namespace bq
