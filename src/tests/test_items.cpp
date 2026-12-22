#include <doctest.h>

#include "bq/items/Crafting.h"
#include "bq/items/GearRoller.h"
#include "bq/items/Inventory.h"
#include "bq/items/ItemData.h"
#include "bq/schema/Definitions.h"
#include "bq/script/ScriptHost.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/world/BlockRegistry.h"

#include <algorithm>
#include <memory>
#include <map>
#include <set>

using namespace bq;

namespace
{

// Real shipped content, loaded once (blocks are needed to validate stations and props).
struct Content
{
    vfs::AssetSystem assets;
    BlockRegistry blocks;
    ItemDatabase db;
    bool ok = false;
    std::string error;
    Content()
    {
        if (!vfs::initAssetSystem(assets, CommandLine{})) return;
        blocks = BlockRegistry(parseBlockDefs(assets.vfs.readText("assets:/data/blocks/core.json").value_or("")).items);
        ok = db.load(assets.vfs, &blocks, &error);
    }
};

Content& content()
{
    static Content c;
    return c;
}

const ItemDatabase& db()
{
    REQUIRE_MESSAGE(content().ok, content().error);
    return content().db;
}

int slotOf(const Inventory& inv, const std::string& item, const std::string& variant = {})
{
    for (int i = 0; i < kInventorySlots; ++i)
        if (const auto* s = std::get_if<ItemStack>(&inv.at(i)); s && s->item == item && s->variant == variant) return i;
    return -1;
}

int gearSlot(const Inventory& inv)
{
    for (int i = 0; i < kInventorySlots; ++i)
        if (std::holds_alternative<GearInstance>(inv.at(i))) return i;
    return -1;
}

GearInstance makeGear(const std::string& gear, std::vector<GearPartInstance> parts, int upgrade = 0, std::vector<std::string> affixes = {})
{
    GearInstance g;
    g.uid = 1;
    g.gear = gear;
    g.parts = std::move(parts);
    g.upgrade = upgrade;
    g.affixes = std::move(affixes);
    return g;
}

} // namespace

TEST_CASE("items: shipped data loads and validates")
{
    const auto& d = db();
    CHECK(d.materials().size() == 13);     // + gravesteel and warden (Stage 5), wolf leather (Stage 8)
    CHECK(d.gearTemplates().size() == 15); // + bow and staff (Stage 4), Warden's Edge (Stage 5), dagger (Stage 14), fishing rod (Stage 15)
    CHECK(d.gear("dagger")->weapon == "dagger");
    CHECK(d.gear("bow")->weapon == "bow");
    CHECK(d.gear("sword")->weapon == "melee"); // weapons default to melee
    CHECK(d.gear("shield")->weapon == "shield");
    CHECK(d.affixes().size() == 33); // + lifedrinker (Stage 5); enduring, tireless, climbers, fleet (climbing); six stat affixes (Stage 11); fortitude, four set affixes (Stage 14); four Heroic rune affixes (Stage 15); eight rare unique affixes (Stage 15)
    CHECK(d.material("warden")->category == MaterialCategory::Relic);
    CHECK(d.material("steel")->tier == 3);
    CHECK(d.materialForItem("iron_ingot")->id == "iron");
    CHECK(d.recipe("smelt_iron")->station == "forge");
    CHECK(d.item("rune_swift")->affix == "swift");
    CHECK(d.maxStack("blade") == 16); // parts stack to 16
    CHECK(d.maxStack("iron_ore") == 64);
    CHECK(d.displayName("blade", "steel") == "Steel Blade");
    // Every equipment slot has at least one gear template.
    for (int i = 0; i < kEquipSlots; ++i)
    {
        bool found = false;
        for (const auto& g : d.gearTemplates()) found |= equipIndexFor(g.slot) == i || equipIndexFor(g.slot, true) == i;
        CHECK_MESSAGE(found, equipSlotName(i));
    }
    // Hashes round-trip (used by appearance replication).
    CHECK(d.gearByHash(ItemDatabase::hashId("sword"))->id == "sword");
    CHECK(d.materialByHash(ItemDatabase::hashId("oak"))->id == "oak");
    CHECK(d.partByHash(ItemDatabase::hashId("nope")) == nullptr);
}

TEST_CASE("items: validation reports bad data")
{
    BlockRegistry blocks(parseBlockDefs(R"({"blocks":[{"id":0,"name":"air","solid":false,"render":"none"},{"id":1,"name":"workbench"}]})").items);
    ItemDatabase d;
    std::vector<std::string> errors;
    d.parse(R"({
        "materials": [ { "id": "iron", "category": "metal", "item": "iron_ingot" },
                       { "id": "glass", "category": "crystal" } ],
        "parts":     [ { "id": "blade", "categories": ["metal"], "cost": 3 } ],
        "gear":      [ { "id": "sword", "slot": "weapon", "parts": [ { "name": "blade", "accepts": ["blade", "ghost_part"] } ] },
                       { "id": "tail", "slot": "tail", "parts": [] } ],
        "items":     [ { "id": "iron_ingot", "category": "refined" },
                       { "id": "rune_x", "category": "rune", "affix": "nothing" },
                       { "id": "anvil", "category": "prop", "place_block": "anvil" } ],
        "recipes":   [ { "id": "r", "station": "forge", "inputs": [ { "item": "copper", "count": 1 } ], "outputs": [ { "item": "iron_ingot" } ] } ]
    })",
        "test.json", errors);
    d.validate(&blocks, errors);
    auto has = [&](const std::string& needle)
    {
        for (const auto& e : errors)
            if (e.find(needle) != std::string::npos) return true;
        return false;
    };
    CHECK(has("crystal"));       // unknown material category
    CHECK(has("ghost_part"));    // gear references a missing part
    CHECK(has("tail"));          // unknown equip slot
    CHECK(has("nothing"));       // rune with an unknown affix
    CHECK(has("anvil"));         // prop for a missing block
    CHECK(has("forge"));         // recipe station that is not a block
    CHECK(has("copper"));        // unknown recipe input
    CHECK_FALSE(has("iron_ingot'")); // valid references are not reported

    std::vector<std::string> dup;
    ItemDatabase d2;
    d2.parse(R"({"items":[{"id":"a"},{"id":"a"}]})", "dup.json", dup);
    d2.validate(nullptr, dup);
    CHECK(!dup.empty());

    std::vector<std::string> bad;
    ItemDatabase d3;
    d3.parse("{ not json", "bad.json", bad);
    CHECK(!bad.empty());
}

