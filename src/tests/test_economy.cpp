#include <doctest.h>

#include "bq/items/Inventory.h"
#include "bq/items/ItemData.h"
#include "bq/net/SocialMessages.h"
#include "bq/schema/Definitions.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/world/BlockRegistry.h"

#include <algorithm>
#include <string>
#include <vector>

// Stage 13: the economy (docs/stages/STAGE_13.md). Milestone 1: trade kinds and specialty stores.

using namespace bq;

namespace
{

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

const ItemDatabase& db()
{
    static Content c;
    REQUIRE_MESSAGE(c.ok, c.error);
    return c.db;
}

GearInstance gear(const std::string& id, std::vector<GearPartInstance> parts)
{
    GearInstance g;
    g.uid = 1;
    g.gear = id;
    g.parts = std::move(parts);
    return g;
}

bool has(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }

double rateAt(const std::string& vendor, const SlotContent& c)
{
    const VendorDef* v = db().vendor(vendor);
    REQUIRE_MESSAGE(v, vendor);
    return merchantRate(db(), c, v->buys, v->sellRate, v->prefers, v->preferRate).value_or(-1.0);
}

const GearInstance kIronSword = gear("sword", {{"blade", "blade", "iron"}, {"hilt", "hilt", "oak"}, {"guard", "guard", "iron"}});
const GearInstance kLeatherBoots = gear("boots", {{"soles", "boot_soles", "leather"}, {"lining", "lining", "linen"}});
const GearInstance kIronHelm = gear("helm", {{"shell", "helm_shell", "iron"}, {"lining", "lining", "leather"}});

} // namespace

TEST_CASE("economy: trade kinds (Stage 13 milestone 1)")
{
    const auto& d = db();
    const auto sword = tradeKinds(d, kIronSword);
    CHECK(sword == std::vector<std::string>{"gear", "weapon", "metal"});
    CHECK(tradeKinds(d, kLeatherBoots) == std::vector<std::string>{"gear", "armour", "hide"}); // soles (2) outweigh the lining (1)
    CHECK(tradeKinds(d, kIronHelm) == std::vector<std::string>{"gear", "armour", "metal"});
    CHECK(has(tradeKinds(d, gear("pickaxe", {{"head", "pick_head", "iron"}, {"haft", "haft", "oak"}})), "tool"));
    CHECK(has(tradeKinds(d, gear("shield", {{"face", "shield_face", "oak"}, {"rim", "rim", "iron"}})), "armour"));
    const auto ring = tradeKinds(d, gear("ring", {{"band", "band", "copper"}, {"gem", "gem_setting", "ruby"}}));
    CHECK(has(ring, "jewellery"));
    CHECK(has(ring, "metal")); // a tie: the first part's material

    CHECK(tradeKinds(d, ItemStack{"blade", "iron", 1}) == std::vector<std::string>{"part", "metal"});
    CHECK(tradeKinds(d, ItemStack{"iron_ingot", "", 5}) == std::vector<std::string>{"refined", "metal"}); // the material it supplies
    CHECK(tradeKinds(d, ItemStack{"iron_ore", "", 5}) == std::vector<std::string>{"material", "metal"});  // a tag
    CHECK(tradeKinds(d, ItemStack{"wildflower", "", 1}) == std::vector<std::string>{"material", "herb"});
    CHECK(tradeKinds(d, ItemStack{"cooked_meat", "", 1}) == std::vector<std::string>{"consumable", "food"});
    CHECK(tradeKinds(d, ItemStack{"rune_swift", "", 1}) == std::vector<std::string>{"rune"});
    CHECK(tradeKinds(d, SlotContent{}).empty());
}

