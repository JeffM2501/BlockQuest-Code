#pragma once
// Item definitions (data-driven; docs/ITEMS_AND_CRAFTING.md). Loaded from assets:/data/items/*.json;
// any file may contain any of the sections below, and everything is cross-validated.
//
//   materials  what parts are made of (tier, stat multiplier, colour, bonus stats, refined item)
//   parts      modular gear parts: allowed material categories, cost in material units,
//              base stats, visual boxes (attach point / offset / size) for the avatar
//   gear       gear templates: equipment slot, part slots (each accepts some part ids), base stats,
//              tool kind, optional Lua script
//   items      stackable items: raw/refined materials, runes (-> affix), props (-> block)
//   affixes    flat / percent stat modifiers, optional glow, optional Lua script
//   sets       gear sets (Stage 14): a set affix, a seal item, bonuses for 2 and 4 pieces worn
//   recipes    simple input -> output recipes (refining) at a station
#include "bq/core/Types.h"
#include "bq/schema/Definitions.h"

#include <glm/vec3.hpp>

#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace bq::vfs
{
class Vfs;
}

namespace bq
{

class BlockRegistry;

using StatMap = std::map<std::string, double>;

enum class MaterialCategory : u8 { Metal, Wood, Hide, Cloth, Gem, Relic }; // relic: rare boss drops (Stage 5)
std::optional<MaterialCategory> materialCategoryFromString(std::string_view s);
const char* nameOf(MaterialCategory c);

struct MaterialDef
{
    std::string id, name;
    MaterialCategory category = MaterialCategory::Metal;
    i32 tier = 1;
    double multiplier = 1.0; // scales the stats of parts made from it
    u32 color = 0xAAAAAAFF;  // RGBA, used for part visuals
    StatMap bonus;           // added once per part made from it
    std::string item;        // stackable item that supplies one "unit" (e.g. iron_ingot)
};

struct VisualBox
{
    std::string attach = "hand_r"; // avatar attach point (see docs)
    glm::vec3 offset{0.0f};
    glm::vec3 size{0.1f};
    double shade = 1.0;            // multiplies the material colour
};

struct PartDef
{
    std::string id, name;
    std::vector<MaterialCategory> categories;
    i32 cost = 1; // material units
    StatMap stats;
    std::vector<VisualBox> visuals; // drawn when there is no model
    std::string icon; // RPG Awesome icon name for slots (assets/ui/icons.json); empty = initials
    // Stage 7: assets:/models/<model>.bqmodel, built at its socket's origin (docs/MODELS_AND_ANIMATION.md).
    std::string model;                                   // default/fallback model
    std::unordered_map<std::string, std::string> models; // optional body-type / fit-key / tag overrides
    std::string socket; // the wearer's socket (default: the first visual's attach point, else hand_r)
    bool accepts(MaterialCategory c) const;
    bool hasAnyModel() const { return !model.empty() || !models.empty(); }
    const std::string& resolveModel(std::string_view speciesId = {}, std::string_view bodyTypeId = {},
        std::span<const std::string> fitKeys = {}, std::span<const std::string> tags = {}) const;
};

struct GearPartSlot
{
    std::string name;                // e.g. "blade"
    std::vector<std::string> accepts; // part ids
    bool optional = false;
};

struct GearDef
{
    std::string id, name;
    EquipSlot slot = EquipSlot::None;
    std::vector<GearPartSlot> parts;
    StatMap stats;
    std::string tool;   // "pick", "axe", "" (gathering tool kind)
    std::string script; // optional assets:/scripts/... hook module
    std::string weapon; // Stage 4: "melee", "dagger" (Stage 14), "bow", "staff", "shield" (abilities may require one); defaults by slot
    std::string icon;   // RPG Awesome icon name for slots; empty = initials
};

enum class ItemCategory : u8 { Material, Refined, Rune, Prop, Misc, Consumable, Mount }; // consumable: Stage 9; mount: Stage 15
const char* nameOf(ItemCategory c); // "material", "refined", "rune", "prop", "misc", "consumable", "mount"

// What using a consumable does (Stage 9; docs/ITEMS_AND_CRAFTING.md#consumables).
struct ConsumableDef
{
    enum class When : u8 { Any, Combat, OutOfCombat };
    std::string cooldownGroup;            // items in one group share a cooldown (default: the item id)
    double cooldown = 0.0;                // seconds
    double castTime = 0.0;                // seconds standing still (moving or taking damage interrupts)
    When when = When::Any;
    double heal = 0.0, mana = 0.0, stamina = 0.0;
    std::vector<std::string> applyStatus; // status ids applied to the user
    std::vector<std::string> clearStatus; // status ids removed; "harmful" = every harmful status
};
// The id a consumable cooldown group travels under in CharacterState.cooldowns (next to ability
// hashes): the hash of "item:<group>".
u32 itemCooldownHash(std::string_view group);
// A station block name for messages, with its article: "alchemy_table" -> "an alchemy table".
std::string stationPhrase(std::string_view block);

// A variant of a consumable (Stage 10 recipe add-ins; docs/ITEMS_AND_CRAFTING.md#add-ins): made by
// crafting it with an add-in; its name goes in front of the item's and its bonuses add to what the
// consumable does. A stack's variant is one id, or several joined with '+' ("clarifying+potent").
struct ItemVariant
{
    std::string id, name;
    double heal = 0.0, mana = 0.0, stamina = 0.0;
    std::vector<std::string> applyStatus;
};

// A Bridle (Stage 15; docs/ITEMS_AND_CRAFTING.md#mounts): using it summons its mount, which is
// riding `status` (a status with a mount look); using it again, or any Bridle, dismounts.
struct MountItemDef
{
    std::string status;
    int level = 1;          // to buy it and to ride
    double castTime = 2.0;  // seconds standing still, out of combat
};

struct StackItemDef
{
    std::string id, name;
    ItemCategory category = ItemCategory::Misc;
    u32 maxStack = 64;
    u32 color = 0xCCCCCCFF;
    std::string affix;      // runes: the affix they apply
    std::string placeBlock; // props: the block they place
    u32 value = 0;          // gold, per item (Stage 6A; defaults by category)
    std::string icon;       // RPG Awesome icon name for slots; empty = initials
    std::optional<ConsumableDef> consumable; // set for (and only for) ItemCategory::Consumable
    std::optional<MountItemDef> mount;       // set for (and only for) ItemCategory::Mount (Stage 15)
    std::string teaches;    // recipe scrolls (Stage 10): the recipe using it teaches
    std::vector<ItemVariant> variants; // consumables (Stage 10): what recipe add-ins make of it
    std::vector<std::string> tags;     // Stage 13: trade kinds merchants may prefer ("herb", "food")
    const ItemVariant* variant(std::string_view variantId) const;
};

struct AffixDef
{
    std::string id, name;
    StatMap flat, percent;
    std::optional<u32> glow; // RGBA light colour if the affix makes the wearer glow
    std::string script;
    std::vector<EquipSlot> slots; // empty = any
    // Stage 11: the gear roller's stat focuses it counts for ("might", ...; GearRoller.h). Empty:
    // worked out from flat and percent. Scripted affixes name theirs.
    std::vector<std::string> focus;
    bool heroic = false; // Stage 15: only from its Heroic rune; the gear roller never picks it (docs/DUNGEONS.md#heroic)
    bool unique = false; // Stage 15: only on a rare creature's unique gear; never rolled (docs/COMBAT.md#rare-creatures)
};

// A gear set (Stage 14 milestone 9; docs/ITEMS_AND_CRAFTING.md#gear-sets). Its pieces are gear with
// its affix; worn pieces count once each (broken ones don't), and every bonus whose `pieces` is
// reached adds its stats (and runs its script's modifyStats). Pieces come from the Artificer, for the
// set's seal (a stackable item level `level` creatures drop) in place of a voucher.
struct SetBonus
{
    int pieces = 2;
    StatMap flat, percent;
    std::string script; // optional assets:/scripts/... module with modifyStats (and tooltip)
};
struct SetDef
{
    std::string id, name;
    std::string affix; // the affix its pieces carry
    std::string seal;  // the item the Artificer takes for a piece
    int level = 20;    // the character level a piece needs commissioning at
    std::vector<SetBonus> bonuses; // by pieces, fewest first
};

struct ItemAmount
{
    std::string item;
    u32 count = 1;
};

struct RecipeDef
{
    std::string id, name;
    std::string station; // block name of the required station ("" = anywhere)
    std::vector<ItemAmount> inputs, outputs;
    std::string skill;   // Stage 10 (docs/SKILLS.md): the skill crafting it trains ("" = none)
    u32 xp = 0;          // ... and by how much per craft
    int minLevel = 1;    // ... and the level it needs (Stage 10 milestone 7)
    bool basic = true;   // every character knows it; false: learned from a recipe scroll (milestone 9)
    // Optional add-ins (milestone 10): extra items a craft may take, each turning the first output
    // into a variant; at most addInSlots of them per craft.
    struct AddIn
    {
        std::string item;
        u32 count = 1;
        std::string variant; // of the first output item
    };
    std::vector<AddIn> addIns;
    int addInSlots = 0;
    const AddIn* addIn(std::string_view item) const;
};

// Loot table (assets:/data/loot/*.json): `rolls` weighted picks, each giving min..max of an item
// (or of a part in a material, via `variant`).
struct LootEntry
{
    std::string item, variant;
    u32 min = 1, max = 1;
    u32 weight = 1;
};
struct LootTable
{
    std::string id;
    u32 rollsMin = 1, rollsMax = 1;
    std::vector<LootEntry> entries;
    u32 goldMin = 0, goldMax = 0; // Stage 6A: "gold": [min, max] paid on top of the rolls
};

// A merchant (Stage 6A, assets/data/vendors; docs/SOCIAL.md). Stands at `npc_anchor` markers whose
// tag is its id, as the creature `creature` (an npc).
struct VendorEntry
{
    std::string item, variant; // a stackable item, or a part + material
    u32 count = 1;             // per purchase
    u32 price = 0;             // per purchase (0 = value x count x markup)
    i32 stock = -1;            // per restock (-1 = unlimited)
    std::string needsTier;     // Stage 11 ("requires" in the file): a standing tier with the vendor's faction ("honored"; "" = anyone)
    // Stage 16: a finished piece of gear instead of `item` ("gear": id, "parts": {slot: "part:material"}).
    struct Part
    {
        std::string slot, part, material;
    };
    std::string gear;
    std::vector<Part> parts;
    const std::string& id() const { return gear.empty() ? item : gear; }
};
struct VendorDef
{
    std::string id, name, creature;
    std::string faction; // Stage 11: whose standing sets prices and `requires` ("" = its creature's faction)
    std::vector<VendorEntry> sells;
    std::vector<std::string> buys; // categories: material, refined, rune, prop, misc, part, gear
    double sellRate = 0.25;        // what it pays, as a fraction of value
    // Stage 13: trade kinds (Inventory.h tradeKinds) it pays `preferRate` for, bought even when
    // their category isn't in `buys` (a tailor: cloth and hide, leather armour too).
    std::vector<std::string> prefers;
    double preferRate = 0.0;
    // Stage 13: a pawn shop puts what players sell it back on sale, at value x markup, `after`
    // seconds later, for `lasts` seconds; at most `max` things at once (the oldest go first).
    struct Resale
    {
        double markup = 2.0, after = 3600.0, lasts = 86400.0;
        u32 max = 24;
    };
    std::optional<Resale> resale;
    // Stage 13: a wholesaler pays more for bigger stacks (sell_rate rising evenly to `sellRate` for
    // a full stack) and sells for less in bulk: `step` off for each `per` units past the first,
    // at most `most` (Inventory.h bulkSellRate, bulkDiscount).
    struct Bulk
    {
        double sellRate = 0.0;
        u32 per = 20;
        double step = 0.1, most = 0.3;
    };
    std::optional<Bulk> bulk;
    // Stage 13: it pays more as the player's standing with its faction rises: the standing tier's
    // discount added to every rate (the Artificer: 0.55 at Neutral, 0.70 at Exalted).
    bool standingPays = false;
    double markup = 1.0;
    double restockSeconds = 300.0;
    bool bank = false;    // Stage 9: a banker; talking to it opens the player's bank, not a shop
    bool repairs = false; // Stage 9: repairs gear (smiths)
    bool broker = false;  // Stage 13: a Broker; talking to it opens the market, not a shop
    bool bazaar = false;  // Stage 13 milestone 7: a Bazaar Steward; it rents the town's stalls
    bool stall = false;   // and a stall merchant: it stands at a rented stall and sells its goods
    bool consign = false; // milestone 9: the Consigner: it sells players' goods left with it, for a cut
};

class ItemDatabase
{
public:
    // Parse one JSON file's sections into the database. Errors are appended (with the file name).
    void parse(std::string_view json, const std::string& sourceName, std::vector<std::string>& errors);
    // Cross-reference checks once everything is parsed (blocks may be null in pure tests).
    void validate(const BlockRegistry* blocks, std::vector<std::string>& errors);
    // Load assets:/data/items/**.json. Returns false with the first error.
    bool load(const vfs::Vfs& vfs, const BlockRegistry* blocks, std::string* error);

