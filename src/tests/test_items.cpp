#include <doctest.h>

#include "bq/items/Crafting.h"
#include "bq/items/Inventory.h"
#include "bq/items/ItemData.h"
#include "bq/schema/Definitions.h"
#include "bq/script/ScriptHost.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/world/BlockRegistry.h"

#include <memory>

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
    CHECK(d.gearTemplates().size() == 13); // + bow and staff (Stage 4), Warden's Edge (Stage 5)
    CHECK(d.gear("bow")->weapon == "bow");
    CHECK(d.gear("sword")->weapon == "melee"); // weapons default to melee
    CHECK(d.gear("shield")->weapon == "shield");
    CHECK(d.affixes().size() == 10); // + lifedrinker (Stage 5); enduring, tireless, climbers, fleet (climbing)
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