TEST_CASE("economy: specialty stores pay more for their own kind (Stage 13 milestone 1)")
{
    // The smith: weapons, tools and metal at 0.5; other gear at 0.35.
    CHECK(rateAt("smith_trainer", kIronSword) == doctest::Approx(0.5));
    CHECK(rateAt("smith_trainer", kIronHelm) == doctest::Approx(0.5));
    CHECK(rateAt("smith_trainer", kLeatherBoots) == doctest::Approx(0.35));
    // The tailor: cloth and hide, leather armour too, though it doesn't buy gear.
    CHECK(rateAt("tailor", kLeatherBoots) == doctest::Approx(0.5));
    CHECK(rateAt("tailor", ItemStack{"leather", "", 4}) == doctest::Approx(0.5));
    CHECK(rateAt("tailor", kIronSword) < 0.0); // doesn't buy it
    CHECK(rateAt("tailor", ItemStack{"iron_ingot", "", 1}) == doctest::Approx(0.35));
    // Others.
    CHECK(rateAt("metal_merchant", ItemStack{"iron_ore", "", 1}) == doctest::Approx(0.45));
    CHECK(rateAt("jeweler", ItemStack{"ruby", "", 1}) == doctest::Approx(0.5));
    CHECK(rateAt("carpenter_trainer", ItemStack{"oak_log", "", 1}) == doctest::Approx(0.5));
    CHECK(rateAt("innkeeper", ItemStack{"cooked_meat", "", 1}) == doctest::Approx(0.45));
    CHECK(rateAt("enchanter_trainer", ItemStack{"rune_swift", "", 1}) == doctest::Approx(0.5));
    CHECK(rateAt("general_store", kIronSword) == doctest::Approx(0.35)); // no preference: its sell_rate

    // Who pays most, for the sell window's hint.
    double rate = 0.0;
    const VendorDef* best = bestMerchantFor(db(), ItemStack{"leather", "", 1}, &rate);
    REQUIRE(best);
    CHECK(best->id == "tailor");
    CHECK(rate == doctest::Approx(0.5));
    best = bestMerchantFor(db(), ItemStack{"iron_ingot", "", 1}, &rate);
    REQUIRE(best);
    CHECK(best->id == "smith_trainer"); // 0.5 against the metal merchant's 0.45
    CHECK(bestMerchantFor(db(), SlotContent{}, &rate) == nullptr);

    // At least 1 gold for anything with a value; nothing for nothing.
    CHECK(sellPriceEach(db(), ItemStack{"hide", "", 1}, 0.3) == 1);
    CHECK(sellPriceEach(db(), kIronSword, 0.5) == itemValue(db(), kIronSword) / 2);
}

TEST_CASE("economy: prefers and tags are checked at load (Stage 13 milestone 1)")
{
    ItemDatabase d;
    std::vector<std::string> errors;
    d.parse(R"({ "items": [ { "id": "thing", "category": "misc", "tags": ["shiny", "Bad Tag"] } ],
                 "vendors": [ { "id": "v", "creature": "npc", "buys": ["misc"], "prefers": ["shiny", "weapon", "metal", "nonsense"], "prefer_rate": 0.6 },
                              { "id": "w", "creature": "npc", "prefers": ["misc"], "prefer_rate": 1.5 } ] })",
        "test.json", errors);
    d.validate(nullptr, errors);
    auto said = [&](const std::string& s)
    { return std::any_of(errors.begin(), errors.end(), [&](const std::string& e)
      { return e.find(s) != std::string::npos; }); };
    CHECK(said("tag 'Bad Tag'"));
    CHECK(said("unknown kind 'nonsense'"));
    CHECK_FALSE(said("unknown kind 'shiny'")); // an item's tag
    CHECK_FALSE(said("unknown kind 'weapon'"));
    CHECK_FALSE(said("unknown kind 'metal'"));
    CHECK(said("vendor w:")); // prefer_rate above 1
    REQUIRE(d.vendor("v"));
    CHECK(d.vendor("v")->preferRate == doctest::Approx(0.6));
}

TEST_CASE("economy: VendorStock carries what a store prefers (Stage 13 milestone 1, v20)")
{
    net::VendorStock vs;
    vs.vendor = 7;
    vs.name = "Tailor and Tanner";
    vs.buys = {"material"};
    vs.sellRate = 0.35f;
    vs.prefers = {"cloth", "hide"};
    vs.preferRate = 0.5f;
    const auto back = net::decodeVendorStock(net::encode(vs));
    REQUIRE(back);
    CHECK(back->prefers == vs.prefers);
    CHECK(back->preferRate == doctest::Approx(0.5f));
    vs.preferRate = 1.5f; // out of range: refused
    CHECK_FALSE(net::decodeVendorStock(net::encode(vs)));
}