TEST_CASE("items: gear stat pipeline")
{
    const auto& d = db();
    // Iron blade + oak hilt, no guard: damage 2 + 6*1.3 = 9.8, attack speed 1.0 + 0.1, armor 0.5 (iron bonus).
    GearInstance sword = makeGear("sword", {{"blade", "blade", "iron"}, {"hilt", "hilt", "oak"}});
    StatMap s = gearStats(sword, d);
    CHECK(s["damage"] == doctest::Approx(9.8));
    CHECK(s["attack_speed"] == doctest::Approx(1.1));
    CHECK(s["armor"] == doctest::Approx(0.5));

    // Steel beats iron, materials matter.
    GearInstance steel = makeGear("sword", {{"blade", "blade", "steel"}, {"hilt", "hilt", "oak"}});
    CHECK(gearStats(steel, d)["damage"] > s["damage"]);

    // Upgrades scale everything by 8% per level; flat affixes are added after.
    sword.upgrade = 2;
    CHECK(gearStats(sword, d)["damage"] == doctest::Approx(9.8 * 1.16));
    sword.affixes = {"glowing"};
    CHECK(gearStats(sword, d)["light_radius"] == doctest::Approx(6.0));
}

TEST_CASE("items: player stats combine gear, percent affixes and clamps")
{
    const auto& d = db();
    const StatMap base = GameConfig{}.playerStats;
    REQUIRE(base.at("move_speed") == 1.0);
    Inventory inv;
    CHECK(playerStats(base, inv, d) == base);

    // Leather boots (+0.05 move speed) with Swift (+12%): (1 + 0.05) * 1.12.
    inv.set(kEquipBase + equipIndexFor(EquipSlot::Boots), makeGear("boots", {{"soles", "boot_soles", "leather"}}, 0, {"swift"}));
    StatMap p = playerStats(base, inv, d);
    CHECK(p["move_speed"] == doctest::Approx(1.05 * 1.12));
    CHECK(p["max_health"] == doctest::Approx(100.0));

    // Pickaxe: tool kind and gather speed.
    inv.set(kEquipBase + 0, makeGear("pickaxe", {{"head", "pick_head", "copper"}, {"haft", "haft", "oak"}}));
    CHECK(equippedTool(inv, d) == "pick");
    // 1 + 0.3 (head) + 0.05 (copper bonus); haft is wood (no bonus).
    CHECK(playerStats(base, inv, d)["gather_speed"] == doctest::Approx(1.35));

    // Glow comes from the Glowing affix.
    CHECK(playerGlow(inv, d) == 0);
    inv.set(kEquipBase + equipIndexFor(EquipSlot::Amulet), makeGear("amulet", {{"chain", "chain", "iron"}, {"pendant", "pendant", "sapphire"}}, 0, {"glowing"}));
    CHECK(playerGlow(inv, d) == *d.affix("glowing")->glow);

    // Clamps keep movement sane however much stacks up.
    StatMap fast = base;
    fast["move_speed"] = 50;
    CHECK(playerStats(fast, inv, d)["move_speed"] == doctest::Approx(3.0));
}

TEST_CASE("items: Lua stat and gather hooks")
{
    auto& c = content();
    REQUIRE(c.ok);
    script::ScriptHost host(c.assets.vfs);
    host.setRandomSeed(42);
    REQUIRE(host.loadScript("assets:/scripts/gear/sword.lua"));
    REQUIRE(host.loadScript("assets:/scripts/affixes/prospector.lua"));
    REQUIRE(host.loadScript("assets:/scripts/affixes/woodsman.lua"));

    Inventory inv;
    const StatMap base = GameConfig{}.playerStats;
    inv.set(kEquipBase, makeGear("sword", {{"blade", "blade", "iron"}, {"hilt", "hilt", "oak"}}, 2));
    const double before = playerStats(base, inv, c.db, &host)["attack_speed"];
    inv.gearAt(kEquipBase)->upgrade = 3; // the sword script adds +0.1 attack speed from +3
    const double expected = (1.0 + (1.0 + 0.1) * (1.0 + 0.08 * 3)) + 0.1;
    CHECK(playerStats(base, inv, c.db, &host)["attack_speed"] == doctest::Approx(expected));
    CHECK(before == doctest::Approx(1.0 + 1.1 * 1.16));

    CHECK(host.callHookStrings("assets:/scripts/gear/sword.lua", "tooltip", {}).size() == 1);

    // Prospector doubles roughly a quarter of ore drops and never touches logs.
    int doubled = 0;
    for (int i = 0; i < 1000; ++i)
    {
        std::map<std::string, double> v{{"count", 1}};
        host.callHook("assets:/scripts/affixes/prospector.lua", "onGather", {{"player", 1.0}, {"item", std::string("iron_ore")}}, v);
        doubled += v["count"] == 2 ? 1 : 0;
    }
    CHECK(doubled > 180);
    CHECK(doubled < 320);
    std::map<std::string, double> logs{{"count", 1}};
    host.callHook("assets:/scripts/affixes/prospector.lua", "onGather", {{"player", 1.0}, {"item", std::string("oak_log")}}, logs);
    CHECK(logs["count"] == 1);

    std::map<std::string, double> t{{"seconds", 2.0}};
    host.callHook("assets:/scripts/affixes/woodsman.lua", "gatherTime", {{"item", std::string("pine_log")}}, t);
    CHECK(t["seconds"] == doctest::Approx(1.2));
}

