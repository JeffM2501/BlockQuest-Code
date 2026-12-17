#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/items/Inventory.h"
#include "bq/items/ItemData.h"
#include "bq/net/SocialMessages.h"
#include "bq/schema/Definitions.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/world/BlockRegistry.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <thread>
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
    CHECK(rateAt("outpost_trader", kIronSword) == doctest::Approx(0.3)); // no preference: its sell_rate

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

// ---- milestone 2: the pawn shop and the alchemist ----------------------------------------------

namespace
{

// A server over real ENet with bots (as in test_social_loopback.cpp). `extra` is more item data
// (a test vendor with quick timings).
struct Harness
{
    vfs::AssetSystem assets;
    std::optional<GameContent> content;
    JobSystem jobs;
    std::unique_ptr<sim::GameServer> server;
    std::vector<std::unique_ptr<sim::BotClient>> bots;
    Clock::time_point start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;
    u16 port;

    Harness(u16 p, const std::string& extra) : port(p)
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        content = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(content, err);
        std::vector<std::string> errors;
        content->items.parse(extra, "test_economy.json", errors);
        REQUIRE_MESSAGE(errors.empty(), errors.front());
        sim::GameServerConfig cfg;
        cfg.host.port = port;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content->contentHash;
        cfg.host.tickRate = 20;
        cfg.allowDebugSpawn = true;
        cfg.devCommands = true;
        cfg.starterKit = sim::demoStarterKit();
        cfg.vfs = &assets.vfs;
        server = std::make_unique<sim::GameServer>(*content, 1337, jobs, cfg);
        REQUIRE(server->start());
    }
    sim::BotClient& addBot(const char* name, glm::vec2 spawn)
    {
        sim::BotConfig b;
        b.port = port;
        b.name = name;
        b.contentHash = content->contentHash;
        b.streamRadius = 2;
        b.stationary = true;
        b.spawn = spawn;
        bots.push_back(std::make_unique<sim::BotClient>(b));
        REQUIRE(bots.back()->start());
        return *bots.back();
    }
    bool pumpUntil(double timeout, const std::function<bool()>& done)
    {
        const double until = secondsSince(start) + timeout;
        while (secondsSince(start) < until)
        {
            const double now = secondsSince(start);
            server->service(now, tick);
            if (now >= nextTick)
            {
                server->tick(tick++, now);
                nextTick += 0.05;
            }
            for (auto& b : bots) b->update(now);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
    void settle(double s)
    {
        pumpUntil(s, []
        { return false; });
    }
    net::ActionResult act(sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints = {})
    {
        const u32 id = b.sendAction(kind, std::move(ints), {});
        REQUIRE(pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        settle(0.2);
        return *b.result(id);
    }
    bool connectAll()
    {
        return pumpUntil(10.0, [&]
        {
            for (auto& b : bots)
                if (!b->connected() || !b->character() || !b->haveInventory()) return false;
            return true;
        });
    }
};

int bagSlot(const Inventory& inv, const std::string& item)
{
    for (int i = 0; i < kInventorySlots; ++i)
        if (const auto* s = std::get_if<ItemStack>(&inv.at(i)); s && s->item == item) return i;
    return -1;
}

} // namespace

TEST_CASE("economy: the pawn shop, the alchemist and the general store (Stage 13 milestone 2)")
{
    const auto& d = db();
    const GearInstance sword = kIronSword;
    // The pawn shop buys anything, cheaply, and resells.
    for (const SlotContent& c : {SlotContent{sword}, SlotContent{ItemStack{"rune_swift", "", 1}}, SlotContent{ItemStack{"cooked_meat", "", 1}},
             SlotContent{ItemStack{"blade", "iron", 1}}, SlotContent{ItemStack{"workbench", "", 1}}})
        CHECK(rateAt("pawnbroker", c) == doctest::Approx(0.2));
    REQUIRE(d.vendor("pawnbroker")->resale);
    CHECK(d.vendor("pawnbroker")->resale->markup == doctest::Approx(2.0));
    CHECK(d.vendor("pawnbroker")->resale->after == doctest::Approx(3600.0));
    // The alchemist: herbs, potions and vials.
    CHECK(rateAt("alchemist", ItemStack{"wildflower", "", 1}) == doctest::Approx(0.5));
    CHECK(rateAt("alchemist", ItemStack{"minor_healing_potion", "", 1}) == doctest::Approx(0.5));
    CHECK(rateAt("alchemist", ItemStack{"clay_vial", "", 1}) == doctest::Approx(0.5));
    CHECK(rateAt("alchemist", ItemStack{"cooked_meat", "", 1}) == doctest::Approx(0.3));
    CHECK(rateAt("alchemist", sword) < 0.0);
    double rate = 0.0;
    CHECK(bestMerchantFor(d, ItemStack{"wildflower", "", 1}, &rate)->id == "alchemist");
    // The general store no longer buys gear or materials: the pawn shop is the buy-anything.
    CHECK(rateAt("general_store", sword) < 0.0);
    CHECK(rateAt("general_store", ItemStack{"iron_ore", "", 1}) < 0.0);
    CHECK(rateAt("general_store", ItemStack{"workbench", "", 1}) == doctest::Approx(0.3));

    // A resale block is checked.
    ItemDatabase bad;
    std::vector<std::string> errors;
    bad.parse(R"({ "vendors": [ { "id": "a", "creature": "npc", "resale": { "markup": 0.5 } },
                                { "id": "b", "creature": "npc", "resale": { "max": 40 } },
                                { "id": "c", "creature": "npc", "resale": 3 } ] })",
        "test.json", errors);
    CHECK(errors.size() == 3);
}

