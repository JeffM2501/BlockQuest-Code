#pragma once
// Stage 11: the gear roller (docs/ITEMS_AND_CRAFTING.md#rolled-gear). Makes one finished piece of
// gear for a slot, a level and one or two stat focuses, out of the same templates, parts,
// materials, upgrades and affixes crafted gear uses, so a rolled piece is ordinary gear. Pure:
// the same arguments and seed give the same piece. The Artificer uses it for vouchers; loot and
// Stage 12's Artificers Guild can too.
#include "bq/items/Inventory.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bq
{

// The stat focuses a player picks from, each a group of stats.
enum class GearFocus : u8 { Might = 0, Guard, Arcane, Swift, Craft };
inline constexpr size_t kGearFocusCount = 5;
const char* nameOf(GearFocus f);                         // "might", ...
const char* labelOf(GearFocus f);                        // "Might", ...
const char* statsOf(GearFocus f);                        // "damage, attack speed, critical hits", for the window
std::optional<GearFocus> gearFocusFromString(std::string_view s);
// The focus a stat belongs to (none for stats no focus names).
std::optional<GearFocus> focusOfStat(std::string_view stat);

// The slots a commission can be for (weapon, offhand, helm, chest, legs, boots, ring, amulet).
inline constexpr std::array<EquipSlot, 8> kRollSlots = {EquipSlot::Weapon, EquipSlot::Offhand, EquipSlot::Helm, EquipSlot::Chest,
    EquipSlot::Legs, EquipSlot::Boots, EquipSlot::Ring, EquipSlot::Amulet};

// The highest material tier at a level: 1 below level 5, then one more every 5 levels (at most 5).
int rollTierCap(int level);

struct GearRoll
{
    EquipSlot slot = EquipSlot::Weapon;
    int level = 1;                 // 1..100
    std::vector<GearFocus> focus;  // 1 or 2, different
    u64 seed = 0;
    std::string set; // Stage 14: a set id: the piece carries the set's affix first
    std::string affix; // Stage 15: an affix the piece carries first (a rare's unique; checked by the caller)
};

// The piece (uid 0, full durability), or nullopt with `error` set when nothing can be made for
// that slot.
//   template  one for the slot (not a pick), each required part makeable; templates with a
//             part that touches the focus are preferred
//   parts     per part slot, a part that touches the focus if any; optional slots are filled
//             when their part touches the focus, else half the time
//   material  never relics; a tier from cap - 1 to cap (the highest below that if none; the
//             lowest there is if the part has nothing under the cap), those whose bonus touches
//             the focus preferred
//   upgrade   0 .. min(5, level / 6)
//   affixes   1 (2 from level 10), allowed in the slot, those touching the focus first, never a
//             set's; with `set`, its affix is the first (an error if the set has no piece for
//             the slot)
std::optional<GearInstance> rollGear(const ItemDatabase& db, const GearRoll& roll, std::string* error = nullptr);

// Does an affix touch a focus (its "focus" list, else its flat and percent stats)?
bool affixTouches(const AffixDef& a, GearFocus f);

} // namespace bq