TEST_CASE("items: inventory add, take, move, split, merge")
{
    const auto& d = db();
    Inventory inv;
    CHECK(inv.add({"iron_ore", {}, 100}, d) == 0); // 64 + 36
    CHECK(inv.count("iron_ore") == 100);
    CHECK(inv.freeBagSlots() == kInventorySlots - 2);
    CHECK(inv.add({"blade", "iron", 20}, d) == 0); // parts stack to 16 -> 2 slots
    CHECK(inv.count("blade", "iron") == 20);
    CHECK(inv.count("blade", "steel") == 0);

    CHECK_FALSE(inv.take("iron_ore", {}, 101)); // all or nothing
    CHECK(inv.count("iron_ore") == 100);
    CHECK(inv.take("iron_ore", {}, 70));
    CHECK(inv.count("iron_ore") == 30);
    inv.takeDirty();

    // Split 10 off into an empty slot, then merge back.
    const int from = slotOf(inv, "iron_ore");
    CHECK(inv.move(from, 30, 10, d).empty());
    CHECK(std::get<ItemStack>(inv.at(30)).count == 10);
    CHECK(inv.count("iron_ore") == 30);
    const auto dirty = inv.takeDirty();
    CHECK(dirty.size() == 2);
    CHECK(inv.move(30, from, 0, d).empty());
    CHECK(std::holds_alternative<std::monostate>(inv.at(30)));

    // Merging respects max stack; different kinds swap.
    inv.set(31, ItemStack{"coal", {}, 60});
    inv.set(32, ItemStack{"coal", {}, 10});
    CHECK(inv.move(32, 31, 0, d).empty());
    CHECK(std::get<ItemStack>(inv.at(31)).count == 64);
    CHECK(std::get<ItemStack>(inv.at(32)).count == 6);
    CHECK(inv.move(32, from, 0, d).empty());
    CHECK(std::get<ItemStack>(inv.at(from)).item == "coal");
    CHECK(!inv.move(kEquipBase, 0, 0, d).empty()); // equipment moves go through equip/unequip

    // A full bag reports the leftover.
    Inventory full;
    CHECK(full.add({"clay", {}, 64 * kInventorySlots + 5}, d) == 5);
    CHECK_FALSE(full.addGear(makeGear("ring", {})));
}

TEST_CASE("items: equip rules")
{
    const auto& d = db();
    Inventory inv;
    inv.set(0, ItemStack{"coal", {}, 1});
    CHECK(!inv.equip(0, d).empty()); // not gear

    REQUIRE(inv.addGear(makeGear("ring", {{"band", "band", "copper"}, {"gem", "gem_setting", "ruby"}})));
    REQUIRE(inv.addGear(makeGear("ring", {{"band", "band", "iron"}, {"gem", "gem_setting", "amethyst"}})));
    REQUIRE(inv.addGear(makeGear("sword", {{"blade", "blade", "iron"}, {"hilt", "hilt", "oak"}})));
    CHECK(inv.equip(1, d).empty());
    CHECK(inv.equip(2, d).empty());
    CHECK(inv.gearAt(kEquipBase + 6) != nullptr); // ring 1
    CHECK(inv.gearAt(kEquipBase + 7) != nullptr); // ring 2
    CHECK(inv.equip(3, d).empty());
    CHECK(inv.gearAt(kEquipBase + 0)->gear == "sword");
    CHECK(inv.equipped().size() == 3);

    // Equipping a second weapon swaps the first back into the bag.
    REQUIRE(inv.addGear(makeGear("axe", {{"head", "axe_head", "iron"}, {"haft", "haft", "oak"}})));
    const int axe = gearSlot(inv);
    CHECK(inv.equip(axe, d).empty());
    CHECK(inv.gearAt(kEquipBase)->gear == "axe");
    CHECK(inv.gearAt(axe)->gear == "sword");

    CHECK(inv.unequip(kEquipBase).empty());
    CHECK(inv.gearAt(kEquipBase) == nullptr);
    CHECK(!inv.unequip(kEquipBase).empty()); // nothing there
    CHECK(std::string(equipSlotName(8)) == "Amulet");
}

