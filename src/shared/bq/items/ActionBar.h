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

namespace bq {

class Inventory;
class ItemDatabase;

inline constexpr int kActionBarSlots = 12; // keys 1-9, 0, -, =

enum class BarKind : u8 { Empty = 0, Action = 1, Item = 2 };
const char* nameOf(BarKind k);                       // "", "action", "item"
std::optional<BarKind> barKindFromString(std::string_view s);

struct BarSlot {
    BarKind kind = BarKind::Empty;
    std::string id; // action id or stackable item id
    friend bool operator==(const BarSlot&, const BarSlot&) = default;
};
using ActionBar = std::array<BarSlot, kActionBarSlots>;

// Built-in actions. Their ids are what bars store, so they must stay stable.
struct ActionDef {
    const char* id;
    const char* name;
    const char* description;
    u32 color; // RGBA button colour
};
std::span<const ActionDef> actionDefs();
const ActionDef* findAction(std::string_view id);

// Empty when the slot may go on a bar; otherwise why not. Items must be placeable props.
std::string validateBarSlot(const BarSlot& s, const ItemDatabase& db);

// A new character's bar: the basic actions, then a shortcut for each placeable it carries.
ActionBar defaultActionBar(const Inventory& inv, const ItemDatabase& db);

// Save format: {"version": 1, "slots": [{"action": "interact"}, {"item": "workbench"}, null, ...]}.
std::string actionBarToJson(const ActionBar& bar);
// Entries that are malformed or no longer valid (removed actions or items) load as empty slots.
std::optional<ActionBar> actionBarFromJson(std::string_view text, const ItemDatabase& db);

} // namespace bq
