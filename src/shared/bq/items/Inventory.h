#pragma once
// Server-authoritative player inventory: 36 bag slots + 9 equipment slots.
// Slot references: 0..35 bag, kEquipBase + 0..8 equipment (Weapon, Offhand, Helm, Chest, Legs,
// Boots, Ring 1, Ring 2, Amulet). Every mutation marks the touched slots dirty so the server can
// send compact InventoryDelta messages.
#include "bq/items/ItemData.h"

#include <array>
#include <optional>
#include <set>
#include <string>
#include <variant>
#include <vector>

namespace bq
{

struct ItemStack
{
    std::string item;    // stackable item id, or a part id
    std::string variant; // material id for parts ("blade" + "iron"), empty otherwise
    u32 count = 0;
    bool sameKind(const ItemStack& o) const { return item == o.item && variant == o.variant; }
    friend bool operator==(const ItemStack&, const ItemStack&) = default;
};

struct GearPartInstance
{
    std::string slot;     // gear template part-slot name ("blade")
    std::string part;     // part id
    std::string material; // material id
    friend bool operator==(const GearPartInstance&, const GearPartInstance&) = default;
};

inline constexpr int kMaxDurability = 100; // Stage 9: gear wears from this down to 0 (broken)

struct GearInstance
{
    u64 uid = 0;
    std::string gear; // gear template id
    std::vector<GearPartInstance> parts;
    std::vector<std::string> affixes; // at most kMaxAffixes
    i32 upgrade = 0;                  // 0..kMaxUpgrade
    i32 durability = kMaxDurability;  // Stage 9: 0..kMaxDurability; 0 = broken (no stats, affixes or hooks)
    bool broken() const { return durability <= 0; }
    friend bool operator==(const GearInstance&, const GearInstance&) = default;
};

using SlotContent = std::variant<std::monostate, ItemStack, GearInstance>;

inline constexpr int kInventorySlots = 36;
inline constexpr int kEquipSlots = 9;
inline constexpr int kEquipBase = 100;
inline constexpr int kMaxAffixes = 2;
inline constexpr int kMaxUpgrade = 5;

// Gold value of one unit of a slot's contents (gear: its parts, upgrades and affixes), and the
// category vendor "buys" lists match (material, refined, rune, prop, misc, part, gear). Stage 6A.
u32 itemValue(const ItemDatabase& db, const SlotContent& c);
// What a purchase of a vendor's entry gives: a stack, or (Stage 16) a finished piece of gear numbered `uid`.
SlotContent vendorGoods(const VendorEntry& e, u64 uid = 0);
// What's wrong with a piece written in data (quest rewards, vendors): the rules of assembling it at a
// workbench and adding runes and upgrades. Each starts with the gear's id.
std::vector<std::string> gearProblems(const ItemDatabase& db, const GearInstance& g);
// Gold to bring a piece back to full durability: its value x the share it has lost x rate (at
// least 1 when anything is missing). Stage 9, game.json durability.repair_rate.
u32 repairCost(const ItemDatabase& db, const GearInstance& g, double rate);
// "Swift Steel Sword +1": affixes, the first part's material, the template's name, the upgrade.
std::string gearName(const GearInstance& g, const ItemDatabase& db);
std::string tradeCategory(const ItemDatabase& db, const SlotContent& c);
// Stage 13: the trade kinds a merchant's `prefers` list matches (docs/SOCIAL.md#merchants): the
// trade category; for gear, its slot kind (weapon, armour, tool, jewellery), `affixed` when it has
// affixes, and the material category most of it is made of; for a part, its material's category; for a stack, the category
// of the material it supplies and the item's tags (herb, food, ...).
std::vector<std::string> tradeKinds(const ItemDatabase& db, const SlotContent& c);
// Stage 13 milestone 6: its material tier, for the market's tier filter: gear, the highest of its
// parts' materials; a part, its material's; a stack, the material it supplies; 0 for none.
i32 tradeTier(const ItemDatabase& db, const SlotContent& c);
// What a merchant pays for one, as a fraction of value: `preferRate` when one of the kinds is in
// `prefers`, else `sellRate` when the category is in `buys`; nothing when it doesn't buy it.
std::optional<double> merchantRate(const ItemDatabase& db, const SlotContent& c, const std::vector<std::string>& buys, double sellRate,
    const std::vector<std::string>& prefers, double preferRate);
// Gold for one unit at that rate: at least 1 for anything with a value.
u32 sellPriceEach(const ItemDatabase& db, const SlotContent& c, double rate);
// Stage 13: a wholesaler's rate for `count` of an item that stacks to `maxStack`: `rate` rising
// evenly to `fullRate` at a full stack (never below `rate`).
double bulkSellRate(double rate, double fullRate, u32 count, u32 maxStack);
// Stage 13: the fraction off `units` bought at once: `step` for each `per` past the first, at most `most`.
double bulkDiscount(u32 units, u32 per, double step, double most);
// What a merchant pays for one of `c` (a stack: as sold whole), its bulk rate included; nothing
// when it doesn't buy it.
std::optional<double> vendorPays(const ItemDatabase& db, const SlotContent& c, const VendorDef& v);
// The merchant in the data that pays most for it (bankers aside; the first of equals), and its rate.
const VendorDef* bestMerchantFor(const ItemDatabase& db, const SlotContent& c, double* rate = nullptr);

// Equipment index for a slot type (rings: 6 or 7; `second` picks ring 2). -1 for None.
int equipIndexFor(EquipSlot slot, bool second = false);
EquipSlot equipSlotForIndex(int index);
const char* equipSlotName(int index);

class Inventory
{
public:
    static bool isBag(int ref) { return ref >= 0 && ref < kInventorySlots; }
    static bool isEquip(int ref) { return ref >= kEquipBase && ref < kEquipBase + kEquipSlots; }
    static bool valid(int ref) { return isBag(ref) || isEquip(ref); }

    const SlotContent& at(int ref) const;
    SlotContent& at(int ref);
    void set(int ref, SlotContent c);

    // Adds as much as fits (merging into existing stacks first). Returns the leftover count.
    u32 add(ItemStack s, const ItemDatabase& db);
    // Places gear in the first empty bag slot. False if the bag is full.
    bool addGear(GearInstance g);
    u32 count(const std::string& item, const std::string& variant = {}) const;
    // Removes exactly n or nothing.
    bool take(const std::string& item, const std::string& variant, u32 n);
    int freeBagSlots() const;

    // Move / split / merge / swap. count = 0 moves the whole stack. Returns "" or an error.
    std::string move(int from, int to, u32 count, const ItemDatabase& db);
    // Equip gear from a bag slot into its equipment slot (swapping out what was there).
    std::string equip(int from, const ItemDatabase& db);
    std::string unequip(int equipRef);

    // Equipped gear that works: broken pieces (durability 0) are left out, so they give no stats,
    // affixes, glow or hooks. They still show on the character (appearanceOf uses gearAt).
    std::vector<const GearInstance*> equipped() const;
    const GearInstance* gearAt(int ref) const;
    GearInstance* gearAt(int ref);

    std::vector<int> takeDirty();
    void markAllDirty();

private:
    std::array<SlotContent, kInventorySlots> m_bag;
    std::array<SlotContent, kEquipSlots> m_equip;
    std::set<int> m_dirty;
};

} // namespace bq