TEST_CASE("items: crafting is atomic")
{
    const auto& d = db();
    Inventory inv;

    // Refining.
    CHECK_FALSE(refine(inv, d, *d.recipe("smelt_iron")).ok);
    inv.add({"iron_ore", {}, 4}, d);
    inv.add({"coal", {}, 1}, d);
    auto r = refine(inv, d, *d.recipe("smelt_iron"));
    CHECK(r.ok);
    CHECK(inv.count("iron_ingot") == 1);
    CHECK(inv.count("iron_ore") == 2);
    CHECK(inv.count("coal") == 0);
    CHECK_FALSE(refine(inv, d, *d.recipe("smelt_iron")).ok); // out of coal: nothing consumed
    CHECK(inv.count("iron_ore") == 2);

    // Parts: cost and material category.
    inv.add({"iron_ingot", {}, 5}, d);
    CHECK(craftPart(inv, d, "blade", "iron").ok);
    CHECK(inv.count("iron_ingot") == 3);
    CHECK(inv.count("blade", "iron") == 1);
    CHECK_FALSE(craftPart(inv, d, "blade", "oak").ok); // blades are metal only
    CHECK_FALSE(craftPart(inv, d, "chest_plate", "iron").ok); // costs 5, only 3 left
    CHECK(inv.count("iron_ingot") == 3);

    inv.add({"planks", {}, 2}, d);
    CHECK(craftPart(inv, d, "hilt", "oak").ok);

    // Assembly: required slots, wrong parts, then success.
    const int blade = slotOf(inv, "blade", "iron");
    const int hilt = slotOf(inv, "hilt", "oak");
    CHECK_FALSE(assemble(inv, d, "sword", {blade, -1, -1}, 7).ok); // hilt is required
    CHECK_FALSE(assemble(inv, d, "sword", {hilt, blade, -1}, 7).ok); // swapped parts
    CHECK_FALSE(assemble(inv, d, "sword", {blade, blade, -1}, 7).ok); // same slot twice
    CHECK(inv.count("blade", "iron") == 1);
    r = assemble(inv, d, "sword", {blade, hilt, -1}, 7);
    REQUIRE(r.ok);
    CHECK(r.produced == "Iron Sword");
    CHECK(inv.count("blade", "iron") == 0);
    CHECK(inv.count("hilt", "oak") == 0);
    const int sword = gearSlot(inv);
    REQUIRE(sword >= 0);
    CHECK(inv.gearAt(sword)->uid == 7);
    CHECK(inv.gearAt(sword)->parts.size() == 2);

    // Upgrade: costs 2 + level of the first part's material.
    CHECK(upgradeCost(*inv.gearAt(sword)) == 2);
    CHECK(upgrade(inv, d, sword).ok);
    CHECK(inv.gearAt(sword)->upgrade == 1);
    CHECK(inv.count("iron_ingot") == 1);
    CHECK_FALSE(upgrade(inv, d, sword).ok); // needs 3, has 1
    CHECK(inv.gearAt(sword)->upgrade == 1);
    inv.add({"iron_ingot", {}, 64}, d);
    while (upgrade(inv, d, sword).ok) {}
    CHECK(inv.gearAt(sword)->upgrade == kMaxUpgrade);
}

TEST_CASE("items: affixes respect the limit, duplicates and slots")
{
    const auto& d = db();
    Inventory inv;
    REQUIRE(inv.addGear(makeGear("sword", {{"blade", "blade", "iron"}, {"hilt", "hilt", "oak"}})));
    inv.add({"rune_glowing", {}, 2}, d);
    inv.add({"rune_swift", {}, 1}, d);
    inv.add({"rune_prospector", {}, 1}, d);
    inv.add({"rune_woodsman", {}, 1}, d);
    inv.add({"coal", {}, 1}, d);
    const int sword = 0;

    CHECK_FALSE(applyAffix(inv, d, sword, slotOf(inv, "coal")).ok); // not a rune
    CHECK_FALSE(applyAffix(inv, d, sword, slotOf(inv, "rune_swift")).ok); // swift doesn't fit weapons
    CHECK(inv.count("rune_swift") == 1);
    CHECK(applyAffix(inv, d, sword, slotOf(inv, "rune_glowing")).ok);
    CHECK(inv.count("rune_glowing") == 1);
    CHECK_FALSE(applyAffix(inv, d, sword, slotOf(inv, "rune_glowing")).ok); // duplicate
    CHECK(applyAffix(inv, d, sword, slotOf(inv, "rune_prospector")).ok);
    CHECK_FALSE(applyAffix(inv, d, sword, slotOf(inv, "rune_woodsman")).ok); // limit of 2
    CHECK(inv.count("rune_woodsman") == 1);
    CHECK(inv.gearAt(sword)->affixes == std::vector<std::string>{"glowing", "prospector"});
}