    const MaterialDef* material(std::string_view id) const;
    const PartDef* part(std::string_view id) const;
    const GearDef* gear(std::string_view id) const;
    const StackItemDef* item(std::string_view id) const;
    const AffixDef* affix(std::string_view id) const;
    const RecipeDef* recipe(std::string_view id) const;
    const LootTable* lootTable(std::string_view id) const;
    const VendorDef* vendor(std::string_view id) const;
    const SetDef* set(std::string_view id) const;
    // The set whose affix this is (Stage 14), or null.
    const SetDef* setOfAffix(std::string_view affixId) const;
    const std::vector<SetDef>& sets() const { return m_sets; }
    const std::vector<VendorDef>& vendors() const { return m_vendors; }
    // A consumable with its variant's bonuses added (Stage 10); unknown variant ids add nothing.
    ConsumableDef consumable(const StackItemDef& item, std::string_view variant) const;
    // The variant ids of a stack's variant string, and the string for a set of them (sorted, '+').
    static std::vector<std::string> splitVariant(std::string_view variant);
    static std::string joinVariant(std::vector<std::string> ids);
    // Gold value of one stackable item or one part made of `variant` (Stage 6A). Gear: itemValue()
    // in Inventory.h.
    u32 valueOf(std::string_view item, std::string_view variant = {}) const;
    // Material whose refined item is `itemId` (e.g. iron_ingot -> iron).
    const MaterialDef* materialForItem(std::string_view itemId) const;