TEST_CASE("economy: the pawn shop resells what it buys (Stage 13 milestone 2, ENet)")
{
    Harness h(27330, R"({ "vendors": [ { "id": "test_pawn", "name": "Test Pawn", "creature": "merchant_npc", "sell_rate": 0.2,
        "buys": ["material", "refined", "rune", "prop", "misc", "consumable", "part", "gear"],
        "resale": { "markup": 2.0, "after": 0.6, "lasts": 3.0, "max": 2 }, "sells": [ { "item": "coal", "count": 4 } ] } ] })");
    auto& a = h.addBot("Seller", {30.5f, 2.5f});
    auto& b = h.addBot("Buyer", {31.5f, 2.5f});
    REQUIRE(h.connectAll());
    const net::NetId pawn = h.server->debugSpawnVendor("test_pawn", {30.5f, 4.5f});
    REQUIRE(pawn);
    h.settle(1.0);
    const i32 vid = static_cast<i32>(pawn);
    auto open = [&](sim::BotClient& bot)
    {
        const auto r = h.act(bot, net::ActionKind::VendorOpen, {vid});
        REQUIRE_MESSAGE(r.ok, r.message);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return bot.vendor().has_value() && bot.vendor()->vendor == pawn; }));
    };

    // Sell a stack: paid at the pawn rate, on the shelf only after `after`, at value x 2.
    open(a);
    const int hides = bagSlot(a.inventory(), "hide");
    REQUIRE(hides >= 0);
    const u32 n = std::get<ItemStack>(a.inventory().at(hides)).count;
    REQUIRE(h.act(a, net::ActionKind::VendorSell, {vid, hides, 0}).ok);
    CHECK(h.pumpUntil(3.0, [&]
    { return a.gold() == n; })); // hide: 2 x 0.2 -> 1 each
    open(b);
    CHECK(b.vendor()->items.size() == 1); // not yet
    h.settle(0.8);
    open(b);
    REQUIRE(b.vendor()->items.size() == 2);
    const auto shelf = b.vendor()->items[1]; // a copy: the next VendorStock replaces the list
    CHECK(std::get<ItemStack>(shelf.item) == ItemStack{"hide", "", n});
    CHECK(shelf.price == 2 * 2 * n);
    CHECK(shelf.stock == 1);

    // The price seen must match; no gold, no sale; then it's bought, and gone from the seller's buy back.
    CHECK_FALSE(h.act(b, net::ActionKind::VendorBuy, {vid, 1, 1, static_cast<i32>(shelf.price + 1)}).ok);
    CHECK_FALSE(h.act(b, net::ActionKind::VendorBuy, {vid, 1, 1, static_cast<i32>(shelf.price)}).ok); // no gold
    h.server->debugGiveGold(b.entityId(), 100);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.gold() == 100; }));
    const u32 hidesBefore = b.inventory().count("hide");
    const auto bought = h.act(b, net::ActionKind::VendorBuy, {vid, 1, 1, static_cast<i32>(4 * n)});
    REQUIRE_MESSAGE(bought.ok, bought.message);
    CHECK(h.pumpUntil(3.0, [&]
    { return b.inventory().count("hide") == hidesBefore + n && b.gold() == 100 - 4 * n; }));
    CHECK(b.vendor()->items.size() == 1);
    open(a);
    CHECK(a.vendor()->buyback.empty()); // can't buy back what someone else bought
    CHECK_FALSE(h.act(a, net::ActionKind::VendorBuyback, {vid, 0}).ok);

    // Bought back before it reaches the shelf: it never does.
    const int logs = bagSlot(a.inventory(), "oak_log");
    REQUIRE(logs >= 0);
    REQUIRE(h.act(a, net::ActionKind::VendorSell, {vid, logs, 0}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.vendor()->buyback.size() == 1; }));
    REQUIRE(h.act(a, net::ActionKind::VendorBuyback, {vid, 0}).ok);
    h.settle(0.8);
    open(b);
    CHECK(b.vendor()->items.size() == 1);

    // At most `max` on the shelf (the oldest goes, its seller can still buy it back), and unsold
    // things go after `lasts`.
    for (const char* item : {"wildflower", "apple", "raw_meat"})
    {
        const int s = bagSlot(a.inventory(), item);
        REQUIRE(s >= 0);
        REQUIRE(h.act(a, net::ActionKind::VendorSell, {vid, s, 0}).ok);
    }
    h.settle(0.8);
    open(b);
    REQUIRE(b.vendor()->items.size() == 3);
    CHECK(std::get<ItemStack>(b.vendor()->items[1].item).item == "apple");
    CHECK(std::get<ItemStack>(b.vendor()->items[2].item).item == "raw_meat");
    REQUIRE(h.pumpUntil(5.0, [&]
    { return a.vendor()->buyback.size() == 3; }));
    h.server->debugGiveGold(a.entityId(), 100);
    h.settle(0.3);
    REQUIRE(h.act(a, net::ActionKind::VendorBuyback, {vid, 0}).ok); // the wildflowers, off the shelf already
    CHECK(a.inventory().count("wildflower") == 8);
    h.settle(3.2);
    open(b);
    CHECK(b.vendor()->items.size() == 1);
}