TEST_CASE("items: the gear roller makes ordinary gear for every slot, focus and level (Stage 11 milestone 13)")
{
    const ItemDatabase& d = db();
    // Focus names and the stats they hold.
    for (size_t i = 0; i < kGearFocusCount; ++i)
        CHECK(gearFocusFromString(nameOf(static_cast<GearFocus>(i))) == static_cast<GearFocus>(i));
    CHECK_FALSE(gearFocusFromString("luck"));
    CHECK(focusOfStat("damage") == GearFocus::Might);
    CHECK(focusOfStat("armor") == GearFocus::Guard);
    CHECK(focusOfStat("spell_power") == GearFocus::Arcane);
    CHECK(focusOfStat("move_speed") == GearFocus::Swift);
    CHECK(focusOfStat("gather_speed") == GearFocus::Craft);
    CHECK_FALSE(focusOfStat("damage_taken"));
    CHECK(rollTierCap(1) == 1);
    CHECK(rollTierCap(5) == 2);
    CHECK(rollTierCap(14) == 3);
    CHECK(rollTierCap(100) == 5);

    // Every slot, focus pair and a spread of levels: valid gear, the same for the same seed.
    std::set<std::string> templatesSeen, affixesSeen;
    for (EquipSlot slot : kRollSlots)
        for (size_t f1 = 0; f1 < kGearFocusCount; ++f1)
            for (int f2 = -1; f2 < static_cast<int>(kGearFocusCount); ++f2)
                for (int level : {1, 4, 9, 10, 17, 30, 100})
                {
                    if (f2 == static_cast<int>(f1)) continue;
                    GearRoll r{slot, level, {static_cast<GearFocus>(f1)}, 1234u + static_cast<u64>(level) * 7u + f1 * 31u + static_cast<u64>(f2 + 1)};
                    if (f2 >= 0) r.focus.push_back(static_cast<GearFocus>(f2));
                    std::string why;
                    const auto g = rollGear(d, r, &why);
                    CAPTURE(static_cast<int>(slot));
                    CAPTURE(level);
                    REQUIRE_MESSAGE(g, why);
                    CHECK(*g == *rollGear(d, r));
                    const GearDef* gd = d.gear(g->gear);
                    REQUIRE(gd);
                    templatesSeen.insert(gd->id);
                    CHECK(gd->slot == slot);
                    CHECK(gd->tool != "pick");
                    CHECK(g->uid == 0);
                    CHECK(g->durability == kMaxDurability);
                    CHECK(g->upgrade >= 0);
                    CHECK(g->upgrade <= std::min(kMaxUpgrade, level / 6));
                    for (const auto& s : gd->parts)
                    {
                        const auto it = std::find_if(g->parts.begin(), g->parts.end(), [&](const GearPartInstance& p)
                        { return p.slot == s.name; });
                        if (!s.optional) REQUIRE(it != g->parts.end());
                        if (it == g->parts.end()) continue;
                        CHECK(std::find(s.accepts.begin(), s.accepts.end(), it->part) != s.accepts.end());
                        const PartDef* pd = d.part(it->part);
                        const MaterialDef* m = d.material(it->material);
                        REQUIRE(pd);
                        REQUIRE(m);
                        CHECK(pd->accepts(m->category));
                        CHECK(m->category != MaterialCategory::Relic);
                        if (m->tier > rollTierCap(level)) // only a part nothing under the cap makes
                            for (const auto& o : d.materials())
                                if (o.category != MaterialCategory::Relic && pd->accepts(o.category)) CHECK(o.tier >= m->tier);
                    }
                    CHECK(g->affixes.size() == (level >= 10 ? 2u : 1u));
                    CHECK(std::set<std::string>(g->affixes.begin(), g->affixes.end()).size() == g->affixes.size());
                    for (const auto& id : g->affixes)
                    {
                        const AffixDef* a = d.affix(id);
                        REQUIRE(a);
                        affixesSeen.insert(id);
                        CHECK((a->slots.empty() || std::find(a->slots.begin(), a->slots.end(), slot) != a->slots.end()));
                    }
                    CHECK(!gearName(*g, d).empty());
                }
    CHECK(templatesSeen.contains("staff"));
    CHECK(templatesSeen.contains("bow"));
    CHECK_FALSE(templatesSeen.contains("pickaxe"));
    CHECK_FALSE(templatesSeen.contains("wardens_edge")); // relic parts only
    CHECK(affixesSeen.size() >= 10);

    // The focus steers it: an Arcane weapon is a staff, Might weapons aren't, Craft rings pick a
    // gem with a craft bonus, and the affixes touch the focus while there are any.
    for (u64 seed = 1; seed <= 40; ++seed)
    {
        CAPTURE(seed);
        CHECK(rollGear(d, {EquipSlot::Weapon, 12, {GearFocus::Arcane}, seed})->gear == "staff");
        CHECK(rollGear(d, {EquipSlot::Weapon, 12, {GearFocus::Might}, seed})->gear != "staff");
        const auto ring = rollGear(d, {EquipSlot::Ring, 15, {GearFocus::Craft}, seed});
        const MaterialDef* gem = d.material(ring->parts.back().material);
        CHECK(focusOfStat(gem->bonus.begin()->first) == GearFocus::Craft);
        // Kept in a variable: a range-for over a member of a temporary dangles before C++23.
        const auto boots = rollGear(d, {EquipSlot::Boots, 20, {GearFocus::Swift}, seed});
        for (const auto& id : boots->affixes)
            CHECK(affixTouches(*d.affix(id), GearFocus::Swift));
        const auto weapon = rollGear(d, {EquipSlot::Weapon, 20, {GearFocus::Might}, seed});
        for (const auto& id : weapon->affixes)
            CHECK(affixTouches(*d.affix(id), GearFocus::Might));
        // Higher levels use better materials.
        const auto low = rollGear(d, {EquipSlot::Chest, 1, {GearFocus::Guard}, seed});
        const auto high = rollGear(d, {EquipSlot::Chest, 40, {GearFocus::Guard}, seed});
        CHECK(d.material(low->parts.front().material)->tier < d.material(high->parts.front().material)->tier);
        CHECK(gearStats(*high, d).at("armor") > gearStats(*low, d).at("armor"));
    }
    // Different seeds give different pieces.
    std::set<std::string> names;
    for (u64 seed = 1; seed <= 30; ++seed) names.insert(gearName(*rollGear(d, {EquipSlot::Weapon, 25, {GearFocus::Might}, seed}), d));
    CHECK(names.size() > 3);

    // Refusals: no focus, the same focus twice, a slot with no gear.
    std::string why;
    CHECK_FALSE(rollGear(d, {EquipSlot::Weapon, 5, {}, 1}, &why));
    CHECK(why == "Pick one or two different focuses");
    CHECK_FALSE(rollGear(d, {EquipSlot::Weapon, 5, {GearFocus::Might, GearFocus::Might}, 1}));
    CHECK_FALSE(rollGear(d, {EquipSlot::None, 5, {GearFocus::Might}, 1}, &why));
    CHECK(why == "Nothing can be made for that slot");

    // An affix's "focus" must name focuses; scripted affixes name theirs.
    CHECK(d.affix("prospector")->focus == std::vector<std::string>{"craft"});
    CHECK(affixTouches(*d.affix("lifedrinker"), GearFocus::Might));
    CHECK(affixTouches(*d.affix("hale"), GearFocus::Guard));
    CHECK_FALSE(affixTouches(*d.affix("hale"), GearFocus::Might));
    ItemDatabase bad;
    std::vector<std::string> errors;
    bad.parse(R"({"affixes": [{"id": "lucky", "name": "Lucky", "focus": ["luck"]}]})", "t.json", errors);
    bad.validate(nullptr, errors);
    CHECK(std::any_of(errors.begin(), errors.end(), [](const std::string& e)
    { return e.find("unknown focus 'luck'") != std::string::npos; }));
}