    const std::vector<MaterialDef>& materials() const { return m_materials; }
    const std::vector<PartDef>& parts() const { return m_parts; }
    const std::vector<GearDef>& gearTemplates() const { return m_gear; }
    const std::vector<StackItemDef>& items() const { return m_items; }
    const std::vector<AffixDef>& affixes() const { return m_affixes; }
    const std::vector<RecipeDef>& recipes() const { return m_recipes; }
    const std::vector<LootTable>& lootTables() const { return m_loot; }

    // Stable 32-bit ids for the wire (appearance replication): FNV-1a of the id string.
    static u32 hashId(std::string_view id);
    const GearDef* gearByHash(u32 h) const;
    const PartDef* partByHash(u32 h) const;
    const MaterialDef* materialByHash(u32 h) const;
    const AffixDef* affixByHash(u32 h) const;

    // Name to show for a stackable id or part:material variant.
    std::string displayName(std::string_view item, std::string_view variant = {}) const;
    u32 maxStack(std::string_view item) const;

private:
    void index();
    std::vector<MaterialDef> m_materials;
    std::vector<PartDef> m_parts;
    std::vector<GearDef> m_gear;
    std::vector<StackItemDef> m_items;
    std::vector<AffixDef> m_affixes;
    std::vector<RecipeDef> m_recipes;
    std::vector<LootTable> m_loot;
    std::vector<VendorDef> m_vendors;
    std::vector<SetDef> m_sets;
    std::unordered_map<u32, size_t> m_gearHash, m_partHash, m_materialHash, m_affixHash;
};

} // namespace bq
