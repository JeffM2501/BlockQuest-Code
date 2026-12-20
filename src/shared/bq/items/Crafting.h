#pragma once
// Crafting rules and the stat pipeline (pure; the server adds station / reach checks).
// See docs/ITEMS_AND_CRAFTING.md.
//
//   refine     recipe inputs -> outputs (ore -> ingot at a forge, log -> planks, ...)
//   craftPart  part template + material -> stackable "part:material", costing part.cost units of
//              the material's refined item
//   assemble   gear template + one part per part slot (from bag slots) -> a unique GearInstance
//   upgrade    +1 level (max 5), costing (2 + level) units of the gear's first part's material
//   applyAffix consume a rune -> add its affix (max 2, no duplicates, slot restrictions, never a
//              set's affix)
//
// Stats:  gear   = (gear.base + sum over parts(part.stats * material.multiplier + material.bonus))
//                  * (1 + 0.08 * upgrade) + sum(affix.flat)
//         player = (base + sum(gear) + sum(set.flat)) * (1 + sum(affix.percent) + sum(set.percent)),
//                  then Lua modifyStats hooks of gear and affix scripts, in equipment order, then
//                  of set bonuses (Stage 14: each bonus whose piece count is worn).
#include <map>
#include "bq/items/Inventory.h"

#include <string>

namespace bq::script
{
class ScriptHost;
}

namespace bq
{

struct CraftResult
{
    bool ok = false;
    std::string error;
    std::string produced; // display text, e.g. "Iron Blade" / "Steel Sword"
    static CraftResult fail(std::string e) { return {false, std::move(e), {}}; }
};

// `addIns` (Stage 10): add-ins of this recipe to take as well; the first output becomes their variant.
CraftResult refine(Inventory& inv, const ItemDatabase& db, const RecipeDef& recipe, const std::vector<const RecipeDef::AddIn*>& addIns = {});
CraftResult craftPart(Inventory& inv, const ItemDatabase& db, const std::string& partId, const std::string& materialId);
// `partSlots[i]` = bag slot holding the part for gear part-slot i (-1 = leave an optional slot empty).
// `upgrade`: the level the gear starts at (a masterwork, Stage 10: 1).
CraftResult assemble(Inventory& inv, const ItemDatabase& db, const std::string& gearId, const std::vector<int>& partSlots, u64 uid, int upgrade = 0);
CraftResult upgrade(Inventory& inv, const ItemDatabase& db, int gearRef);
CraftResult applyAffix(Inventory& inv, const ItemDatabase& db, int gearRef, int runeRef);

u32 upgradeCost(const GearInstance& g);

// Stats of one piece of gear (before percent modifiers and scripts).
StatMap gearStats(const GearInstance& g, const ItemDatabase& db);
// Stage 14: the worn, unbroken pieces of each set (set id -> pieces); sets with none are left out.
std::map<std::string, int> setPieces(const Inventory& inv, const ItemDatabase& db);
// Stage 14: the set bonuses worn (each whose piece count is reached), by set id then pieces.
std::vector<std::pair<const SetDef*, const SetBonus*>> activeSetBonuses(const Inventory& inv, const ItemDatabase& db);
// Final player stats from base + equipment and set bonuses (+ optional Lua hooks).
StatMap playerStats(const StatMap& base, const Inventory& inv, const ItemDatabase& db, script::ScriptHost* scripts = nullptr);
// The limits playerStats keeps movement in (move_speed 0.2-3, jump_power 0.5-2, gather_speed
// 0.1-10), for hooks that run after it (Stage 14 keystones).
void clampPlayerStats(StatMap& stats);
// Glow colour of the brightest glowing affix among equipped gear (0 = none).
u32 playerGlow(const Inventory& inv, const ItemDatabase& db);
// Gathering tool kinds the player has in the weapon slot ("pick", "axe" or "").
std::string equippedTool(const Inventory& inv, const ItemDatabase& db);
// Stage 4: does the equipment satisfy an ability's weapon requirement? "melee" is always met
// (fists work) unless a bow or staff is in the weapon slot; "bow" / "staff" need that weapon;
// "shield" needs a shield in the offhand; "" is always met.
bool hasWeaponFor(const Inventory& inv, const ItemDatabase& db, std::string_view weapon);
// The basic attack for what's equipped: "shoot" (bow), "bolt" (staff) or "strike".
const char* basicAttackFor(const Inventory& inv, const ItemDatabase& db);

} // namespace bq