TEST_CASE("items: gear sets: data, pieces worn, bonuses, the roller and runes (Stage 14 milestone 9)")
{
    // Small data: a set of two bonuses on an armour affix, and a rune that names it.
    ItemDatabase d;
    std::vector<std::string> errors;
    d.parse(R"({
        "materials": [ { "id": "iron", "category": "metal" } ],
        "parts":     [ { "id": "shell", "categories": ["metal"], "stats": { "armor": 1 } } ],
        "gear":      [ { "id": "helm", "slot": "helm", "parts": [ { "name": "shell", "accepts": ["shell"] } ] },
                       { "id": "boots", "slot": "boots", "parts": [ { "name": "shell", "accepts": ["shell"] } ] },
                       { "id": "chest", "slot": "chest", "parts": [ { "name": "shell", "accepts": ["shell"] } ] },
                       { "id": "legs", "slot": "legs", "parts": [ { "name": "shell", "accepts": ["shell"] } ] },
                       { "id": "ring", "slot": "ring", "parts": [ { "name": "shell", "accepts": ["shell"] } ] } ],
        "affixes":   [ { "id": "warded", "name": "of the Ward", "flat": { "armor": 1 }, "slots": ["helm", "boots", "chest", "legs"] },
                       { "id": "hale", "name": "Hale", "flat": { "max_health": 5 } } ],
        "items":     [ { "id": "ward_seal", "category": "misc" },
                       { "id": "rune_ward", "category": "rune", "affix": "warded" } ],
        "sets":      [ { "id": "ward", "name": "Ward", "affix": "warded", "seal": "ward_seal",
                         "bonuses": { "4": { "percent": { "max_health": 0.5 }, "flat": { "max_health": 20 } },
                                      "2": { "flat": { "armor": 10 } } } } ]
    })",
        "sets.json", errors);
    CHECK(errors.empty());
    std::vector<std::string> checks;
    d.validate(nullptr, checks);
    REQUIRE(checks.size() == 1); // the rune
    CHECK(checks[0].find("rune 'rune_ward': 'warded' is a set affix") != std::string::npos);
    const SetDef* s = d.set("ward");
    REQUIRE(s);
    CHECK(s->level == 20);
    CHECK(s->seal == "ward_seal");
    REQUIRE(s->bonuses.size() == 2);
    CHECK(s->bonuses[0].pieces == 2); // sorted
    CHECK(s->bonuses[1].pieces == 4);
    CHECK(d.setOfAffix("warded") == s);
    CHECK(d.setOfAffix("hale") == nullptr);
    CHECK(d.setOfAffix("") == nullptr);

    // Pieces worn: one per piece, broken ones left out; bonuses from 2 and 4.
    const StatMap base{{"armor", 0.0}, {"max_health", 100.0}};
    auto piece = [](const char* gear, std::vector<std::string> affixes)
    { return makeGear(gear, {{"shell", "shell", "iron"}}, 0, std::move(affixes)); };
    Inventory inv;
    CHECK(setPieces(inv, d).empty());
    inv.set(kEquipBase + equipIndexFor(EquipSlot::Helm), piece("helm", {"warded", "hale"}));
    CHECK(setPieces(inv, d).at("ward") == 1);
    CHECK(playerStats(base, inv, d)["armor"] == doctest::Approx(2.0)); // 1 shell + 1 affix
    inv.set(kEquipBase + equipIndexFor(EquipSlot::Boots), piece("boots", {"warded"}));
    CHECK(setPieces(inv, d).at("ward") == 2);
    CHECK(playerStats(base, inv, d)["armor"] == doctest::Approx(14.0)); // 2 x 2 + 10
    CHECK(playerStats(base, inv, d)["max_health"] == doctest::Approx(105.0));
    inv.set(kEquipBase + equipIndexFor(EquipSlot::Chest), piece("chest", {"warded"}));
    GearInstance legs = piece("legs", {"warded"});
    legs.durability = 0;
    inv.set(kEquipBase + equipIndexFor(EquipSlot::Legs), legs);
    CHECK(setPieces(inv, d).at("ward") == 3); // the broken legs don't count
    CHECK(playerStats(base, inv, d)["max_health"] == doctest::Approx(105.0));
    legs.durability = kMaxDurability;
    inv.set(kEquipBase + equipIndexFor(EquipSlot::Legs), legs);
    CHECK(setPieces(inv, d).at("ward") == 4);
    const StatMap four = playerStats(base, inv, d);
    CHECK(four.at("max_health") == doctest::Approx((100.0 + 5.0 + 20.0) * 1.5)); // the flat bonus before the percent
    CHECK(four.at("armor") == doctest::Approx(4 * 2.0 + 10.0));

    // Runes can't put a set affix on; the roller never picks one, unless asked for the set.
    inv.set(0, piece("ring", {}));
    inv.set(1, ItemStack{"rune_ward", {}, 1});
    const CraftResult r = applyAffix(inv, d, 0, 1);
    CHECK_FALSE(r.ok);
    CHECK(r.error == "of the Ward comes only from the Artificer");
    for (u64 seed = 1; seed <= 20; ++seed)
    {
        const auto plain = rollGear(d, {EquipSlot::Helm, 20, {GearFocus::Guard}, seed});
        REQUIRE(plain);
        CHECK(std::find(plain->affixes.begin(), plain->affixes.end(), "warded") == plain->affixes.end());
        GearRoll roll{EquipSlot::Helm, 20, {GearFocus::Guard}, seed};
        roll.set = "ward";
        const auto made = rollGear(d, roll);
        REQUIRE(made);
        REQUIRE(made->affixes.size() == 2);
        CHECK(made->affixes[0] == "warded");
        CHECK(made->affixes[1] == "hale");
        CHECK(gearName(*made, d).find(" of the Ward") != std::string::npos); // before any "+2"
        roll.level = 5; // one affix below level 10: the set's
        CHECK(rollGear(d, roll)->affixes == std::vector<std::string>{"warded"});
    }
    std::string why;
    GearRoll ring{EquipSlot::Ring, 20, {GearFocus::Guard}, 1};
    ring.set = "ward";
    CHECK_FALSE(rollGear(d, ring, &why));
    CHECK(why == "The Ward set has no piece for that slot");
    ring.set = "nope";
    CHECK_FALSE(rollGear(d, ring, &why));
    CHECK(why == "Unknown set");

    // Bad sets.
    ItemDatabase bad;
    std::vector<std::string> e;
    bad.parse(R"({
        "affixes": [ { "id": "a", "slots": ["helm"] }, { "id": "anywhere" } ],
        "items":   [ { "id": "seal", "category": "misc" } ],
        "sets": [ { "id": "s1", "affix": "a", "seal": "seal", "bonuses": { "2": {} } },
                  { "id": "s2", "affix": "a", "seal": "seal", "bonuses": { "2": {} } },
                  { "id": "s3", "affix": "ghost", "seal": "no_seal", "level": 0 },
                  { "id": "s4", "affix": "anywhere", "seal": "seal", "bonuses": { "2": {} } },
                  { "id": "s5", "affix": "a", "bonuses": { "two": {} } },
                  { "id": "s6", "affix": "a", "bonuses": { "12": {} } } ]
    })",
        "bad.json", e);
    bad.validate(nullptr, e);
    auto has = [&](const std::string& needle)
    { return std::any_of(e.begin(), e.end(), [&](const std::string& x)
      { return x.find(needle) != std::string::npos; }); };
    CHECK(has("set 's2': affix 'a' belongs to another set"));
    CHECK(has("set 's3': unknown affix 'ghost'"));
    CHECK(has("set 's3': unknown seal item 'no_seal'"));
    CHECK(has("set 's3': level must be 1..100"));
    CHECK(has("set 's3': needs at least one bonus"));
    CHECK(has("set 's4': its affix 'anywhere' must name its slots"));
    CHECK(has("set s5: bonus 'two' must be a piece count 1..9"));
    CHECK(has("set s6: bonus '12' must be a piece count 1..9"));
    CHECK_FALSE(has("set 's1'"));
}

TEST_CASE("items: the four shipped gear sets (Stage 14 milestone 9)")
{
    const ItemDatabase& d = db();
    REQUIRE(d.sets().size() == 4);
    const std::map<std::string, std::string> names{{"vigilant", "of the Vigilant"}, {"magus", "of the Magus"}, {"devout", "of the Devout"}, {"shadow", "of the Shadow"}};
    for (const auto& s : d.sets())
    {
        CAPTURE(s.id);
        REQUIRE(names.contains(s.id));
        CHECK(s.level == 20);
        const AffixDef* a = d.affix(s.affix);
        REQUIRE(a);
        CHECK(a->name == names.at(s.id));
        // Four or more slots the Artificer makes, so four pieces can be worn.
        int slots = 0;
        for (EquipSlot slot : a->slots) slots += std::find(kRollSlots.begin(), kRollSlots.end(), slot) != kRollSlots.end() ? 1 : 0;
        CHECK(slots >= 4);
        REQUIRE(s.bonuses.size() == 2);
        CHECK(s.bonuses[0].pieces == 2);
        CHECK(s.bonuses[1].pieces == 4);
        for (const auto& b : s.bonuses)
        {
            CHECK(!(b.flat.empty() && b.percent.empty()));
            for (const auto& [k, v] : b.flat) CHECK_MESSAGE(GameConfig{}.playerStats.contains(k), k);
            for (const auto& [k, v] : b.percent) CHECK_MESSAGE(GameConfig{}.playerStats.contains(k), k);
        }
        const StackItemDef* seal = d.item(s.seal);
        REQUIRE(seal);
        CHECK(seal->category == ItemCategory::Misc);
        CHECK(!seal->icon.empty());
        // The Barrow King (level 20) drops the seal.
        const LootTable* t = d.lootTable("barrow_king_spoils");
        REQUIRE(t);
        CHECK(std::any_of(t->entries.begin(), t->entries.end(), [&](const LootEntry& e)
        { return e.item == s.seal; }));
        // A piece for each of its slots, named "... of the Vigilant".
        for (EquipSlot slot : a->slots)
        {
            GearRoll roll{slot, 20, {GearFocus::Guard}, 7};
            roll.set = s.id;
            const auto g = rollGear(d, roll);
            REQUIRE(g);
            CHECK(g->affixes.front() == s.affix);
            CHECK(gearName(*g, d).find(" " + names.at(s.id)) != std::string::npos);
        }
    }

    // Four Vigilant pieces: 6 armour, then 10% more health and 0.1 DoT resist.
    const StatMap base = GameConfig{}.playerStats;
    Inventory inv;
    StatMap gear; // the pieces' own stats, summed
    int worn = 0;
    for (EquipSlot slot : {EquipSlot::Helm, EquipSlot::Chest, EquipSlot::Legs, EquipSlot::Boots})
    {
        GearRoll roll{slot, 20, {GearFocus::Guard}, 3};
        roll.set = "vigilant";
        GearInstance g = *rollGear(d, roll);
        g.affixes.resize(1); // the set's affix alone
        for (const auto& [k, v] : gearStats(g, d)) gear[k] += v;
        inv.set(kEquipBase + equipIndexFor(slot), g);
        ++worn;
        CAPTURE(worn);
        const StatMap now = playerStats(base, inv, d);
        CHECK(now.at("armor") == doctest::Approx(base.at("armor") + gear["armor"] + (worn >= 2 ? 6.0 : 0.0)));
        CHECK(now.at("dot_resist") == doctest::Approx(gear["dot_resist"] + (worn >= 4 ? 0.1 : 0.0)));
        CHECK(now.at("max_health") == doctest::Approx((base.at("max_health") + gear["max_health"]) * (worn >= 4 ? 1.1 : 1.0)));
    }
    CHECK(setPieces(inv, d).at("vigilant") == 4);
}

TEST_CASE("items: set bonus scripts run on the bonus they belong to (Stage 14 milestone 11)")
{
    auto& c = content();
    REQUIRE(c.ok);
    const ItemDatabase& d = c.db;
    // Vigilant's and Devout's 4-piece bonuses have scripts; the 2-piece ones don't.
    std::map<std::string, std::string> scripts;
    for (const auto& s : d.sets())
        for (const auto& b : s.bonuses)
            if (!b.script.empty())
            {
                CHECK(b.pieces == 4);
                scripts[s.id] = b.script;
            }
    CHECK(scripts == std::map<std::string, std::string>{{"vigilant", "assets:/scripts/sets/vigilant_4.lua"}, {"devout", "assets:/scripts/sets/devout_4.lua"}});

    script::ScriptHost host(c.assets.vfs);
    for (const auto& [id, path] : scripts)
    {
        REQUIRE(host.loadScript(path));
        CHECK(host.callHookStrings(path, "tooltip", {}).size() == 1);
    }
    // Vigilant: +2 armour for every 100 health, only once four pieces are worn.
    const StatMap base = GameConfig{}.playerStats;
    Inventory inv;
    int worn = 0;
    for (EquipSlot slot : {EquipSlot::Helm, EquipSlot::Chest, EquipSlot::Legs, EquipSlot::Boots})
    {
        GearRoll roll{slot, 20, {GearFocus::Guard}, 3};
        roll.set = "vigilant";
        GearInstance g = *rollGear(d, roll);
        g.affixes.resize(1);
        inv.set(kEquipBase + equipIndexFor(slot), g);
        ++worn;
        CAPTURE(worn);
        const StatMap plain = playerStats(base, inv, d);
        const StatMap scripted = playerStats(base, inv, d, &host);
        CHECK(scripted.at("max_health") == doctest::Approx(plain.at("max_health")));
        CHECK(scripted.at("armor") == doctest::Approx(plain.at("armor") + (worn >= 4 ? plain.at("max_health") * 0.02 : 0.0)));
    }
    // Devout: healing power from mana, the same way.
    Inventory devout;
    for (EquipSlot slot : {EquipSlot::Helm, EquipSlot::Chest, EquipSlot::Legs, EquipSlot::Amulet}) // Devout has no boots
    {
        GearRoll roll{slot, 20, {GearFocus::Guard}, 5};
        roll.set = "devout";
        GearInstance g = *rollGear(d, roll);
        g.affixes.resize(1);
        devout.set(kEquipBase + equipIndexFor(slot), g);
    }
    REQUIRE(setPieces(devout, d).at("devout") == 4);
    StatMap caster = base;
    caster["max_mana"] = 200.0;
    const StatMap plain = playerStats(caster, devout, d);
    CHECK(playerStats(caster, devout, d, &host).at("healing_power") == doctest::Approx(plain.at("healing_power") + plain.at("max_mana") * 0.02));
}

TEST_CASE("PartDef: data-driven per-body-type model resolution")
{
    ItemDatabase db;
    std::vector<std::string> errors;
    db.parse(R"({
      "parts": [{
        "id": "chest_plate",
        "name": "Chest Plate",
        "categories": ["metal"],
        "cost": 5,
        "model": "parts/chest_plate",
        "models": {
          "ork:female": "parts/chest_plate_ork_f",
          "female": "parts/chest_plate_f",
          "heavy_fit": "parts/chest_plate_heavy",
          "armored_tag": "parts/chest_plate_tag"
        }
      }]
    })",
        "parts.json", errors);
    REQUIRE(errors.empty());
    const PartDef* p = db.part("chest_plate");
    REQUIRE(p != nullptr);
    CHECK(p->hasAnyModel());

    const std::vector<std::string> emptyVec;
    const std::vector<std::string> heavyFit{"heavy_fit", "fallback_fit"};
    const std::vector<std::string> tagOnly{"armored_tag"};

    // 1. Qualified species:body_type wins over bare body_type.
    CHECK(p->resolveModel("ork", "female", emptyVec, emptyVec) == "parts/chest_plate_ork_f");
    // 2. Bare body_type wins when no species:body_type override exists.
    CHECK(p->resolveModel("humanoid", "female", emptyVec, emptyVec) == "parts/chest_plate_f");
    // 3. Fit fallback chain matches when body_type id has no direct override.
    CHECK(p->resolveModel("ork", "brute", heavyFit, emptyVec) == "parts/chest_plate_heavy");
    // 4. Tag matches when neither body_type nor fit matches.
    CHECK(p->resolveModel("humanoid", "knight", emptyVec, tagOnly) == "parts/chest_plate_tag");
    // 5. Default model fallback when nothing in models matches.
    CHECK(p->resolveModel("humanoid", "male", emptyVec, emptyVec) == "parts/chest_plate");
}
