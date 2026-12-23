#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/items/Inventory.h"
#include "bq/items/ItemData.h"
#include "bq/items/NpcMarket.h"
#include "bq/net/SocialMessages.h"
#include "bq/persist/CharacterStore.h"
#include "bq/persist/Database.h"
#include "bq/schema/Definitions.h"
#include "bq/script/ScriptHost.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/world/BlockRegistry.h"

#include <sol/sol.hpp>

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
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
    std::filesystem::path dataDir; // "" = no save
    std::function<void(sim::GameServerConfig&)> tweak; // milestone 13: changes to the server's config (before a restart)

    Harness(u16 p, const std::string& extra, std::filesystem::path dir = {}) : port(p), dataDir(std::move(dir))
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        content = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(content, err);
        std::vector<std::string> errors;
        content->items.parse(extra, "test_economy.json", errors);
        REQUIRE_MESSAGE(errors.empty(), (errors.empty() ? std::string() : errors.front())); // -s builds the message even when it passes
        startServer();
    }
    void restart()
    {
        bots.clear();
        server->shutdown();
        server.reset();
        startServer();
    }
    void startServer()
    {
        sim::GameServerConfig cfg;
        cfg.host.port = port;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content->contentHash;
        cfg.host.tickRate = 20;
        // Server and bots share this thread: while a slow tick loads the world on a busy machine,
        // no bot can answer, and the usual 5 s would drop it.
        cfg.host.helloTimeoutSeconds = 30.0;
        cfg.allowDebugSpawn = true;
        cfg.devCommands = true;
        cfg.starterKit = sim::demoStarterKit();
        cfg.vfs = &assets.vfs;
        cfg.dataDir = dataDir;
        if (tweak) tweak(cfg);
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
    net::ActionResult act(sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints = {}, std::vector<std::string> strs = {})
    {
        const u32 id = b.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        settle(0.2);
        return *b.result(id);
    }
    bool connectAll()
    {
        return pumpUntil(30.0, [&]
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

TEST_CASE("economy: a pawn shop's shelf survives a restart (Stage 13 milestone 2, schema v14)")
{
    // The store: a shelf round trips with its stacks, gear and times; an empty one deletes it;
    // gear on a shelf counts for the next gear uid.
    {
        persist::Database db;
        REQUIRE(db.open(":memory:"));
        REQUIRE(persist::store::migrate(db));
        CHECK(db.userVersion() == persist::kGameSchemaVersion);
        GearInstance sword;
        sword.uid = 912;
        sword.gear = "iron_sword";
        sword.affixes = {"keen"};
        sword.durability = 40;
        persist::ShelfRecord shelf{"pawnbroker@1,2,3", {{ItemStack{"hide", "", 7}, 28, 100, 200}, {sword, 90, 150, 250}}};
        REQUIRE(persist::store::saveCharacters(db, {}, {}, {}, std::span(&shelf, 1)));
        CHECK(persist::store::maxGearUid(db) >= 912);
        auto back = persist::store::loadShelves(db);
        REQUIRE(back.size() == 1);
        CHECK(back[0].place == "pawnbroker@1,2,3");
        REQUIRE(back[0].items.size() == 2);
        CHECK(std::get<ItemStack>(back[0].items[0].item) == ItemStack{"hide", "", 7});
        CHECK(back[0].items[0].price == 28);
        CHECK(back[0].items[0].from == 100);
        CHECK(back[0].items[0].until == 200);
        const auto& g = std::get<GearInstance>(back[0].items[1].item);
        CHECK(g.uid == 912);
        CHECK(g.gear == "iron_sword");
        CHECK(g.affixes == std::vector<std::string>{"keen"});
        CHECK(g.durability == 40);
        shelf.items.clear();
        REQUIRE(persist::store::saveCharacters(db, {}, {}, {}, std::span(&shelf, 1)));
        CHECK(persist::store::loadShelves(db).empty());
    }

    // The server: sold things are on the shelf after a restart, at their prices; what ran out
    // while it was down is gone.
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_pawn_shelf";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    const char* pawnJson = R"({ "vendors": [ { "id": "test_pawn", "name": "Test Pawn", "creature": "merchant_npc", "sell_rate": 0.2,
        "buys": ["material", "refined", "rune", "prop", "misc", "consumable", "part", "gear"],
        "resale": { "markup": 2.0, "after": 0.5, "lasts": 600.0, "max": 4 }, "sells": [ { "item": "coal", "count": 4 } ] } ] })";
    {
        Harness h(27331, pawnJson, dir);
        auto& a = h.addBot("Shelver", {40.5f, 2.5f});
        REQUIRE(h.connectAll());
        net::NetId pawn = h.server->debugSpawnVendor("test_pawn", {40.5f, 4.5f});
        REQUIRE(pawn);
        h.settle(1.0);
        auto open = [&](sim::BotClient& bot)
        {
            const auto r = h.act(bot, net::ActionKind::VendorOpen, {static_cast<i32>(pawn)});
            REQUIRE_MESSAGE(r.ok, r.message);
            REQUIRE(h.pumpUntil(3.0, [&]
            { return bot.vendor().has_value() && bot.vendor()->vendor == pawn; }));
        };
        open(a);
        u32 hides = 0;
        for (const char* item : {"hide", "oak_log"})
        {
            const int s = bagSlot(a.inventory(), item);
            REQUIRE(s >= 0);
            if (std::string(item) == "hide") hides = std::get<ItemStack>(a.inventory().at(s)).count;
            REQUIRE(h.act(a, net::ActionKind::VendorSell, {static_cast<i32>(pawn), s, 0}).ok);
        }
        h.settle(0.8);
        open(a);
        REQUIRE(a.vendor()->items.size() == 3);
        const auto hidePrice = a.vendor()->items[1].price;
        const auto logPrice = a.vendor()->items[2].price;
        CHECK(hidePrice == 4 * hides);

        h.server->flushPersistence();
        h.restart();
        auto& b = h.addBot("Shopper", {41.5f, 2.5f});
        REQUIRE(h.connectAll());
        pawn = h.server->debugSpawnVendor("test_pawn", {40.5f, 4.5f}); // the same place: it takes its shelf back
        REQUIRE(pawn);
        h.settle(0.5);
        open(b);
        REQUIRE(b.vendor()->items.size() == 3);
        CHECK(std::get<ItemStack>(b.vendor()->items[1].item) == ItemStack{"hide", "", hides});
        CHECK(b.vendor()->items[1].price == hidePrice);
        CHECK(std::get<ItemStack>(b.vendor()->items[2].item).item == "oak_log");
        CHECK(b.vendor()->items[2].price == logPrice);

        // Buy the hides: that is saved too.
        h.server->debugGiveGold(b.entityId(), hidePrice);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return b.gold() == hidePrice; }));
        const auto bought = h.act(b, net::ActionKind::VendorBuy, {static_cast<i32>(pawn), 1, 1, static_cast<i32>(hidePrice)});
        REQUIRE_MESSAGE(bought.ok, bought.message);
        h.server->flushPersistence();
        h.bots.clear();
        h.server->shutdown();
        h.server.reset();
    }
    {
        // While the server is down, the logs run out; a second shelf elsewhere is untouched.
        persist::Database db;
        REQUIRE(db.open((dir / "game.db").string()));
        auto shelves = persist::store::loadShelves(db);
        REQUIRE(shelves.size() == 1);
        REQUIRE(shelves[0].items.size() == 1);
        CHECK(std::get<ItemStack>(shelves[0].items[0].item).item == "oak_log");
        CHECK(shelves[0].place.starts_with("test_pawn@40,"));
        const i64 now = static_cast<i64>(std::time(nullptr));
        shelves[0].items.push_back({ItemStack{"coal", "", 3}, 9, now - 5, now + 600});
        shelves[0].items[0].until = now - 1;
        persist::ShelfRecord other{"test_pawn@0,0,0", {{ItemStack{"apple", "", 1}, 2, now, now + 600}}};
        shelves.push_back(other);
        REQUIRE(persist::store::saveCharacters(db, {}, {}, {}, shelves));
    }
    {
        Harness h(27332, pawnJson, dir);
        auto& b = h.addBot("Shopper", {41.5f, 2.5f});
        REQUIRE(h.connectAll());
        const net::NetId pawn = h.server->debugSpawnVendor("test_pawn", {40.5f, 4.5f});
        REQUIRE(pawn);
        h.settle(0.5);
        const auto r = h.act(b, net::ActionKind::VendorOpen, {static_cast<i32>(pawn)});
        REQUIRE_MESSAGE(r.ok, r.message);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return b.vendor().has_value() && b.vendor()->vendor == pawn; }));
        REQUIRE(b.vendor()->items.size() == 2);
        CHECK(std::get<ItemStack>(b.vendor()->items[1].item) == ItemStack{"coal", "", 3});
        h.server->flushPersistence(); // the run-out logs leave the save; the other shelf stays
        h.bots.clear();
        h.server->shutdown();
        h.server.reset();
    }
    {
        persist::Database db;
        REQUIRE(db.open((dir / "game.db").string()));
        const auto shelves = persist::store::loadShelves(db);
        REQUIRE(shelves.size() == 2);
        for (const auto& s : shelves)
        {
            REQUIRE(s.items.size() == 1);
            CHECK(std::get<ItemStack>(s.items[0].item).item == (s.place == "test_pawn@0,0,0" ? "apple" : "coal"));
        }
    }
    std::filesystem::remove_all(dir, ec);
}

// ---- milestone 3: the wholesaler -----------------------------------------------------------------

TEST_CASE("economy: the wholesaler's bulk rates and discounts (Stage 13 milestone 3)")
{
    const auto& d = db();
    // The rate rises evenly to the full-stack rate, never below the base; the discount counts
    // each `per` past the first, up to `most`.
    CHECK(bulkSellRate(0.3, 0.45, 0, 64) == doctest::Approx(0.3));
    CHECK(bulkSellRate(0.3, 0.45, 32, 64) == doctest::Approx(0.375));
    CHECK(bulkSellRate(0.3, 0.45, 64, 64) == doctest::Approx(0.45));
    CHECK(bulkSellRate(0.3, 0.45, 200, 64) == doctest::Approx(0.45));
    CHECK(bulkSellRate(0.5, 0.45, 64, 64) == doctest::Approx(0.5));
    CHECK(bulkDiscount(19, 20, 0.1, 0.3) == doctest::Approx(0.0));
    CHECK(bulkDiscount(20, 20, 0.1, 0.3) == doctest::Approx(0.0));
    CHECK(bulkDiscount(40, 20, 0.1, 0.3) == doctest::Approx(0.1));
    CHECK(bulkDiscount(60, 20, 0.1, 0.3) == doctest::Approx(0.2));
    CHECK(bulkDiscount(100, 20, 0.1, 0.3) == doctest::Approx(0.3));
    CHECK(bulkDiscount(40, 0, 0.1, 0.3) == doctest::Approx(0.0));

    // The shipped wholesaler: raw and refined materials only, more for a full stack.
    const VendorDef* w = d.vendor("wholesaler");
    REQUIRE(w);
    REQUIRE(w->bulk);
    const u32 full = d.maxStack("iron_ore");
    CHECK(vendorPays(d, ItemStack{"iron_ore", "", 1}, *w).value_or(-1.0) == doctest::Approx(bulkSellRate(0.3, 0.45, 1, full)));
    CHECK(vendorPays(d, ItemStack{"iron_ore", "", full}, *w).value_or(-1.0) == doctest::Approx(0.45));
    CHECK(vendorPays(d, ItemStack{"planks", "", full}, *w).value_or(-1.0) == doctest::Approx(0.45));
    CHECK_FALSE(vendorPays(d, kIronSword, *w));
    CHECK_FALSE(vendorPays(d, ItemStack{"cooked_meat", "", 1}, *w));
    // A full stack of clay, which no specialist prefers, fetches most there; one lump doesn't.
    double rate = 0.0;
    CHECK(bestMerchantFor(d, ItemStack{"clay", "", d.maxStack("clay")}, &rate)->id == "wholesaler");
    CHECK(rate == doctest::Approx(0.45));
    CHECK(bestMerchantFor(d, ItemStack{"clay", "", 1}, &rate)->id != "wholesaler");
    // A specialist still pays more for its own kind: the carpenter for wood.
    CHECK(bestMerchantFor(d, ItemStack{"oak_log", "", d.maxStack("oak_log")}, &rate)->id == "carpenter_trainer");

    // A bulk block is checked, and so is buying low and selling back.
    ItemDatabase bad;
    std::vector<std::string> errors;
    bad.parse(R"({ "vendors": [ { "id": "a", "creature": "npc", "sell_rate": 0.3, "markup": 2, "bulk": { "sell_rate": 0.2 } },
                                { "id": "b", "creature": "npc", "markup": 2, "bulk": { "per": 0 } },
                                { "id": "c", "creature": "npc", "markup": 2, "bulk": { "most": 0.95 } },
                                { "id": "d", "creature": "npc", "markup": 2, "bulk": 3 },
                                { "id": "e", "creature": "npc", "sell_rate": 0.3, "markup": 1.2, "bulk": { "sell_rate": 0.45, "most": 0.3 } },
                                { "id": "f", "creature": "npc", "sell_rate": 0.3, "markup": 1.6, "bulk": { "sell_rate": 0.45, "most": 0.3 } } ] })",
        "test.json", errors);
    CHECK(errors.size() == 5);
    CHECK(bad.vendor("f"));

    // VendorStock carries the bulk terms; out of range is refused.
    net::VendorStock vs;
    vs.vendor = 9;
    vs.name = "Wholesaler";
    vs.bulkRate = 0.45f;
    vs.bulkPer = 20;
    vs.bulkStep = 0.1f;
    vs.bulkMost = 0.3f;
    const auto back = net::decodeVendorStock(net::encode(vs));
    REQUIRE(back);
    CHECK(back->bulkRate == doctest::Approx(0.45f));
    CHECK(back->bulkPer == 20);
    CHECK(back->bulkStep == doctest::Approx(0.1f));
    CHECK(back->bulkMost == doctest::Approx(0.3f));
    vs.bulkMost = 2.0f;
    CHECK_FALSE(net::decodeVendorStock(net::encode(vs)));
}

TEST_CASE("economy: buying and selling in bulk at the wholesaler (Stage 13 milestone 3, ENet)")
{
    Harness h(27333, "{}");
    auto& a = h.addBot("Bulker", {50.5f, 2.5f});
    REQUIRE(h.connectAll());
    const net::NetId whole = h.server->debugSpawnVendor("wholesaler", {50.5f, 4.5f});
    REQUIRE(whole);
    h.settle(1.0);
    const i32 vid = static_cast<i32>(whole);
    const auto r = h.act(a, net::ActionKind::VendorOpen, {vid});
    REQUIRE_MESSAGE(r.ok, r.message);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.vendor().has_value() && a.vendor()->vendor == whole; }));
    const auto& d = *h.content->items.vendor("wholesaler");
    const ItemDatabase& items = h.content->items;
    CHECK(a.vendor()->bulkRate == doctest::Approx(0.45f));
    CHECK(a.vendor()->bulkPer == 20);

    // The listed price is per purchase, with the discount for that many: 60 ore is 20% off.
    auto listed = [&](size_t i)
    {
        const VendorEntry& e = d.sells[i];
        const double base = std::ceil(items.valueOf(e.item, e.variant) * e.count * d.markup);
        return static_cast<u32>(std::ceil(base * (1.0 - bulkDiscount(e.count, 20, 0.1, 0.3)) - 1e-9));
    };
    REQUIRE(d.sells[1].count == 60);
    CHECK(a.vendor()->items[0].price == listed(0));
    CHECK(a.vendor()->items[1].price == listed(1));
    CHECK(a.vendor()->items[1].price < 3 * a.vendor()->items[0].price);

    // Selling: the whole stack of coal at its bulk rate, then one iron ore at the base rate.
    const u32 coal = a.inventory().count("coal");
    const int coalSlot = bagSlot(a.inventory(), "coal");
    REQUIRE(coalSlot >= 0);
    const u32 coalEach = sellPriceEach(items, ItemStack{"coal", "", 1}, bulkSellRate(0.3, 0.45, coal, items.maxStack("coal")));
    REQUIRE(h.act(a, net::ActionKind::VendorSell, {vid, coalSlot, 0}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() == static_cast<u64>(coalEach) * coal; }));
    const u64 afterCoal = a.gold();
    const int oreSlot = bagSlot(a.inventory(), "iron_ore");
    REQUIRE(oreSlot >= 0);
    REQUIRE(h.act(a, net::ActionKind::VendorSell, {vid, oreSlot, 1}).ok);
    const u32 oneOre = sellPriceEach(items, ItemStack{"iron_ore", "", 1}, bulkSellRate(0.3, 0.45, 1, items.maxStack("iron_ore")));
    CHECK(h.pumpUntil(3.0, [&]
    { return a.gold() == afterCoal + oneOre; }));

    // Buying five bundles of 20 at once: 100 units, 30% off the lot.
    h.server->debugGiveGold(a.entityId(), 5000);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() >= 5000; }));
    const u64 before = a.gold();
    const u32 copper = a.inventory().count("copper_ore");
    const double base = std::ceil(items.valueOf("copper_ore", "") * 20 * d.markup);
    const u64 lot = static_cast<u64>(std::ceil(base * 5 * 0.7 - 1e-9));
    const auto bought = h.act(a, net::ActionKind::VendorBuy, {vid, 0, 5, 0});
    REQUIRE_MESSAGE(bought.ok, bought.message);
    CHECK(h.pumpUntil(3.0, [&]
    { return a.inventory().count("copper_ore") == copper + 100 && a.gold() == before - lot; }));
}

TEST_CASE("economy: the Artificer's Trade tab (Stage 13 milestone 4)")
{
    const auto& d = db();
    // Gear with affixes is `affixed`; plain gear isn't.
    GearInstance swift = kIronSword;
    swift.affixes = {"swift"};
    CHECK(has(tradeKinds(d, swift), "affixed"));
    CHECK(has(tradeKinds(d, swift), "weapon"));
    CHECK_FALSE(has(tradeKinds(d, kIronSword), "affixed"));
    CHECK(has(tradeKinds(d, ItemStack{"bone_dust", "", 1}), "magic"));
    CHECK(has(tradeKinds(d, ItemStack{"warden_core", "", 1}), "magic"));

    // The shipped Artificer: 0.55 for runes, gems, magical materials and affixed gear; nothing else.
    const VendorDef* art = d.vendor("artificer");
    REQUIRE(art);
    CHECK(art->creature == "artificer");
    CHECK(art->faction == "artificers_guild");
    CHECK(art->standingPays);
    CHECK(vendorPays(d, swift, *art).value_or(-1.0) == doctest::Approx(0.55));
    CHECK(vendorPays(d, ItemStack{"rune_swift", "", 1}, *art).value_or(-1.0) == doctest::Approx(0.55));
    CHECK(vendorPays(d, ItemStack{"ruby", "", 1}, *art).value_or(-1.0) == doctest::Approx(0.55));
    CHECK(vendorPays(d, ItemStack{"bone_dust", "", 3}, *art).value_or(-1.0) == doctest::Approx(0.55));
    CHECK_FALSE(vendorPays(d, kIronSword, *art));
    CHECK_FALSE(vendorPays(d, ItemStack{"iron_ore", "", 1}, *art));
    // So an affixed sword fetches most there, a plain one still at the smith.
    CHECK(bestMerchantFor(d, swift)->id == "artificer");
    CHECK(bestMerchantFor(d, kIronSword)->id == "smith_trainer");
    // Some of its stock waits for a standing.
    auto needs = [&](const std::string& item)
    {
        for (const auto& e : art->sells)
            if (e.item == item) return e.needsTier;
        return std::string("missing");
    };
    CHECK(needs("rune_steady").empty());
    CHECK(needs("rune_woodsman") == "friendly");
    CHECK(needs("rune_lifedrinker") == "honored");
    CHECK(needs("warden_core") == "honored");

    // VendorStock carries the standing bonus; over 50% is refused.
    net::VendorStock vs;
    vs.vendor = 9;
    vs.name = "Artificer";
    vs.payBonus = 15;
    const auto back = net::decodeVendorStock(net::encode(vs));
    REQUIRE(back);
    CHECK(back->payBonus == 15);
    auto bytes = net::encode(vs);
    bytes.back() = 51;
    CHECK_FALSE(net::decodeVendorStock(bytes));
}

TEST_CASE("economy: standing_pays is checked against the best standing tier (Stage 13 milestone 4)")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    const auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    const VendorDef* art = content->items.vendor("artificer");
    REQUIRE(art);
    CHECK(standingPaysError(*content, *art).empty());
    VendorDef v = *art;
    v.markup = 0.8; // 0.8 x 0.85 = 0.68, below 0.55 + 0.15: buying and selling back would make gold
    CHECK_FALSE(standingPaysError(*content, v).empty());
    v = *art;
    v.preferRate = 0.9; // 0.9 + 0.15 is over 1
    v.markup = 4.0;
    CHECK_FALSE(standingPaysError(*content, v).empty());
    v = *art;
    v.faction = "wild_beasts"; // keeps no standing
    CHECK_FALSE(standingPaysError(*content, v).empty());
    v.standingPays = false;
    CHECK(standingPaysError(*content, v).empty());
}

TEST_CASE("economy: selling to the Artificer, by standing (Stage 13 milestone 4, ENet)")
{
    Harness h(27334, "{}");
    auto& a = h.addBot("Enchanted", {60.5f, 2.5f});
    REQUIRE(h.connectAll());
    const net::NetId art = h.server->debugSpawnVendor("artificer", {60.5f, 4.5f});
    REQUIRE(art);
    h.settle(1.0);
    const i32 vid = static_cast<i32>(art);
    const ItemDatabase& items = h.content->items;
    auto open = [&]
    {
        const auto r = h.act(a, net::ActionKind::VendorOpen, {vid});
        REQUIRE_MESSAGE(r.ok, r.message);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return a.vendor().has_value() && a.vendor()->vendor == art; }));
    };
    // Two affixed swords in the bag, put there by the server.
    GearInstance swift = kIronSword;
    swift.affixes = {"swift"};
    Inventory* inv = h.server->inventoryOf(a.entityId());
    REQUIRE(inv);
    swift.uid = 900001;
    REQUIRE(inv->addGear(swift));
    swift.uid = 900002;
    REQUIRE(inv->addGear(swift));
    inv->markAllDirty();
    auto swordSlot = [&]
    {
        for (int s = 0; s < kInventorySlots; ++s)
            if (const auto* g = std::get_if<GearInstance>(&a.inventory().at(s)); g && !g->affixes.empty()) return s;
        return -1;
    };
    REQUIRE(h.pumpUntil(3.0, [&]
    { return swordSlot() >= 0; }));

    // Neutral: 0.55 of its value, no bonus; the Honored rune is locked.
    open();
    CHECK(a.vendor()->payBonus == 0);
    const VendorDef& def = *items.vendor("artificer");
    for (size_t i = 0; i < def.sells.size(); ++i)
        if (def.sells[i].item == "rune_lifedrinker") CHECK_FALSE(a.vendor()->items[i].locked.empty());
    const u32 neutral = sellPriceEach(items, swift, 0.55);
    REQUIRE(h.act(a, net::ActionKind::VendorSell, {vid, swordSlot(), 0}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() == neutral; }));

    // Exalted with the Artificers Guild: 15% of value more, and the rune unlocks.
    REQUIRE(h.act(a, net::ActionKind::SetReputation, {2500}, {"artificers_guild"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.standing("artificers_guild") == 2500; }));
    open();
    CHECK(a.vendor()->payBonus == 15);
    CHECK(a.vendor()->discount == 15);
    for (size_t i = 0; i < def.sells.size(); ++i)
        if (def.sells[i].item == "rune_lifedrinker") CHECK(a.vendor()->items[i].locked.empty());
    const u32 exalted = sellPriceEach(items, swift, 0.70);
    CHECK(exalted > neutral);
    REQUIRE(h.act(a, net::ActionKind::VendorSell, {vid, swordSlot(), 0}).ok);
    CHECK(h.pumpUntil(3.0, [&]
    { return a.gold() == static_cast<u64>(neutral) + exalted; }));
}

// ---- Stage 13 milestone 5: the market on the server ------------------------------------------

namespace
{

const char* kBrokerJson = R"({ "vendors": [ { "id": "test_broker", "name": "Broker", "creature": "merchant_npc", "broker": true } ] })";

// Does the bot's mailbox hold a letter whose subject starts with `subject`? Its gold, if so.
std::optional<u32> letter(const sim::BotClient& b, const std::string& subject)
{
    for (const auto& l : b.mail().letters)
        if (l.subject.rfind(subject, 0) == 0) return l.gold;
    return std::nullopt;
}

} // namespace

TEST_CASE("economy: the market's store, terms and messages (Stage 13 milestone 5, schema v15)")
{
    // The store: listings with stacks and gear round trip; erased ones go; sales keep the newest 20
    // per item; gear in the market counts for the next gear uid.
    {
        persist::Database db;
        REQUIRE(db.open(":memory:"));
        REQUIRE(persist::store::migrate(db));
        CHECK(db.userVersion() >= 15);
        GearInstance sword;
        sword.uid = 7712;
        sword.gear = "sword";
        sword.affixes = {"swift"};
        persist::MarketChanges ch;
        ch.listings.push_back({false, {4, "alice", "Alice", 0, "", ItemStack{"hide", "", 12}, 30, 1, 1000, 260200}});
        ch.listings.push_back({false, {9, "bob", "Bob", 0, "", sword, 900, 27, 1100, 605900}});
        for (int i = 0; i < 25; ++i) ch.sales.push_back({"hide", 3, static_cast<u64>(10 + i), 2000 + i, 0});
        ch.sales.push_back({"sword", 1, 850, 3000, 0});
        REQUIRE(persist::store::saveCharacters(db, {}, {}, {}, {}, ch));
        CHECK(persist::store::maxGearUid(db) >= 7712);
        auto ls = persist::store::loadListings(db);
        REQUIRE(ls.size() == 2);
        CHECK(ls[0].id == 4);
        CHECK(ls[0].seller == "alice");
        CHECK(std::get<ItemStack>(ls[0].item) == ItemStack{"hide", "", 12});
        CHECK(ls[0].price == 30);
        CHECK(ls[0].fee == 1);
        CHECK(ls[0].expires == 260200);
        const auto& g = std::get<GearInstance>(ls[1].item);
        CHECK(g.uid == 7712);
        CHECK(g.affixes == std::vector<std::string>{"swift"});
        const auto sales = persist::store::loadSales(db);
        CHECK(std::count_if(sales.begin(), sales.end(), [](const auto& s)
        { return s.key == "hide"; }) == 20);
        CHECK(std::find_if(sales.begin(), sales.end(), [](const auto& s)
        { return s.key == "hide"; })
                  ->price == 15); // the oldest 5 went
        persist::MarketChanges gone;
        gone.listings.push_back({true, ls[0]});
        REQUIRE(persist::store::saveCharacters(db, {}, {}, {}, {}, gone));
        CHECK(persist::store::loadListings(db).size() == 1);
    }

    // game.json "market": the defaults, and what is refused.
    {
        const auto cfg = parseGameConfig("{}");
        REQUIRE(cfg);
        CHECK(cfg->market.feePerDay == doctest::Approx(0.01));
        CHECK(cfg->market.cut == doctest::Approx(0.05));
        CHECK(cfg->market.days == std::vector<int>{1, 3, 7});
        CHECK(cfg->market.defaultDays == 3);
        CHECK(cfg->market.maxListings == 20);
        CHECK(cfg->market.maxPrice == 10000000);
        const auto set = parseGameConfig(R"({ "market": { "cut": 0.1, "days": [2, 5], "default_days": 5, "max_listings": 4 } })");
        REQUIRE(set);
        CHECK(set->market.days == std::vector<int>{2, 5});
        CHECK(set->market.maxListings == 4);
        for (const char* bad : {R"({ "market": { "cut": 0.9 } })", R"({ "market": { "days": [] } })", R"({ "market": { "days": [3, 40] } })",
                 R"({ "market": { "default_days": 2 } })", R"({ "market": { "max_listings": 0 } })", R"({ "market": { "max_price": 0 } })",
                 R"({ "market": { "fee_per_day": -0.1 } })", R"({ "market": 3 })"})
            CHECK_MESSAGE(!parseGameConfig(bad), bad);
    }

    // A Broker sells and buys nothing itself.
    {
        ItemDatabase bad;
        std::vector<std::string> errors;
        bad.parse(R"({ "vendors": [ { "id": "a", "creature": "npc", "broker": true, "buys": ["gear"] },
                                    { "id": "b", "creature": "npc", "broker": true, "bank": true },
                                    { "id": "c", "creature": "npc", "broker": true } ] })",
            "test.json", errors);
        CHECK(errors.size() == 2);
        REQUIRE(bad.vendor("c"));
        CHECK(bad.vendor("c")->broker);
    }

    // MarketState round trips; out of range is refused.
    net::MarketState m;
    m.broker = 12;
    m.view = 1;
    m.query = "hide";
    m.page = 0;
    m.total = 3;
    m.rows.push_back({5, ItemStack{"hide", "", 4}, 40, "Alice", 3600, true});
    m.yours = 1;
    m.maxListings = 20;
    m.feePerDay = 0.01f;
    m.cut = 0.05f;
    m.feeMin = 1;
    m.days = {1, 3, 7};
    m.defaultDays = 3;
    m.sort = 2; // milestone 6
    m.historyName = "Hide";
    m.history = {{40, 4, 3600}, {12, 1, 90000}};
    const auto back = net::decodeMarketState(net::encode(m));
    REQUIRE(back);
    CHECK(back->broker == 12);
    CHECK(back->query == "hide");
    REQUIRE(back->rows.size() == 1);
    CHECK(back->rows[0].id == 5);
    CHECK(std::get<ItemStack>(back->rows[0].item) == ItemStack{"hide", "", 4});
    CHECK(back->rows[0].seller == "Alice");
    CHECK(back->rows[0].mine);
    CHECK(back->days == std::vector<u8>{1, 3, 7});
    CHECK(back->cut == doctest::Approx(0.05f));
    CHECK(back->sort == 2);
    CHECK(back->historyName == "Hide");
    REQUIRE(back->history.size() == 2);
    CHECK(back->history[1].price == 12);
    CHECK(back->history[1].secondsAgo == 90000);
    m.sort = 3;
    CHECK_FALSE(net::decodeMarketState(net::encode(m)));
    m.sort = 0;
    m.view = 2;
    CHECK_FALSE(net::decodeMarketState(net::encode(m)));
    m.view = 1;
    m.total = 0; // fewer matches than rows
    CHECK_FALSE(net::decodeMarketState(net::encode(m)));
}

TEST_CASE("economy: listing, buying and cancelling at a Broker (Stage 13 milestone 5, ENet)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_market";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Harness h(27335, kBrokerJson, dir);
    auto& a = h.addBot("Marketeer", {70.5f, 2.5f});
    auto& b = h.addBot("Shopper", {71.5f, 2.5f});
    auto& c = h.addBot("Latecomer", {69.5f, 2.5f});
    REQUIRE(h.connectAll());
    const net::NetId broker = h.server->debugSpawnVendor("test_broker", {70.5f, 4.5f});
    REQUIRE(broker);
    h.settle(1.0);
    const i32 bid = static_cast<i32>(broker);

    // Talking to a Broker opens the market: your listings (none), and the terms.
    REQUIRE(h.act(a, net::ActionKind::VendorOpen, {bid}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.market() && a.market()->broker == broker; }));
    CHECK(a.market()->view == 0);
    CHECK(a.market()->rows.empty());
    CHECK(a.market()->maxListings == 20);
    CHECK(a.market()->days == std::vector<u8>{1, 3, 7});
    CHECK_FALSE(h.act(a, net::ActionKind::VendorBuy, {bid, 0, 1}).ok);

    // Refusals: a price out of range, a duration not offered, an empty slot, no gold for the fee.
    const int hides = bagSlot(a.inventory(), "hide");
    REQUIRE(hides >= 0);
    const u32 nHides = std::get<ItemStack>(a.inventory().at(hides)).count;
    REQUIRE(nHides >= 2);
    CHECK_FALSE(h.act(a, net::ActionKind::MarketList, {bid, hides, 0, 0, 3}).ok);
    CHECK_FALSE(h.act(a, net::ActionKind::MarketList, {bid, hides, 0, 100, 2}).ok);
    CHECK_FALSE(h.act(a, net::ActionKind::MarketList, {bid, 35, 0, 100, 3}).ok);
    CHECK_FALSE(h.act(a, net::ActionKind::MarketList, {bid, hides, static_cast<i32>(nHides + 1), 100, 3}).ok);
    REQUIRE(a.gold() == 0);
    const auto noFee = h.act(a, net::ActionKind::MarketList, {bid, hides, 0, 100, 3});
    CHECK_FALSE(noFee.ok);
    CHECK(noFee.message == "The fee is 3 gold");

    // List part of the stack for 3 days at 100: the fee is 1% a day (3 gold).
    h.server->debugGiveGold(a.entityId(), 50);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() == 50; }));
    const auto listed = h.act(a, net::ActionKind::MarketList, {bid, hides, 2, 100, 3});
    REQUIRE_MESSAGE(listed.ok, listed.message);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() == 47 && a.inventory().count("hide") == nHides - 2 && a.market() && a.market()->rows.size() == 1; }));
    const u32 hideId = a.market()->rows[0].id;
    CHECK(std::get<ItemStack>(a.market()->rows[0].item) == ItemStack{"hide", "", 2});
    CHECK(a.market()->rows[0].secondsLeft > 3 * 86400 - 60);
    CHECK(a.market()->yours == 1);
    REQUIRE(h.server->listings().size() == 1);

    // Someone else finds it by name, cheapest first, and can't buy at a price they didn't see.
    REQUIRE(h.act(b, net::ActionKind::MarketSearch, {bid, 0}, {"HIDE"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.market() && b.market()->view == 1 && b.market()->total == 1; }));
    CHECK(b.market()->rows[0].id == hideId);
    CHECK(b.market()->rows[0].seller == "Marketeer");
    CHECK_FALSE(b.market()->rows[0].mine);
    REQUIRE(h.act(b, net::ActionKind::MarketSearch, {bid, 0}, {"dragon"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.market()->total == 0; }));
    CHECK_FALSE(h.act(b, net::ActionKind::MarketBuy, {bid, static_cast<i32>(hideId), 100}).ok); // no gold
    h.server->debugGiveGold(b.entityId(), 500);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.gold() == 500; }));
    CHECK_FALSE(h.act(b, net::ActionKind::MarketBuy, {bid, static_cast<i32>(hideId), 99}).ok);
    CHECK_FALSE(h.act(a, net::ActionKind::MarketBuy, {bid, static_cast<i32>(hideId), 100}).ok); // your own

    // Bought: the hides to the buyer's bag, 95 gold (less the 5% cut) to the seller by mail.
    const u32 bHides = b.inventory().count("hide");
    const auto bought = h.act(b, net::ActionKind::MarketBuy, {bid, static_cast<i32>(hideId), 100});
    REQUIRE_MESSAGE(bought.ok, bought.message);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.gold() == 400 && b.inventory().count("hide") == bHides + 2 && letter(a, "Sold: Hide x2") == 95u; }));
    CHECK(h.server->listings().empty());
    const auto sales = h.server->recentSales("hide");
    REQUIRE(sales.size() == 1);
    CHECK(sales[0].price == 100);
    CHECK(sales[0].count == 2);
    const auto audited = h.server->auditRows({{}, "sale"}); // Stage 16 milestone 9
    REQUIRE(audited.size() == 1);
    CHECK(audited[0].actor == persist::foldName(a.config().name));
    CHECK(audited[0].target == persist::foldName(b.config().name));
    CHECK(h.server->auditText(audited[0]).find("Hide x2 for 100 gold") != std::string::npos);
    CHECK_FALSE(h.act(b, net::ActionKind::MarketBuy, {bid, static_cast<i32>(hideId), 100}).ok);

    // Two buyers for one listing in the same tick: the first wins, the second is told "Already sold".
    const int logs = bagSlot(a.inventory(), "oak_log");
    REQUIRE(logs >= 0);
    REQUIRE(h.act(a, net::ActionKind::MarketList, {bid, logs, 1, 20, 1}).ok);
    REQUIRE(h.server->listings().size() == 1);
    const i32 logId = static_cast<i32>(h.server->listings().begin()->first);
    h.server->debugGiveGold(c.entityId(), 100);
    REQUIRE(h.act(c, net::ActionKind::MarketOpen, {bid}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return c.gold() == 100; }));
    const u32 r1 = b.sendAction(net::ActionKind::MarketBuy, {bid, logId, 20}, {});
    const u32 r2 = c.sendAction(net::ActionKind::MarketBuy, {bid, logId, 20}, {});
    REQUIRE(h.pumpUntil(5.0, [&]
    { return b.result(r1).has_value() && c.result(r2).has_value(); }));
    CHECK(b.result(r1)->ok != c.result(r2)->ok);
    const net::ActionResult loser = b.result(r1)->ok ? *c.result(r2) : *b.result(r1);
    CHECK(loser.message == "Already sold");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return letter(a, "Sold: Oak Log").has_value(); }));
    CHECK(letter(a, "Sold: Oak Log") == 19u); // 20 less a 1 gold cut
    CHECK(b.gold() + c.gold() == 400 + 100 - 20);

    // Cancelling: the item comes back to the bag; the fee doesn't.
    const int coal = bagSlot(a.inventory(), "coal");
    REQUIRE(coal >= 0);
    const u32 nCoal = a.inventory().count("coal");
    const u64 gold = a.gold();
    REQUIRE(h.act(a, net::ActionKind::MarketList, {bid, coal, 0, 500, 7}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.inventory().count("coal") == 0 && a.gold() == gold - 35; }));
    const i32 coalId = static_cast<i32>(h.server->listings().begin()->first);
    CHECK_FALSE(h.act(b, net::ActionKind::MarketCancel, {bid, coalId}).ok); // not theirs
    const auto cancelled = h.act(a, net::ActionKind::MarketCancel, {bid, coalId});
    REQUIRE_MESSAGE(cancelled.ok, cancelled.message);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.inventory().count("coal") == nCoal; }));
    CHECK(a.gold() == gold - 35);
    CHECK(h.server->listings().empty());

    // Walking away closes the window, and a Broker must be in reach.
    h.server->debugTeleport(a.entityId(), {90.5f, 3.0f, 2.5f});
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.market() && a.market()->broker == 0; }));
    CHECK(h.act(a, net::ActionKind::MarketOpen, {bid}).message == "Too far away");
}

TEST_CASE("economy: tradeTier is the highest material tier (Stage 13 milestone 6)")
{
    const ItemDatabase& d = db();
    CHECK(tradeTier(d, kIronSword) == 2);  // iron blade and guard, oak hilt
    CHECK(tradeTier(d, kLeatherBoots) == 1);
    CHECK(tradeTier(d, ItemStack{"blade", "iron", 1}) == 2); // a part, by its material
    CHECK(tradeTier(d, ItemStack{"iron_ingot", "", 5}) == 2); // a material's item
    CHECK(tradeTier(d, ItemStack{"coal", "", 5}) == 0);
    CHECK(tradeTier(d, SlotContent{}) == 0);
}

TEST_CASE("economy: searching the market with filters, orders, pages and recent prices (Stage 13 milestone 6, ENet)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_market_search";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Harness h(27337, kBrokerJson, dir);
    h.content->config.market.searchBurst = 1000; // milestone 13: this test searches back to back; the allowance has its own test
    auto& a = h.addBot("Seller", {80.5f, 2.5f});
    auto& b = h.addBot("Browser", {81.5f, 2.5f});
    REQUIRE(h.connectAll());
    const net::NetId broker = h.server->debugSpawnVendor("test_broker", {80.5f, 4.5f});
    REQUIRE(broker);
    h.settle(1.0);
    const i32 bid = static_cast<i32>(broker);

    // Two swords (iron, tier 2, and copper, tier 1) put in the bag by the server, and gold for fees.
    GearInstance iron = kIronSword, copper = gear("sword", {{"blade", "blade", "copper"}, {"hilt", "hilt", "oak"}, {"guard", "guard", "copper"}});
    iron.uid = 910001;
    copper.uid = 910002;
    Inventory* inv = h.server->inventoryOf(a.entityId());
    REQUIRE(inv);
    REQUIRE(inv->addGear(iron));
    REQUIRE(inv->addGear(copper));
    inv->markAllDirty();
    h.server->debugGiveGold(a.entityId(), 500);
    h.server->debugGiveGold(b.entityId(), 500);
    auto gearSlot = [&](const std::string& material)
    {
        for (int s = 0; s < kInventorySlots; ++s)
            if (const auto* g = std::get_if<GearInstance>(&a.inventory().at(s)); g && g->parts.front().material == material) return s;
        return -1;
    };
    REQUIRE(h.pumpUntil(3.0, [&]
    { return gearSlot("iron") >= 0 && gearSlot("copper") >= 0 && a.gold() == 500; }));
    REQUIRE(h.act(a, net::ActionKind::MarketOpen, {bid}).ok);

    // Five listings, in this order: iron sword 300 (7 days), copper sword 120 (3 days), 4 hides 40
    // (1 day: 10 each), 10 coal 30 (3 days: 3 each), a healing potion 15 (7 days).
    auto list = [&](int slot, int count, int price, int days)
    {
        REQUIRE(slot >= 0);
        const auto r = h.act(a, net::ActionKind::MarketList, {bid, slot, count, price, days});
        REQUIRE_MESSAGE(r.ok, r.message);
    };
    list(gearSlot("iron"), 0, 300, 7);
    list(gearSlot("copper"), 0, 120, 3);
    list(bagSlot(a.inventory(), "hide"), 4, 40, 1);
    list(bagSlot(a.inventory(), "coal"), 10, 30, 3);
    list(bagSlot(a.inventory(), "minor_healing_potion"), 1, 15, 7);
    REQUIRE(h.server->listings().size() == 5);
    std::map<u32, std::string> names; // listing id -> what it is
    for (const auto& [id, l] : h.server->listings())
        names[static_cast<u32>(id)] = std::holds_alternative<GearInstance>(l.item) ? std::get<GearInstance>(l.item).parts.front().material : std::get<ItemStack>(l.item).item;

    // ints: broker, page, sort, slot, tier low, tier high, price low, price high; strs: name, category, kind.
    auto search = [&](std::vector<i32> ints, std::vector<std::string> strs = {""})
    {
        ints.insert(ints.begin(), bid);
        const auto r = h.act(b, net::ActionKind::MarketSearch, ints, strs);
        REQUIRE_MESSAGE(r.ok, r.message);
        std::vector<std::string> got;
        for (const auto& row : b.market()->rows) got.push_back(names[row.id]);
        return got;
    };
    using V = std::vector<std::string>;
    CHECK(search({0, 0}) == V{"coal", "hide", "minor_healing_potion", "copper", "iron"}); // cheapest each
    CHECK(b.market()->sort == 0);
    CHECK(search({0, 1}) == V{"minor_healing_potion", "coal", "hide", "copper", "iron"}); // newest
    CHECK(b.market()->sort == 1);
    CHECK(search({0, 2}) == V{"hide", "copper", "coal", "iron", "minor_healing_potion"}); // ending soonest
    CHECK(search({0, 0, -1, 0, 0, 0, 0}, {"", "gear"}) == V{"copper", "iron"});
    CHECK(search({0, 0, -1, 0, 0, 0, 0}, {"", "", "weapon"}) == V{"copper", "iron"});
    CHECK(search({0, 0, -1, 0, 0, 0, 0}, {"", "consumable"}) == V{"minor_healing_potion"});
    CHECK(search({0, 0, static_cast<i32>(EquipSlot::Weapon)}) == V{"copper", "iron"});
    CHECK(search({0, 0, static_cast<i32>(EquipSlot::Helm)}).empty());
    CHECK(search({0, 0, -1, 2, 2}) == V{"iron"}); // tier 2 only
    CHECK(search({0, 0, -1, 0, 1}) == V{"copper"}); // at most tier 1: things with no material don't count
    CHECK(search({0, 0, -1, 0, 0, 0, 50}) == V{"coal", "hide", "minor_healing_potion"}); // the lot's price
    CHECK(search({0, 0, -1, 0, 0, 100, 0}) == V{"copper", "iron"});
    CHECK(search({0, 0, -1, 0, 0, 0, 0}, {"sword", "gear", "weapon"}) == V{"copper", "iron"});
    // A page past the end shows the last one.
    CHECK(search({1, 0}).size() == 5);
    CHECK(b.market()->page == 0);
    CHECK(b.market()->total == 5);
    // Nonsense is refused.
    CHECK_FALSE(h.act(b, net::ActionKind::MarketSearch, {bid, 0, 3}, {""}).ok);
    CHECK_FALSE(h.act(b, net::ActionKind::MarketSearch, {bid, 0, 0, 0}, {""}).ok); // slot 0 is "none"
    CHECK_FALSE(h.act(b, net::ActionKind::MarketSearch, {bid, 0, 0, -1, 0, 0, -5}, {""}).ok);

    // Recent prices: none yet for hide; after a sale, its price and count, newest first.
    const int bHide = bagSlot(b.inventory(), "hide");
    REQUIRE(bHide >= 0);
    CHECK_FALSE(h.act(b, net::ActionKind::MarketPrices, {bid, 35}).ok); // an empty slot
    REQUIRE(h.act(b, net::ActionKind::MarketPrices, {bid, bHide}).ok);
    CHECK(b.market()->historyName == "Hide");
    CHECK(b.market()->history.empty());
    i32 hideId = 0;
    for (const auto& [id, n] : names)
        if (n == "hide") hideId = static_cast<i32>(id);
    REQUIRE(h.act(b, net::ActionKind::MarketBuy, {bid, hideId, 40}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.market() && b.market()->history.size() == 1; }));
    CHECK(b.market()->history[0].price == 40);
    CHECK(b.market()->history[0].count == 4);
    CHECK(b.market()->history[0].secondsAgo < 60);
    CHECK(b.market()->historyName == "Hide");
}

TEST_CASE("economy: Bazaar stalls' store, terms and messages (Stage 13 milestone 7, schema v16)")
{
    // The store: stalls round trip; a re-rent replaces the row; erased ones go.
    {
        persist::Database db;
        REQUIRE(db.open(":memory:"));
        REQUIRE(persist::store::migrate(db));
        CHECK(db.userVersion() >= 16); // v16 brought the stalls
        persist::MarketChanges ch;
        ch.stalls.push_back({false, {"stall@1,2,3", "Ashford", 1, "alice", "Alice", 1000, 1000 + 86400}});
        ch.stalls.push_back({false, {"stall@9,2,3", "Ashford", 2, "bob", "Bob", 1100, 1100 + 3 * 86400}});
        REQUIRE(persist::store::saveCharacters(db, {}, {}, {}, {}, ch));
        auto st = persist::store::loadStalls(db);
        REQUIRE(st.size() == 2);
        CHECK(st[0].place == "stall@1,2,3");
        CHECK(st[0].town == "Ashford");
        CHECK(st[0].number == 1);
        CHECK(st[0].renterName == "Alice");
        CHECK(st[1].paidUntil == 1100 + 3 * 86400);
        persist::MarketChanges ch2;
        ch2.stalls.push_back({true, st[0]});
        ch2.stalls.push_back({false, {"stall@9,2,3", "Ashford", 2, "carol", "Carol", 2000, 2000 + 86400}});
        REQUIRE(persist::store::saveCharacters(db, {}, {}, {}, {}, ch2));
        st = persist::store::loadStalls(db);
        REQUIRE(st.size() == 1);
        CHECK(st[0].renter == "carol");
    }
    // game.json terms: the defaults, and refusals.
    {
        const auto c = parseGameConfig(R"({ "market": { "stall_rent": 25, "stall_max_days": 5, "stall_slots": 8, "stall_cut": 0.03 } })");
        REQUIRE(c);
        CHECK(c->market.stallRent == 25);
        CHECK(c->market.stallMaxDays == 5);
        CHECK(c->market.stallSlots == 8);
        CHECK(c->market.stallCut == doctest::Approx(0.03));
        CHECK(parseGameConfig("{}")->market.stallRent == 40);
        for (const char* bad : {R"({ "market": { "stall_rent": -1 } })", R"({ "market": { "stall_max_days": 0 } })", R"({ "market": { "stall_slots": 25 } })",
                 R"({ "market": { "stall_cut": 0.6 } })"})
        {
            std::string err;
            CHECK_FALSE(parseGameConfig(bad, &err));
            CHECK(err.find("game.json: market.stall_") == 0);
        }
    }
    // The flags: a Steward or stall merchant sells and buys nothing, and is nothing else.
    {
        ItemDatabase bad;
        std::vector<std::string> errors;
        bad.parse(R"({ "vendors": [ { "id": "a", "name": "A", "creature": "x", "bazaar": true, "stall": true },
                                     { "id": "b", "name": "B", "creature": "x", "stall": true, "buys": ["gear"] },
                                     { "id": "c", "name": "C", "creature": "x", "bazaar": true } ] })",
            "t.json", errors);
        CHECK(errors.size() == 2);
        REQUIRE(bad.vendor("c"));
        CHECK(bad.vendor("c")->bazaar);
        REQUIRE(db().vendor("bazaar_steward"));
        CHECK(db().vendor("bazaar_steward")->bazaar);
        REQUIRE(db().vendor("stall_merchant"));
        CHECK(db().vendor("stall_merchant")->stall);
    }
    // BazaarState round trips; garbage is refused.
    net::BazaarState m;
    m.npc = 7;
    m.kind = 0;
    m.town = "Ashford";
    m.rentPerDay = 40;
    m.maxDays = 7;
    m.slots = 12;
    m.cut = 0.02f;
    m.stalls = {{1, "Alice", 3600, 2, true}, {2, "", 0, 0, false}};
    m.focus = 1;
    m.goods = {{5, ItemStack{"hide", "", 4}, 100}};
    m.yourStall = "Stall 1, Ashford";
    m.yourSecondsLeft = 3600;
    const auto back = net::decodeBazaarState(net::encode(m));
    REQUIRE(back);
    CHECK(back->town == "Ashford");
    REQUIRE(back->stalls.size() == 2);
    CHECK(back->stalls[0].renter == "Alice");
    CHECK(back->stalls[0].mine);
    CHECK(back->stalls[1].renter.empty());
    REQUIRE(back->goods.size() == 1);
    CHECK(std::get<ItemStack>(back->goods[0].item) == ItemStack{"hide", "", 4});
    CHECK(back->yourStall == "Stall 1, Ashford");
    CHECK(back->cut == doctest::Approx(0.02f));
    m.focus = 0; // goods with no stall they belong to
    CHECK_FALSE(net::decodeBazaarState(net::encode(m)));
    m.focus = 1;
    m.kind = 2;
    CHECK_FALSE(net::decodeBazaarState(net::encode(m)));
    m.kind = 1;
    m.stalls[1].number = 0;
    CHECK_FALSE(net::decodeBazaarState(net::encode(m)));
}

TEST_CASE("economy: renting a Bazaar stall, stocking it and buying there (Stage 13 milestone 7, ENet)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_bazaar";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Harness h(27338, "{}", dir);
    auto& a = h.addBot("Stallholder", {100.5f, 2.5f});
    auto& b = h.addBot("Passerby", {101.5f, 2.5f});
    REQUIRE(h.connectAll());
    const net::NetId steward = h.server->debugSpawnVendor("bazaar_steward", {100.5f, 4.5f});
    REQUIRE(steward);
    const std::string stall1 = h.server->debugAddStall("Testford", {101.5f, 5.5f});
    const std::string stall2 = h.server->debugAddStall("Testford", {99.5f, 5.5f});
    h.settle(1.0);
    const i32 sid = static_cast<i32>(steward);

    // Talking to the Steward: the town's two stalls, both free, and the terms.
    REQUIRE(h.act(a, net::ActionKind::VendorOpen, {sid}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.bazaar() && a.bazaar()->npc == steward; }));
    CHECK(a.bazaar()->kind == 0);
    CHECK(a.bazaar()->town == "Testford");
    REQUIRE(a.bazaar()->stalls.size() == 2);
    CHECK(a.bazaar()->stalls[0].renter.empty());
    CHECK(a.bazaar()->rentPerDay == 40);
    CHECK(a.bazaar()->maxDays == 7);
    CHECK(a.bazaar()->slots == 12);
    CHECK(a.bazaar()->yourStall.empty());

    // Refusals: no gold, no such stall, too long.
    REQUIRE(a.gold() == 0);
    CHECK(h.act(a, net::ActionKind::StallRent, {sid, 1, 2}).message == "The rent is 80 gold");
    CHECK_FALSE(h.act(a, net::ActionKind::StallRent, {sid, 3, 2}).ok);
    CHECK_FALSE(h.act(a, net::ActionKind::StallRent, {sid, 1, 8}).ok);
    CHECK_FALSE(h.act(a, net::ActionKind::StallStock, {sid, bagSlot(a.inventory(), "hide"), 0, 10}).ok); // no stall

    // Rent stall 1 for 2 days: 80 gold; its merchant arrives.
    h.server->debugGiveGold(a.entityId(), 500);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() == 500; }));
    const auto rented = h.act(a, net::ActionKind::StallRent, {sid, 1, 2});
    REQUIRE_MESSAGE(rented.ok, rented.message);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() == 420 && a.bazaar()->stalls[0].mine; }));
    CHECK(a.bazaar()->stalls[0].renter == "Stallholder");
    CHECK(a.bazaar()->stalls[0].secondsLeft > 2 * 86400 - 60);
    CHECK(a.bazaar()->yourStall == "Stall 1, Testford");
    REQUIRE(h.server->stalls().size() == 1);
    CHECK(h.server->stalls().begin()->first == stall1);
    const net::NetId merchant = h.server->stallMerchant(stall1);
    REQUIRE(merchant);
    CHECK_FALSE(h.server->stallMerchant(stall2));
    CHECK(h.act(a, net::ActionKind::StallRent, {sid, 2, 1}).message == "You already rent Stall 1, Testford");

    // Renewing: up to 7 days ahead.
    REQUIRE(h.act(a, net::ActionKind::StallRenew, {sid, 5}).ok);
    CHECK(a.gold() == 220);
    CHECK(h.act(a, net::ActionKind::StallRenew, {sid, 1}).message == "Rent is paid at most 7 days ahead");

    // Stocking from the Steward: 4 hides for 100, 10 coal for 30.
    const u32 aHides = a.inventory().count("hide"), aCoal = a.inventory().count("coal");
    REQUIRE(h.act(a, net::ActionKind::StallStock, {sid, bagSlot(a.inventory(), "hide"), 4, 100}).ok);
    REQUIRE(h.act(a, net::ActionKind::StallStock, {sid, bagSlot(a.inventory(), "coal"), 10, 30}).ok);
    CHECK_FALSE(h.act(a, net::ActionKind::StallStock, {sid, bagSlot(a.inventory(), "coal"), 1, 0}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.bazaar()->goods.size() == 2 && a.inventory().count("hide") == aHides - 4 && a.inventory().count("coal") == aCoal - 10; }));
    CHECK(a.bazaar()->focus == 1);
    i32 hideId = 0, coalId = 0;
    for (const auto& g : a.bazaar()->goods)
        (std::get<ItemStack>(g.item).item == "hide" ? hideId : coalId) = static_cast<i32>(g.id);
    // Stall goods last while the rent is paid: the market's sweep leaves them, and Brokers don't list them.
    h.server->ageMarket(0);
    CHECK(h.server->listings().size() == 2);

    // Someone else at the stall: its one stall and goods; buying takes the price, the seller gets
    // it less 2% by mail from The Bazaar.
    const i32 mid = static_cast<i32>(merchant);
    REQUIRE(h.act(b, net::ActionKind::VendorOpen, {mid}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.bazaar() && b.bazaar()->npc == merchant; }));
    CHECK(b.bazaar()->kind == 1);
    REQUIRE(b.bazaar()->stalls.size() == 1);
    CHECK(b.bazaar()->stalls[0].number == 1);
    CHECK(b.bazaar()->stalls[0].renter == "Stallholder");
    CHECK_FALSE(b.bazaar()->stalls[0].mine);
    CHECK(b.bazaar()->goods.size() == 2);
    CHECK_FALSE(h.act(b, net::ActionKind::StallBuy, {mid, hideId, 100}).ok); // no gold
    CHECK_FALSE(h.act(b, net::ActionKind::StallStock, {mid, bagSlot(b.inventory(), "hide"), 1, 5}).ok); // not theirs
    CHECK_FALSE(h.act(b, net::ActionKind::StallRent, {mid, 2, 1}).ok); // rent at the Steward
    h.server->debugGiveGold(b.entityId(), 200);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.gold() == 200; }));
    CHECK_FALSE(h.act(b, net::ActionKind::StallBuy, {mid, hideId, 90}).ok);
    const u32 bHides = b.inventory().count("hide");
    const auto bought = h.act(b, net::ActionKind::StallBuy, {mid, hideId, 100});
    REQUIRE_MESSAGE(bought.ok, bought.message);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.gold() == 100 && b.inventory().count("hide") == bHides + 4 && letter(a, "Sold: Hide x4") == 98u; }));
    CHECK(h.server->recentSales("hide").size() == 1);
    CHECK(h.server->recentSales("hide")[0].channel == 1);
    CHECK_FALSE(h.act(b, net::ActionKind::StallBuy, {mid, hideId, 100}).ok); // already sold

    // The renter at their own stall: can't buy their own; takes the coal back.
    REQUIRE(h.act(a, net::ActionKind::VendorOpen, {mid}).ok);
    CHECK_FALSE(h.act(a, net::ActionKind::StallBuy, {mid, coalId, 30}).ok);
    CHECK_FALSE(h.act(b, net::ActionKind::StallTake, {mid, coalId}).ok);
    REQUIRE(h.act(a, net::ActionKind::StallTake, {mid, coalId}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.inventory().count("coal") == aCoal; }));
    CHECK(h.server->listings().empty());

    // The rent runs out: the goods come back by mail, the merchant leaves, the window closes.
    REQUIRE(h.act(a, net::ActionKind::StallStock, {mid, bagSlot(a.inventory(), "coal"), 5, 20}).ok);
    REQUIRE(h.act(b, net::ActionKind::VendorOpen, {mid}).ok);
    h.server->ageStalls(8 * 86400);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return h.server->stalls().empty() && letter(a, "Closed: Stall 1, Testford").has_value() && b.bazaar() && b.bazaar()->npc == 0; }));
    CHECK_FALSE(h.server->stallMerchant(stall1));
    CHECK(h.server->listings().empty());
    bool coalBack = false;
    for (const auto& l : a.mail().letters)
        if (l.subject.rfind("Closed: Stall 1", 0) == 0)
            for (const auto& c : l.items)
                if (const auto* st = std::get_if<ItemStack>(&c); st && st->item == "coal" && st->count == 5) coalBack = true;
    CHECK(coalBack);

    // Giving one up: free again at once, no refund.
    REQUIRE(h.act(a, net::ActionKind::VendorOpen, {sid}).ok);
    REQUIRE(h.act(a, net::ActionKind::StallRent, {sid, 2, 1}).ok);
    REQUIRE(h.server->stallMerchant(stall2));
    const u64 gold = a.gold();
    REQUIRE(h.act(a, net::ActionKind::StallGiveUp, {sid}).ok);
    CHECK(h.server->stalls().empty());
    CHECK(a.gold() == gold);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.bazaar() && a.bazaar()->yourStall.empty() && a.bazaar()->stalls[1].renter.empty(); }));

    // Walking away closes the window.
    h.server->debugTeleport(a.entityId(), {120.5f, 3.0f, 2.5f});
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.bazaar() && a.bazaar()->npc == 0; }));
}

TEST_CASE("economy: StallShow and stall goods in the market's rows (Stage 13 milestone 8)")
{
    net::StallShow m;
    m.stalls.push_back({{101, 4, 5}, "Alice", {ItemStack{"hide", "", 4}, kIronSword}});
    m.stalls.push_back({{-99, 4, -5}, "Bob", {}});
    const auto back = net::decodeStallShow(net::encode(m));
    REQUIRE(back);
    REQUIRE(back->stalls.size() == 2);
    CHECK(back->stalls[0].anchor == glm::ivec3(101, 4, 5));
    CHECK(back->stalls[0].renter == "Alice");
    REQUIRE(back->stalls[0].goods.size() == 2);
    CHECK(std::get<ItemStack>(back->stalls[0].goods[0]) == ItemStack{"hide", "", 4});
    CHECK(std::holds_alternative<GearInstance>(back->stalls[0].goods[1]));
    CHECK(back->stalls[1].anchor == glm::ivec3(-99, 4, -5));
    CHECK(back->stalls[1].goods.empty());
    CHECK(net::decodeStallShow(net::encode(net::StallShow{})));
    m.stalls[1].renter.clear(); // a stall with nobody renting it is never sent
    CHECK_FALSE(net::decodeStallShow(net::encode(m)));

    // A market row says where a stall's goods are sold.
    net::MarketState s;
    s.broker = 3;
    s.view = 1;
    s.total = 2;
    s.rows = {{1, ItemStack{"hide", "", 4}, 100, "Alice", 3600, false, "Stall 1, Ashford"}, {2, ItemStack{"coal", "", 1}, 5, "Bob", 60, true, ""}};
    const auto sb = net::decodeMarketState(net::encode(s));
    REQUIRE(sb);
    REQUIRE(sb->rows.size() == 2);
    CHECK(sb->rows[0].where == "Stall 1, Ashford");
    CHECK(sb->rows[1].where.empty());
}

TEST_CASE("economy: stalls in the world and in Broker search (Stage 13 milestone 8, ENet)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_stall_show";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Harness h(27340, kBrokerJson, dir);
    auto& a = h.addBot("Stallkeeper", {120.5f, 2.5f});
    auto& b = h.addBot("Shopper", {121.5f, 2.5f});
    REQUIRE(h.connectAll());
    const net::NetId steward = h.server->debugSpawnVendor("bazaar_steward", {120.5f, 4.5f});
    const net::NetId broker = h.server->debugSpawnVendor("test_broker", {121.5f, 0.5f});
    REQUIRE(steward);
    REQUIRE(broker);
    const std::string place = h.server->debugAddStall("Testmarket", {121.5f, 5.5f});
    glm::ivec3 anchor{0};
    REQUIRE(std::sscanf(place.c_str(), "stall@%d,%d,%d", &anchor.x, &anchor.y, &anchor.z) == 3);
    h.settle(1.0);
    const i32 sid = static_cast<i32>(steward), bid = static_cast<i32>(broker);

    // Nothing rented: nothing to show.
    h.settle(1.5);
    CHECK((!b.stallShow() || b.stallShow()->stalls.empty()));

    // Rented and stocked: everyone near sees the renter's name and the goods, in stocking order.
    h.server->debugGiveGold(a.entityId(), 500);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() == 500; }));
    REQUIRE(h.act(a, net::ActionKind::VendorOpen, {sid}).ok);
    REQUIRE(h.act(a, net::ActionKind::StallRent, {sid, 1, 1}).ok);
    REQUIRE(h.act(a, net::ActionKind::StallStock, {sid, bagSlot(a.inventory(), "hide"), 4, 100}).ok);
    REQUIRE(h.act(a, net::ActionKind::StallStock, {sid, bagSlot(a.inventory(), "coal"), 10, 30}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.stallShow() && b.stallShow()->stalls.size() == 1 && b.stallShow()->stalls[0].goods.size() == 2; }));
    const auto& shown = b.stallShow()->stalls[0];
    CHECK(shown.anchor == anchor);
    CHECK(shown.renter == "Stallkeeper");
    CHECK(std::get<ItemStack>(shown.goods[0]) == ItemStack{"hide", "", 4});
    CHECK(std::get<ItemStack>(shown.goods[1]) == ItemStack{"coal", "", 10});
    REQUIRE(a.stallShow());
    CHECK(a.stallShow()->stalls.size() == 1);

    // At a Broker: the stall's goods are found, marked with the stall, and bought there.
    REQUIRE(h.act(b, net::ActionKind::MarketSearch, {bid, 0}, {"hide"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.market() && b.market()->view == 1 && b.market()->rows.size() == 1; }));
    const auto row = b.market()->rows[0];
    CHECK(row.where == "Stall 1, Testmarket");
    CHECK(row.seller == "Stallkeeper");
    CHECK(row.price == 100);
    CHECK(row.secondsLeft > 86400 - 60); // while the rent is paid
    h.server->debugGiveGold(b.entityId(), 300);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.gold() == 300; }));
    CHECK(h.act(b, net::ActionKind::MarketBuy, {bid, static_cast<i32>(row.id), 100}).message == "Buy it at Stall 1, Testmarket");
    CHECK(b.gold() == 300);
    // Not among the seller's Broker listings, and not counted against their limit.
    REQUIRE(h.act(a, net::ActionKind::MarketOpen, {bid}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.market() && a.market()->broker == broker && a.market()->view == 0; }));
    CHECK(a.market()->rows.empty());
    CHECK(a.market()->yours == 0);

    // Bought at the stall: the counter shows what is left.
    const i32 mid = static_cast<i32>(h.server->stallMerchant(place));
    REQUIRE(mid);
    REQUIRE(h.act(b, net::ActionKind::VendorOpen, {mid}).ok);
    REQUIRE(h.act(b, net::ActionKind::StallBuy, {mid, static_cast<i32>(row.id), 100}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.stallShow()->stalls.size() == 1 && b.stallShow()->stalls[0].goods.size() == 1; }));
    CHECK(std::get<ItemStack>(b.stallShow()->stalls[0].goods[0]).item == "coal");

    // Walking away: the stall is no longer sent; coming back, it is again.
    h.server->debugTeleport(b.entityId(), {400.5f, 3.0f, 2.5f});
    REQUIRE(h.pumpUntil(4.0, [&]
    { return b.stallShow()->stalls.empty(); }));
    h.server->debugTeleport(b.entityId(), {121.5f, 3.0f, 2.5f});
    REQUIRE(h.pumpUntil(4.0, [&]
    { return b.stallShow()->stalls.size() == 1; }));

    // Given up: the stall reads "For Rent" again (it is no longer sent).
    REQUIRE(h.act(a, net::ActionKind::VendorOpen, {sid}).ok);
    REQUIRE(h.act(a, net::ActionKind::StallGiveUp, {sid}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.stallShow()->stalls.empty() && b.stallShow()->stalls.empty(); }));
}

TEST_CASE("economy: the Consigner's terms, flag and message (Stage 13 milestone 9)")
{
    const auto c = parseGameConfig(R"({ "market": { "consign_cut": 0.1, "consign_days": 3, "consign_max": 4 } })");
    REQUIRE(c);
    CHECK(c->market.consignCut == doctest::Approx(0.1));
    CHECK(c->market.consignDays == 3);
    CHECK(c->market.consignMax == 4);
    const auto d = parseGameConfig("{}");
    CHECK(d->market.consignCut == doctest::Approx(0.15));
    CHECK(d->market.consignDays == 7);
    CHECK(d->market.consignMax == 10);
    for (const char* bad : {R"({ "market": { "consign_cut": 0.6 } })", R"({ "market": { "consign_days": 0 } })", R"({ "market": { "consign_max": 51 } })"})
    {
        std::string err;
        CHECK_FALSE(parseGameConfig(bad, &err));
        CHECK(err.find("game.json: market.consign_") == 0);
    }
    {
        ItemDatabase bad;
        std::vector<std::string> errors;
        bad.parse(R"({ "vendors": [ { "id": "a", "name": "A", "creature": "x", "consign": true, "stall": true },
                                     { "id": "b", "name": "B", "creature": "x", "consign": true, "buys": ["gear"] },
                                     { "id": "c", "name": "C", "creature": "x", "consign": true } ] })",
            "t.json", errors);
        CHECK(errors.size() == 2);
        REQUIRE(bad.vendor("c"));
        CHECK(bad.vendor("c")->consign);
        REQUIRE(db().vendor("consigner"));
        CHECK(db().vendor("consigner")->consign);
    }
    net::ConsignState m;
    m.npc = 4;
    m.town = "Ashford";
    m.cut = 0.15f;
    m.days = 7;
    m.maxItems = 10;
    m.page = 0;
    m.total = 3;
    m.rows = {{1, ItemStack{"coal", "", 10}, 30, "Alice", 3600, false, ""}, {2, kIronSword, 300, "Bob", 7200, true, ""}};
    m.mine = {m.rows[1]};
    const auto back = net::decodeConsignState(net::encode(m));
    REQUIRE(back);
    CHECK(back->town == "Ashford");
    CHECK(back->cut == doctest::Approx(0.15f));
    CHECK(back->days == 7);
    CHECK(back->maxItems == 10);
    CHECK(back->total == 3);
    REQUIRE(back->rows.size() == 2);
    CHECK(back->rows[1].item == SlotContent{kIronSword});
    REQUIRE(back->mine.size() == 1);
    CHECK(back->mine[0].mine);
    CHECK(net::decodeConsignState(net::encode(net::ConsignState{}))); // closed
    m.total = 1; // fewer than the rows sent
    CHECK_FALSE(net::decodeConsignState(net::encode(m)));
}

TEST_CASE("economy: leaving goods with a Consigner and buying there (Stage 13 milestone 9, ENet)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_consign";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Harness h(27341, kBrokerJson, dir);
    auto& a = h.addBot("Consignor", {140.5f, 2.5f});
    auto& b = h.addBot("Customer", {141.5f, 2.5f});
    REQUIRE(h.connectAll());
    const net::NetId consigner = h.server->debugSpawnVendor("consigner", {140.5f, 4.5f});
    const net::NetId broker = h.server->debugSpawnVendor("test_broker", {141.5f, 0.5f});
    const net::NetId far = h.server->debugSpawnVendor("consigner", {220.5f, 4.5f});
    REQUIRE(consigner);
    REQUIRE(broker);
    REQUIRE(far);
    const i32 cid = static_cast<i32>(consigner), bid = static_cast<i32>(broker);
    h.settle(1.0);

    // A Consigner with no Bazaar near has nowhere to sell.
    CHECK(h.act(a, net::ActionKind::VendorOpen, {cid}).message == "This Consigner has no Bazaar to sell at");
    h.server->debugAddStall("Consignton", {142.5f, 6.5f});
    h.server->debugAddStall("Farmarket", {222.5f, 6.5f});

    // Its window: the terms, nothing for sale yet.
    REQUIRE(h.act(a, net::ActionKind::VendorOpen, {cid}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.consign() && a.consign()->npc == consigner; }));
    CHECK(a.consign()->town == "Consignton");
    CHECK(a.consign()->cut == doctest::Approx(0.15f));
    CHECK(a.consign()->days == 7);
    CHECK(a.consign()->maxItems == 10);
    CHECK(a.consign()->rows.empty());

    // Leaving goods: nothing up front. 4 hides for 100, 10 coal for 30; refusals.
    REQUIRE(a.gold() == 0);
    const u32 aHides = a.inventory().count("hide"), aCoal = a.inventory().count("coal");
    CHECK_FALSE(h.act(a, net::ActionKind::ConsignLeave, {cid, bagSlot(a.inventory(), "hide"), 4, 0}).ok);
    CHECK_FALSE(h.act(a, net::ActionKind::ConsignLeave, {cid, 35, 1, 10}).ok); // an empty slot
    CHECK_FALSE(h.act(a, net::ActionKind::ConsignLeave, {cid, bagSlot(a.inventory(), "hide"), 99, 10}).ok);
    REQUIRE(h.act(a, net::ActionKind::ConsignLeave, {cid, bagSlot(a.inventory(), "hide"), 4, 100}).ok);
    REQUIRE(h.act(a, net::ActionKind::ConsignLeave, {cid, bagSlot(a.inventory(), "coal"), 10, 30}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.consign()->mine.size() == 2 && a.inventory().count("hide") == aHides - 4 && a.inventory().count("coal") == aCoal - 10; }));
    CHECK(a.gold() == 0);
    REQUIRE(a.consign()->rows.size() == 2);
    CHECK(std::get<ItemStack>(a.consign()->rows[0].item).item == "coal"); // cheapest each first
    CHECK(a.consign()->rows[0].secondsLeft > 7 * 86400 - 60);
    CHECK(a.consign()->rows[0].mine);
    i32 hideId = 0, coalId = 0;
    for (const auto& r : a.consign()->rows) (std::get<ItemStack>(r.item).item == "hide" ? hideId : coalId) = static_cast<i32>(r.id);

    // At most 10 things each in a town: 8 more single coal, then no more.
    for (int i = 0; i < 8; ++i) REQUIRE(h.act(a, net::ActionKind::ConsignLeave, {cid, bagSlot(a.inventory(), "coal"), 1, 5}).ok);
    CHECK(h.act(a, net::ActionKind::ConsignLeave, {cid, bagSlot(a.inventory(), "coal"), 1, 5}).message == "You have left 10 things here, the most allowed");
    // Not a Broker listing: it isn't counted there, nor cancelled there.
    REQUIRE(h.act(a, net::ActionKind::MarketOpen, {bid}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.market() && a.market()->view == 0; }));
    CHECK(a.market()->rows.empty());
    CHECK(a.market()->yours == 0);
    CHECK(h.act(a, net::ActionKind::MarketCancel, {bid, hideId}).message == "Take it back from the Consigner in Consignton");

    // At a Broker, others find it, marked with the Consigner, to buy there.
    REQUIRE(h.act(b, net::ActionKind::MarketSearch, {bid, 0}, {"hide"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.market() && b.market()->view == 1 && b.market()->rows.size() == 1; }));
    CHECK(b.market()->rows[0].where == "the Consigner, Consignton");
    h.server->debugGiveGold(b.entityId(), 300);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.gold() == 300; }));
    CHECK(h.act(b, net::ActionKind::MarketBuy, {bid, hideId, 100}).message == "Buy it from the Consigner in Consignton");

    // Buying at the Consigner: the price, and the seller gets it less 15% by mail from The Consigner.
    REQUIRE(h.act(b, net::ActionKind::VendorOpen, {cid}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.consign() && b.consign()->total == 10; }));
    CHECK(b.consign()->mine.empty());
    CHECK_FALSE(h.act(b, net::ActionKind::ConsignBuy, {cid, hideId, 90}).ok); // not the price seen
    CHECK_FALSE(h.act(a, net::ActionKind::ConsignBuy, {cid, hideId, 100}).ok); // your own
    CHECK_FALSE(h.act(b, net::ActionKind::ConsignTake, {cid, hideId}).ok);     // not theirs
    const u32 bHides = b.inventory().count("hide");
    const auto bought = h.act(b, net::ActionKind::ConsignBuy, {cid, hideId, 100});
    REQUIRE_MESSAGE(bought.ok, bought.message);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.gold() == 200 && b.inventory().count("hide") == bHides + 4 && letter(a, "Sold: Hide x4") == 85u; }));
    CHECK(h.server->recentSales("hide").size() == 1);
    CHECK(h.server->recentSales("hide")[0].channel == 2);
    CHECK(h.act(b, net::ActionKind::ConsignBuy, {cid, hideId, 100}).message == "Already sold");
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.consign() && a.consign()->total == 9; })); // every open window sees it go

    // Another town's Consigner neither sells nor returns these goods.
    h.server->debugTeleport(a.entityId(), {220.5f, 3.0f, 2.5f});
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.consign() && a.consign()->npc == 0; })); // walking away closed the window
    const auto farOpen = h.act(a, net::ActionKind::VendorOpen, {static_cast<i32>(far)});
    REQUIRE_MESSAGE(farOpen.ok, farOpen.message);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.consign() && a.consign()->town == "Farmarket"; }));
    CHECK(a.consign()->rows.empty());
    CHECK(a.consign()->mine.empty());
    CHECK(h.act(a, net::ActionKind::ConsignTake, {static_cast<i32>(far), coalId}).message == "That's with the Consigner in Consignton");
    h.server->debugTeleport(a.entityId(), {140.5f, 3.0f, 2.5f});
    h.settle(0.5);

    // Taking one back.
    REQUIRE(h.act(a, net::ActionKind::VendorOpen, {cid}).ok);
    const u32 coalNow = a.inventory().count("coal");
    REQUIRE(h.act(a, net::ActionKind::ConsignTake, {cid, coalId}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.inventory().count("coal") == coalNow + 10 && a.consign()->mine.size() == 8; }));

    // Unsold after 7 days: the rest come back by mail from The Consigner.
    h.server->ageMarket(8 * 86400);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return h.server->listings().empty() && letter(a, "Unsold: Coal").has_value() && a.consign()->total == 0; }));
    int unsold = 0;
    for (const auto& l : a.mail().letters)
        if (l.subject.rfind("Unsold: ", 0) == 0) unsold += static_cast<int>(l.items.size());
    CHECK(unsold == 8);
}

TEST_CASE("economy: the NPC market's basket, terms and reference price (Stage 13 milestone 10)")
{
    // The reference price: value x start with no sales; then the median of the newest sales,
    // within low..high x value.
    const std::vector<double> none;
    CHECK(referencePrice(10, none, 1.5, 0.5, 3.0, 20) == doctest::Approx(15.0));
    const std::vector<double> odd{8.0, 30.0, 12.0};
    CHECK(referencePrice(10, odd, 1.5, 0.5, 3.0, 20) == doctest::Approx(12.0));
    const std::vector<double> even{8.0, 12.0, 14.0, 20.0};
    CHECK(referencePrice(10, even, 1.5, 0.5, 3.0, 20) == doctest::Approx(13.0));
    const std::vector<double> cheap{1.0, 1.0, 2.0};
    CHECK(referencePrice(10, cheap, 1.5, 0.5, 3.0, 20) == doctest::Approx(5.0)); // at least 0.5x
    const std::vector<double> dear{100.0, 90.0};
    CHECK(referencePrice(10, dear, 1.5, 0.5, 3.0, 20) == doctest::Approx(30.0)); // at most 3x
    const std::vector<double> window{50.0, 50.0, 50.0, 9.0, 11.0}; // only the newest 2 count
    CHECK(referencePrice(10, window, 1.5, 0.5, 3.0, 2) == doctest::Approx(10.0));
    CHECK(referencePrice(0, none, 1.5, 0.5, 3.0, 20) == doctest::Approx(1.0)); // never below 1 gold

    // The basket.
    const auto ok = parseNpcMarket(R"({ "basket": [ { "item": "coal", "lot": 20, "daily_volume": 200 },
                                                     { "item": "hilt", "variant": "oak", "daily_volume": 6 } ] })",
        db());
    REQUIRE(ok);
    REQUIRE(ok->basket.size() == 2);
    CHECK(ok->basket[1].lot == 1);
    CHECK(ok->find("hilt:oak"));
    CHECK_FALSE(ok->find("hilt"));
    for (const char* bad : {R"({ "basket": [ { "item": "no_such", "daily_volume": 5 } ] })", R"({ "basket": [ { "item": "coal" } ] })",
             R"({ "basket": [ { "item": "coal", "lot": 30, "daily_volume": 20 } ] })", R"({ "basket": [ { "item": "hilt", "daily_volume": 5 } ] })",
             R"({ "basket": [ { "item": "coal", "daily_volume": 5 }, { "item": "coal", "daily_volume": 5 } ] })", R"({ "items": [] })"})
    {
        std::string err;
        CHECK_FALSE(parseNpcMarket(bad, db(), &err));
        CHECK(err.find("npc_market.json: ") == 0);
    }

    // game.json terms.
    const auto c = parseGameConfig(R"({ "market": { "npc": { "enabled": false, "interval": 60, "daily_gold": 100, "seller": "Guild", "buy_max": 0.5 } } })");
    REQUIRE(c);
    CHECK_FALSE(c->market.npc.enabled);
    CHECK(c->market.npc.interval == 60);
    CHECK(c->market.npc.dailyGold == 100);
    CHECK(c->market.npc.seller == "Guild");
    const auto d = parseGameConfig("{}");
    CHECK(d->market.npc.enabled);
    CHECK(d->market.npc.interval == 600);
    CHECK(d->market.npc.dailyGold == 5000);
    CHECK(d->market.npc.sellMin == doctest::Approx(0.9));
    CHECK(d->market.npc.buyMax == doctest::Approx(0.8));
    for (const char* bad : {R"({ "market": { "npc": { "interval": 5 } } })", R"({ "market": { "npc": { "buy_max": 0.95 } } })",
             R"({ "market": { "npc": { "sell_min": 1.5, "sell_max": 1.2 } } })", R"({ "market": { "npc": { "ref_start": 4 } } })",
             R"({ "market": { "npc": { "seller": "" } } })", R"({ "market": { "npc": 3 } })"})
    {
        std::string err;
        CHECK_FALSE(parseGameConfig(bad, &err));
        CHECK(err.find("game.json: market.npc") == 0);
    }
}

TEST_CASE("economy: the Merchant Guild posts and buys within its limits (Stage 13 milestone 10, ENet)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_npc_market";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Harness h(27342, kBrokerJson, dir);
    auto& a = h.addBot("Trader", {160.5f, 2.5f});
    auto& b = h.addBot("Shopper", {161.5f, 2.5f});
    REQUIRE(h.connectAll());
    const net::NetId broker = h.server->debugSpawnVendor("test_broker", {160.5f, 4.5f});
    REQUIRE(broker);
    const i32 bid = static_cast<i32>(broker);
    h.settle(1.0);
    const auto& basket = h.content->npcMarket.basket;
    REQUIRE(basket.size() >= 3);
    using GS = sim::GameServer;
    auto npcListings = [&](const std::string& key)
    {
        int n = 0;
        for (const auto& [_, l] : h.server->listings())
            if (l.seller == GS::kNpcSeller && (key.empty() || std::get<ItemStack>(l.item).item + (std::get<ItemStack>(l.item).variant.empty() ? "" : ":" + std::get<ItemStack>(l.item).variant) == key)) ++n;
        return n;
    };
    // Nothing before the first interval.
    CHECK(npcListings("") == 0);

    // A run posts a lot of everything in the basket, at 0.9..1.3x the reference price, for 3 days.
    const i64 before = static_cast<i64>(std::time(nullptr));
    const auto first = h.server->runNpcMarket();
    CHECK(first.posted == static_cast<int>(basket.size()));
    CHECK(first.bought == 0);
    for (const auto& [_, l] : h.server->listings())
    {
        const auto& st = std::get<ItemStack>(l.item);
        const NpcBasketItem* bi = h.content->npcMarket.find(st.variant.empty() ? st.item : st.item + ":" + st.variant);
        REQUIRE(bi);
        CAPTURE(bi->key());
        CHECK(l.sellerName == "Merchant Guild");
        CHECK(st.count == bi->lot);
        const double ref = h.server->referencePrice(bi->key());
        CHECK(ref == doctest::Approx(h.content->items.valueOf(bi->item, bi->variant) * 1.5));
        CHECK(static_cast<double>(l.price) >= std::floor(ref * bi->lot * 0.9));
        CHECK(static_cast<double>(l.price) <= std::ceil(ref * bi->lot * 1.3));
        CHECK(l.expires - before >= 3 * 86400 - 5);
        CHECK(l.expires - before <= 3 * 86400 + 60);
    }
    // At most 3 lots of an item at once.
    h.server->runNpcMarket();
    h.server->runNpcMarket();
    CHECK(h.server->runNpcMarket().posted == 0);
    CHECK(npcListings("coal") == 3);

    // Players see them at a Broker, and buy them: the gold leaves the economy, and the sale counts.
    REQUIRE(h.act(b, net::ActionKind::MarketSearch, {bid, 0}, {"coal"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.market() && b.market()->view == 1 && b.market()->rows.size() == 3; }));
    const auto row = b.market()->rows[0];
    CHECK(row.seller == "Merchant Guild");
    h.server->debugGiveGold(b.entityId(), 2000);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.gold() == 2000; }));
    REQUIRE(h.act(b, net::ActionKind::MarketBuy, {bid, static_cast<i32>(row.id), static_cast<i32>(row.price)}).ok);
    CHECK(b.gold() == 2000 - row.price);
    CHECK(h.server->recentSales("coal").size() == 1);
    CHECK(npcListings("coal") == 2);

    // It buys player listings at or below 0.8x the reference price, and not dearer ones; the seller
    // gets the price less the Broker's cut. These purchases aren't price history.
    const double hideRef = h.server->referencePrice("hide");
    const u64 cheap = static_cast<u64>(std::floor(hideRef * 4 * 0.7)), dear = static_cast<u64>(std::ceil(hideRef * 4 * 0.85));
    h.server->debugGiveGold(a.entityId(), 100);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() == 100; }));
    REQUIRE(h.act(a, net::ActionKind::MarketList, {bid, bagSlot(a.inventory(), "hide"), 4, static_cast<i32>(cheap), 3}).ok);
    REQUIRE(h.act(a, net::ActionKind::MarketList, {bid, bagSlot(a.inventory(), "hide"), 4, static_cast<i32>(dear), 3}).ok);
    const auto run = h.server->runNpcMarket();
    CHECK(run.bought == 1);
    CHECK(run.gold == cheap);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return letter(a, "Sold: Hide x4").has_value(); }));
    CHECK(letter(a, "Sold: Hide x4") == static_cast<u32>(cheap - static_cast<u64>(std::floor(cheap * 0.05))));
    CHECK(h.server->recentSales("hide").empty());
    int dearLeft = 0;
    for (const auto& [_, l] : h.server->listings())
        if (l.seller != GS::kNpcSeller && l.price == dear) ++dearLeft;
    CHECK(dearLeft == 1);

    // The day's gold: with only a little left, nothing more is bought.
    h.content->config.market.npc.dailyGold = run.gold + 1;
    REQUIRE(h.act(a, net::ActionKind::MarketList, {bid, bagSlot(a.inventory(), "coal"), 10, 1, 3}).ok); // a bargain, but 1 gold over
    h.content->config.market.npc.dailyGold = run.gold; // spent
    CHECK(h.server->runNpcMarket().bought == 0);
    h.content->config.market.npc.dailyGold = 5000;
    CHECK(h.server->runNpcMarket().bought == 1);

    REQUIRE(h.pumpUntil(3.0, [&]
    { return letter(a, "Sold: Coal x10").has_value(); }));

    // Unsold, the Guild's goods just go: no letter to anyone.
    const size_t letters = a.mail().letters.size();
    h.server->ageMarket(4 * 86400);
    CHECK(npcListings("") == 0);
    h.settle(0.5);
    CHECK(a.mail().letters.size() == letters + 1); // the dear hide, back to its seller

    // Dev: /market tick runs it at once.
    const auto tick = h.act(a, net::ActionKind::DevMarketTick);
    REQUIRE_MESSAGE(tick.ok, tick.message);
    CHECK(tick.message.rfind("Market tick: Merchant Guild posted", 0) == 0);
    CHECK(npcListings("") == static_cast<int>(basket.size()));
}

TEST_CASE("economy: the gold ledger tallies gold made and sunk (Stage 13 milestone 11)")
{
    sim::GoldLedger g;
    g.made("loot", 30);
    g.made("quests", 100);
    g.made("loot", 20);
    g.made("loot", 0); // nothing: not even a line
    g.sunk("vendors", 40);
    CHECK(g.total().made.at("loot") == 50);
    CHECK(g.total().madeTotal() == 150);
    CHECK(g.total().sunkTotal() == 40);
    CHECK(g.hour().describe() == "made 150 (loot 50, quests 100), sunk 40 (vendors 40), net +110");
    CHECK(g.takeSecond() == std::pair<u64, u64>{150, 40});
    CHECK(g.takeSecond() == std::pair<u64, u64>{0, 0});
    g.endHour();
    CHECK(g.hour().madeTotal() == 0);
    CHECK(g.lastHour().madeTotal() == 150);
    g.sunk("repairs", 200);
    CHECK(g.hour().describe() == "made 0, sunk 200 (repairs 200), net -200");
    CHECK(g.total().describe() == "made 150 (loot 50, quests 100), sunk 240 (repairs 200, vendors 40), net -90");
}

TEST_CASE("economy: gold made and sunk on a live server, and /economy (Stage 13 milestone 11, ENet)")
{
    Harness h(27343, kBrokerJson);
    auto& a = h.addBot("Maker", {180.5f, 2.5f});
    auto& b = h.addBot("Spender", {181.5f, 2.5f});
    REQUIRE(h.connectAll());
    const net::NetId broker = h.server->debugSpawnVendor("test_broker", {180.5f, 4.5f});
    REQUIRE(broker);
    const i32 bid = static_cast<i32>(broker);
    h.settle(1.0);
    const auto& ledger = h.server->goldLedger();
    auto made = [&](const char* s)
    { return ledger.total().made.contains(s) ? ledger.total().made.find(s)->second : 0; };
    auto sunk = [&](const char* s)
    { return ledger.total().sunk.contains(s) ? ledger.total().sunk.find(s)->second : 0; };

    // Dev gold is made.
    REQUIRE(h.act(a, net::ActionKind::DevGold, {1000}).ok);
    REQUIRE(h.act(b, net::ActionKind::DevGold, {1000}).ok);
    CHECK(made("dev") == 2000);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() >= 1000 && b.gold() >= 1000; }));
    const u64 purse = a.gold();

    // A listing fee is sunk; a sale between players sinks only the Broker's cut.
    REQUIRE(h.act(a, net::ActionKind::MarketList, {bid, bagSlot(a.inventory(), "hide"), 2, 200, 3}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() < purse; }));
    CHECK(sunk("market_fees") == purse - a.gold());
    REQUIRE(h.act(b, net::ActionKind::MarketSearch, {bid, 0}, {"hide"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.market() && b.market()->view == 1 && !b.market()->rows.empty(); }));
    const auto row = b.market()->rows[0];
    REQUIRE(h.act(b, net::ActionKind::MarketBuy, {bid, static_cast<i32>(row.id), 200}).ok);
    CHECK(sunk("market_cuts") == 10);
    CHECK(ledger.total().madeTotal() == 2000); // the buyer's gold reaching the seller is not new

    // The Merchant Guild: what players pay it is sunk.
    REQUIRE(h.server->runNpcMarket().posted > 0);
    REQUIRE(h.act(b, net::ActionKind::MarketSearch, {bid, 0}, {"coal"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.market() && b.market()->view == 1 && !b.market()->rows.empty() && b.market()->rows[0].seller == "Merchant Guild"; }));
    const auto guild = b.market()->rows[0];
    REQUIRE(h.act(b, net::ActionKind::MarketBuy, {bid, static_cast<i32>(guild.id), static_cast<i32>(guild.price)}).ok);
    CHECK(sunk("npc_market") == guild.price);

    // /economy: the totals, then this hour and the purses as chat lines.
    const auto e = h.act(a, net::ActionKind::DevEconomy);
    REQUIRE_MESSAGE(e.ok, e.message);
    CHECK(e.message.rfind("Gold since the server started: made 2000 (dev 2000), sunk ", 0) == 0);
    const auto lines = h.server->economySummary();
    REQUIRE(lines.size() == 3);
    CHECK(lines[1].rfind("This hour (0 min): made 2000", 0) == 0);
    CHECK(lines[2].find("across 2 players") != std::string::npos);

    // An hour ends: it is logged and becomes the last hour.
    h.server->endGoldHour();
    CHECK(ledger.hour().madeTotal() == 0);
    CHECK(ledger.lastHour().madeTotal() == 2000);
    CHECK(h.server->economySummary().size() == 4);
    CHECK(ledger.total().madeTotal() == 2000);
}

TEST_CASE("economy: Lua's bq.market and the market events (Stage 13 milestone 12, ENet)")
{
    Harness h(27344, kBrokerJson);
    auto& a = h.addBot("Seller", {200.5f, 2.5f});
    auto& b = h.addBot("Buyer", {201.5f, 2.5f});
    REQUIRE(h.connectAll());
    const net::NetId broker = h.server->debugSpawnVendor("test_broker", {200.5f, 4.5f});
    REQUIRE(broker);
    const i32 bid = static_cast<i32>(broker);
    h.settle(1.0);
    REQUIRE(h.server->scripts());
    script::ScriptHost& lua = *h.server->scripts();
    sol::table out = lua.lua().create_table();
    lua.lua()["out"] = out;
    auto run = [&](const std::string& src)
    {
        const auto err = lua.runString(src, "test");
        CHECK_MESSAGE(!err, src << ": " << err.value_or(""));
        return !err;
    };
    auto refused = [&](const std::string& src)
    { return lua.runString(src, "test").has_value(); };
    REQUIRE(run(R"(
        out.sales, out.expired = {}, {}
        bq.events.on('OnMarketSale', function(e) out.sales[#out.sales + 1] = e end)
        bq.events.on('OnListingExpired', function(e) out.expired[#out.expired + 1] = e end)
    )"));

    // Reference prices: the basket's, nil outside it.
    REQUIRE(run(R"(out.coal = bq.market.reference('coal'); out.hilt = bq.market.reference('hilt', 'oak'); out.none = bq.market.reference('warden_core'))"));
    CHECK(out.get<double>("coal") == doctest::Approx(h.content->items.valueOf("coal") * 1.5));
    CHECK(out.get<double>("hilt") == doctest::Approx(h.content->items.valueOf("hilt", "oak") * 1.5));
    CHECK(out.get<sol::object>("none").get_type() == sol::type::lua_nil);

    // Posting as an NPC seller; bad arguments are errors.
    REQUIRE(run(R"(out.id, out.why = bq.market.post('Temple Stores', 'minor_healing_potion', 5, 60))"));
    const i64 posted = static_cast<i64>(out.get<double>("id"));
    REQUIRE(h.server->listings().contains(posted));
    CHECK(h.server->listings().at(posted).sellerName == "Temple Stores");
    CHECK(sim::GameServer::npcSeller(h.server->listings().at(posted).seller));
    CHECK(refused("bq.market.post('Temple Stores', 'no_such_item', 1, 10)"));
    CHECK(refused("bq.market.post('Temple Stores', 'coal', 0, 10)"));
    CHECK(refused("bq.market.post('Temple Stores', 'coal', 1, 0)"));
    CHECK(refused("bq.market.post('', 'coal', 1, 10)"));
    CHECK(refused("bq.market.post('Temple Stores', 'coal', 1, 10, {days = 40})"));
    REQUIRE(run(R"(out.mine = #bq.market.listings('Temple Stores'); out.all = #bq.market.listings())"));
    CHECK(out.get<int>("mine") == 1);
    CHECK(out.get<int>("all") == 1);

    // A player buys it at a Broker: OnMarketSale, the whole price sinks, and the sale is history.
    h.server->debugGiveGold(a.entityId(), 100);
    h.server->debugGiveGold(b.entityId(), 500);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() >= 100 && b.gold() >= 500; }));
    REQUIRE(h.act(b, net::ActionKind::MarketSearch, {bid, 0}, {"healing"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.market() && b.market()->view == 1 && !b.market()->rows.empty(); }));
    CHECK(b.market()->rows[0].seller == "Temple Stores");
    REQUIRE(h.act(b, net::ActionKind::MarketBuy, {bid, static_cast<i32>(posted), 60}).ok);
    h.settle(0.2);
    sol::table sales = out["sales"];
    REQUIRE(sales.size() == 1);
    sol::table sale = sales[1];
    CHECK(sale.get<std::string>("channel") == "broker");
    CHECK(sale.get<std::string>("item") == "minor_healing_potion");
    CHECK(sale.get<int>("count") == 5);
    CHECK(sale.get<int>("price") == 60);
    CHECK(sale.get<int>("cut") == 60);
    CHECK(sale.get<std::string>("seller") == "Temple Stores");
    CHECK(sale.get<double>("buyer") == static_cast<double>(b.entityId()));
    CHECK(sale.get<std::string>("buyer_name") == "Buyer");
    CHECK_FALSE(sale.get<bool>("gear"));
    CHECK(h.server->goldLedger().total().sunk.at("npc_market") == 60);
    REQUIRE(run(R"(out.history = bq.market.sales('minor_healing_potion'))"));
    sol::table history = out["history"];
    REQUIRE(history.size() == 1);
    CHECK(history.get<sol::table>(1).get<double>("price") == 60.0);

    // A sale between players: the cut is the Broker's.
    REQUIRE(h.act(a, net::ActionKind::MarketList, {bid, bagSlot(a.inventory(), "hide"), 2, 200, 3}).ok);
    REQUIRE(h.act(b, net::ActionKind::MarketSearch, {bid, 0}, {"hide"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.market() && b.market()->view == 1 && !b.market()->rows.empty(); }));
    REQUIRE(h.act(b, net::ActionKind::MarketBuy, {bid, static_cast<i32>(b.market()->rows[0].id), 200}).ok);
    h.settle(0.2);
    REQUIRE(sales.size() == 2);
    CHECK(sales.get<sol::table>(2).get<int>("cut") == 10);
    CHECK(sales.get<sol::table>(2).get<std::string>("seller") == "Seller");

    // Cancelling: an NPC's listing, never a player's.
    REQUIRE(run(R"(out.id2 = bq.market.post('Temple Stores', 'coal', 20, 50, {days = 1}))"));
    REQUIRE(run(R"(out.id3 = bq.market.post('Temple Stores', 'coal', 20, 55, {days = 1}))"));
    REQUIRE(h.act(a, net::ActionKind::MarketList, {bid, bagSlot(a.inventory(), "hide"), 1, 100, 1}).ok);
    i64 playerListing = 0;
    for (const auto& [id, l] : h.server->listings())
        if (l.sellerName == "Seller") playerListing = id;
    REQUIRE(playerListing);
    lua.lua()["pl"] = static_cast<double>(playerListing);
    REQUIRE(run(R"(out.c1 = bq.market.cancel(out.id2); out.c2 = bq.market.cancel(pl); out.c3 = bq.market.cancel(out.id2))"));
    CHECK(out.get<bool>("c1"));
    CHECK_FALSE(out.get<bool>("c2"));
    CHECK_FALSE(out.get<bool>("c3"));

    // Expiry: OnListingExpired for the NPC's (which just goes) and the player's (back by mail).
    h.server->ageMarket(2 * 86400);
    h.settle(0.3);
    sol::table expired = out["expired"];
    REQUIRE(expired.size() == 2);
    std::set<std::string> who;
    for (size_t i = 1; i <= expired.size(); ++i) who.insert(expired.get<sol::table>(i).get<std::string>("seller"));
    CHECK(who == std::set<std::string>{"Seller", "Temple Stores"});
    CHECK(h.server->listings().empty());
    REQUIRE(h.pumpUntil(3.0, [&]
    { return letter(a, "Expired: Hide").has_value(); }));

    // Nobody can join under a market NPC's name.
    sim::BotConfig cfg;
    cfg.port = 27344;
    cfg.name = "#merchant_guild";
    cfg.contentHash = h.content->contentHash;
    h.bots.push_back(std::make_unique<sim::BotClient>(cfg));
    REQUIRE(h.bots.back()->start());
    auto& impostor = *h.bots.back();
    REQUIRE(h.pumpUntil(5.0, [&]
    { return impostor.state() == net::ConnectionState::Rejected; }));
    CHECK(impostor.rejection()->reason == net::DisconnectReason::NameTaken);
}

TEST_CASE("economy: a rented stall and its goods survive a restart (Stage 13 milestone 7, ENet)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_bazaar_restart";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Harness h(27339, "{}", dir);
    const net::NetId steward = h.server->debugSpawnVendor("bazaar_steward", {110.5f, 4.5f});
    const std::string stall = h.server->debugAddStall("Testford", {111.5f, 5.5f});
    {
        auto& a = h.addBot("Keeper", {110.5f, 2.5f});
        REQUIRE(h.connectAll());
        h.server->debugGiveGold(a.entityId(), 100);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return a.gold() == 100; }));
        const i32 sid = static_cast<i32>(steward);
        REQUIRE(h.act(a, net::ActionKind::VendorOpen, {sid}).ok);
        REQUIRE(h.act(a, net::ActionKind::StallRent, {sid, 1, 2}).ok);
        REQUIRE(h.act(a, net::ActionKind::StallStock, {sid, bagSlot(a.inventory(), "oak_log"), 3, 12}).ok);
        h.settle(0.5);
    }
    h.restart();
    REQUIRE(h.server->stalls().size() == 1);
    CHECK(h.server->stalls().at(stall).renterName == "Keeper");
    REQUIRE(h.server->listings().size() == 1);
    CHECK(h.server->listings().begin()->second.channel == 1);
    CHECK(h.server->listings().begin()->second.place == stall);
    CHECK_FALSE(h.server->stallMerchant(stall));
    CHECK(h.server->debugAddStall("Testford", {111.5f, 5.5f}) == stall); // the post wakes: its merchant is back
    const net::NetId merchant = h.server->stallMerchant(stall);
    REQUIRE(merchant);
    auto& b = h.addBot("Customer", {109.5f, 2.5f});
    REQUIRE(h.connectAll());
    h.server->debugGiveGold(b.entityId(), 50);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.gold() == 50; }));
    const i32 mid = static_cast<i32>(merchant);
    REQUIRE(h.act(b, net::ActionKind::VendorOpen, {mid}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.bazaar() && b.bazaar()->goods.size() == 1; }));
    const u32 logs = b.inventory().count("oak_log");
    REQUIRE(h.act(b, net::ActionKind::StallBuy, {mid, static_cast<i32>(b.bazaar()->goods[0].id), 12}).ok);
    CHECK(b.inventory().count("oak_log") == logs + 3);
    CHECK(b.gold() == 38);
}

TEST_CASE("economy: market listings run out, and survive a restart (Stage 13 milestone 5, ENet)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_market_restart";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Harness h(27336, kBrokerJson, dir);
    auto& a = h.addBot("Lister", {80.5f, 2.5f});
    auto& b = h.addBot("Buyer", {81.5f, 2.5f});
    REQUIRE(h.connectAll());
    net::NetId broker = h.server->debugSpawnVendor("test_broker", {80.5f, 4.5f});
    REQUIRE(broker);
    h.settle(1.0);
    h.server->debugGiveGold(a.entityId(), 100);
    h.server->debugGiveGold(b.entityId(), 100);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() == 100 && b.gold() == 100; }));
    i32 bid = static_cast<i32>(broker);
    // One hide for 1 day, one for 7, and a log sold (price history).
    const int hides = bagSlot(a.inventory(), "hide");
    REQUIRE(hides >= 0);
    REQUIRE(h.act(a, net::ActionKind::MarketList, {bid, hides, 1, 10, 1}).ok);
    REQUIRE(h.act(a, net::ActionKind::MarketList, {bid, bagSlot(a.inventory(), "hide"), 1, 12, 7}).ok);
    REQUIRE(h.act(a, net::ActionKind::MarketList, {bid, bagSlot(a.inventory(), "oak_log"), 1, 8, 3}).ok);
    REQUIRE(h.server->listings().size() == 3);
    const i32 logId = static_cast<i32>(h.server->listings().rbegin()->first);
    REQUIRE(h.act(b, net::ActionKind::MarketBuy, {bid, logId, 8}).ok);
    const u32 aHides = a.inventory().count("hide");

    h.server->flushPersistence();
    h.restart();
    auto& a2 = h.addBot("Lister", {80.5f, 2.5f});
    REQUIRE(h.connectAll());
    broker = h.server->debugSpawnVendor("test_broker", {80.5f, 4.5f});
    bid = static_cast<i32>(broker);
    h.settle(0.5);
    // Both hides are still listed, and the log's sale is remembered.
    REQUIRE(h.server->listings().size() == 2);
    CHECK(h.server->recentSales("oak_log").size() == 1);
    REQUIRE(h.act(a2, net::ActionKind::MarketOpen, {bid}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a2.market() && a2.market()->rows.size() == 2; }));
    CHECK(a2.market()->rows[0].price == 10); // the sooner to run out first
    CHECK(letter(a2, "Sold: Oak Log").has_value());

    // A day later the 1-day listing runs out and comes back by mail; the 7-day one stays.
    h.server->ageMarket(86400 + 5);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return letter(a2, "Expired: Hide").has_value() && a2.market()->rows.size() == 1; }));
    CHECK(h.server->listings().size() == 1);
    CHECK(h.server->listings().begin()->second.price == 12);
    CHECK(a2.inventory().count("hide") == aHides);
}

TEST_CASE("economy: the market at scale: a large market, search cost, the allowances and the buy race (Stage 13 milestone 13, ENet)")
{
    // 32 players at one Broker over a market of 10 000 listings (scripts\run_load_test.ps1 -Market
    // runs 128 bots over the network).
    constexpr int kN = 32;
    Harness h(27345, kBrokerJson);
    REQUIRE(h.server->debugSeedMarket(10000, 7) == 10000);
    REQUIRE(h.server->listings().size() == 10000);
    std::vector<sim::BotClient*> b;
    std::vector<std::string> names;
    for (int i = 0; i < kN; ++i)
    {
        names.push_back(std::format("Trader{:02}", i + 1));
        b.push_back(&h.addBot(names.back().c_str(), {197.0f + static_cast<float>(i % 8), 3.5f + static_cast<float>(i / 8)}));
    }
    REQUIRE(h.connectAll());
    const net::NetId broker = h.server->debugSpawnVendor("test_broker", {200.5f, 6.5f});
    REQUIRE(broker);
    const i32 bid = static_cast<i32>(broker);
    for (auto* x : b) h.server->debugGiveGold(x->entityId(), 5000);
    REQUIRE(h.pumpUntil(5.0, [&]
    { return std::all_of(b.begin(), b.end(), [](const sim::BotClient* x)
      { return x->gold() >= 5000; }); }));
    (void)h.server->takeSeconds();

    // Searching the whole market: everything is found, and pages follow on in price order.
    auto units = [](const SlotContent& c)
    {
        const auto* st = std::get_if<ItemStack>(&c);
        return st ? std::max<u32>(1, st->count) : 1u;
    };
    REQUIRE(h.act(*b[0], net::ActionKind::MarketSearch, {bid, 0, 0}, {""}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b[0]->market() && b[0]->market()->view == 1; }));
    CHECK(b[0]->market()->total == 10000);
    REQUIRE(b[0]->market()->rows.size() == net::kMarketPageRows);
    const auto& first = b[0]->market()->rows;
    for (size_t i = 1; i < first.size(); ++i)
        CHECK(static_cast<double>(first[i - 1].price) / units(first[i - 1].item) <= static_cast<double>(first[i].price) / units(first[i].item));
    const double lastOfPage = static_cast<double>(first.back().price) / units(first.back().item);
    REQUIRE(h.act(*b[0], net::ActionKind::MarketSearch, {bid, 3, 0}, {""}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b[0]->market()->page == 3; }));
    CHECK(static_cast<double>(b[0]->market()->rows.front().price) / units(b[0]->market()->rows.front().item) >= lastOfPage);
    // A price filter finds exactly the listings in range.
    const auto cheap = std::count_if(h.server->listings().begin(), h.server->listings().end(), [](const auto& l)
    { return l.second.price <= 10; });
    REQUIRE(h.act(*b[0], net::ActionKind::MarketSearch, {bid, 0, 0, -1, 0, 0, 0, 10}, {""}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b[0]->market()->total == static_cast<u32>(cheap); }));
    for (const auto& r : b[0]->market()->rows) CHECK(r.price <= 10);
    // Gear by slot and tier: helms of tier 1 or more.
    REQUIRE(h.act(*b[0], net::ActionKind::MarketSearch, {bid, 0, 0, static_cast<i32>(EquipSlot::Helm), 1, 0}, {""}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b[0]->market()->total > 0 && b[0]->market()->sort == 0; }));
    for (const auto& r : b[0]->market()->rows)
    {
        REQUIRE(std::holds_alternative<GearInstance>(r.item));
        CHECK(std::get<GearInstance>(r.item).gear == "helm");
    }

    // Everyone searches at once, a different word each.
    static const char* kWords[] = {"", "ore", "iron", "ingot", "potion", "hide", "sword", "plank"};
    std::vector<u32> asks;
    for (int i = 1; i < kN; ++i)
        asks.push_back(b[static_cast<size_t>(i)]->sendAction(net::ActionKind::MarketSearch, {bid, i % 3, i % 3}, {kWords[i % 8]}));
    REQUIRE(h.pumpUntil(5.0, [&]
    {
        for (int i = 1; i < kN; ++i)
            if (!b[static_cast<size_t>(i)]->result(asks[static_cast<size_t>(i - 1)])) return false;
        return true;
    }));
    for (int i = 1; i < kN; ++i) CHECK(b[static_cast<size_t>(i)]->result(asks[static_cast<size_t>(i - 1)])->ok);
    h.settle(1.2);
    u32 searches = 0;
    double searchMs = 0.0, slowest = 0.0;
    u64 bytes = 0;
    for (const auto& s : h.server->takeSeconds())
    {
        searches += s.marketSearches;
        searchMs += s.marketSearchMs;
        slowest = std::max(slowest, s.marketSearchMaxMs);
        bytes += s.marketBytes;
    }
    CHECK(searches >= kN + 3);
    MESSAGE("market of 10000: " << searches << " searches, avg " << searchMs / std::max<u32>(1, searches) << " ms, slowest " << slowest
                                << " ms, " << bytes / 1024 << " KB of MarketState");
    CHECK(slowest < 100.0); // generous: Debug builds and busy machines (the load test holds Release to 10 ms)

    // The search allowance: five at once, then one a second; recent prices count too.
    sim::BotClient& eager = *b[5];
    std::vector<u32> burst;
    h.settle(5.0); // a full allowance again
    for (int i = 0; i < 7; ++i) burst.push_back(eager.sendAction(net::ActionKind::MarketSearch, {bid, 0, 0}, {"coal"}));
    REQUIRE(h.pumpUntil(5.0, [&]
    { return std::all_of(burst.begin(), burst.end(), [&](u32 id)
      { return eager.result(id).has_value(); }); }));
    int ok = 0, slowed = 0;
    for (u32 id : burst)
    {
        ok += eager.result(id)->ok ? 1 : 0;
        slowed += eager.result(id)->message == sim::GameServer::kSlowDown ? 1 : 0;
    }
    CHECK(ok == 5);
    CHECK(slowed == 2);
    CHECK(h.act(eager, net::ActionKind::MarketPrices, {bid, bagSlot(eager.inventory(), "coal")}).message == sim::GameServer::kSlowDown);
    h.settle(1.1);
    CHECK(h.act(eager, net::ActionKind::MarketSearch, {bid, 0, 0}, {"coal"}).ok);
    CHECK(h.act(eager, net::ActionKind::MarketOpen, {bid}).ok); // opening (your own listings) isn't rationed

    // The listing allowance: ten at once, then one every two seconds.
    sim::BotClient& seller = *b[6];
    const int coal = bagSlot(seller.inventory(), "coal");
    REQUIRE(coal >= 0);
    std::vector<u32> lists;
    for (int i = 0; i < 12; ++i) lists.push_back(seller.sendAction(net::ActionKind::MarketList, {bid, coal, 1, 50 + i, 1}));
    REQUIRE(h.pumpUntil(5.0, [&]
    { return std::all_of(lists.begin(), lists.end(), [&](u32 id)
      { return seller.result(id).has_value(); }); }));
    ok = slowed = 0;
    for (u32 id : lists)
    {
        ok += seller.result(id)->ok ? 1 : 0;
        slowed += seller.result(id)->message == sim::GameServer::kSlowDown ? 1 : 0;
    }
    CHECK(ok == 10);
    CHECK(slowed == 2);
    // A refused listing doesn't spend it: a bad price is refused for the price, not the allowance.
    h.settle(2.1);
    CHECK(h.act(seller, net::ActionKind::MarketList, {bid, coal, 1, 0, 1}).message != sim::GameServer::kSlowDown);
    CHECK(h.act(seller, net::ActionKind::MarketList, {bid, coal, 1, 70, 1}).ok);

    // The buy race: the 31 others buy one of the seller's listings in the same tick. One wins, the
    // rest are told "Already sold", and no gold is lost or made but the Broker's cut.
    i64 raced = 0;
    for (const auto& [id, l] : h.server->listings())
        if (l.seller == persist::foldName("Trader07") && l.price == 70) raced = id;
    REQUIRE(raced);
    auto purse = [&]
    {
        u64 g = 0;
        for (auto* x : b) g += x->gold();
        return g;
    };
    const u64 before = purse();
    std::vector<std::pair<sim::BotClient*, u32>> racers;
    for (int i = 0; i < kN; ++i)
        if (i != 6) racers.push_back({b[static_cast<size_t>(i)], b[static_cast<size_t>(i)]->sendAction(net::ActionKind::MarketBuy, {bid, static_cast<i32>(raced), 70})});
    REQUIRE(h.pumpUntil(5.0, [&]
    { return std::all_of(racers.begin(), racers.end(), [](const auto& r)
      { return r.first->result(r.second).has_value(); }); }));
    int won = 0, sold = 0;
    for (const auto& [x, id] : racers)
    {
        won += x->result(id)->ok ? 1 : 0;
        sold += x->result(id)->message == "Already sold" ? 1 : 0;
    }
    CHECK(won == 1);
    CHECK(sold == kN - 2);
    CHECK_FALSE(h.server->listings().contains(raced));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return purse() == before - 70; }));
    CHECK(h.pumpUntil(3.0, [&]
    { return letter(seller, "Sold: Coal") == 67u; })); // 70 less the cut, by mail

    // A seeded listing (an NPC seller's) raced likewise: the whole price leaves the game.
    i64 npc = 0;
    for (const auto& [id, l] : h.server->listings())
        if (l.seller == "#load_sellers" && l.price <= 1000)
        {
            npc = id;
            break;
        }
    REQUIRE(npc);
    const u64 price = h.server->listings().at(npc).price;
    const u64 before2 = purse();
    racers.clear();
    for (auto* x : b) racers.push_back({x, x->sendAction(net::ActionKind::MarketBuy, {bid, static_cast<i32>(npc), static_cast<i32>(price)})});
    REQUIRE(h.pumpUntil(5.0, [&]
    { return std::all_of(racers.begin(), racers.end(), [](const auto& r)
      { return r.first->result(r.second).has_value(); }); }));
    won = 0;
    for (const auto& [x, id] : racers) won += x->result(id)->ok ? 1 : 0;
    CHECK(won == 1);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return purse() == before2 - price; }));

    // Broker 0 is no Broker on a normal server.
    CHECK(h.act(*b[0], net::ActionKind::MarketSearch, {0, 0, 0}, {""}).message == "That's not a Broker");

    // --market-load: the market from anywhere, a seeded market, and gold to buy with.
    h.tweak = [](sim::GameServerConfig& c)
    {
        c.marketLoad = true;
        c.marketSeed = 500;
    };
    h.restart();
    CHECK(h.server->listings().size() == 500);
    auto& far = h.addBot("FarAway", {-300.5f, 40.5f});
    REQUIRE(h.connectAll());
    REQUIRE(h.pumpUntil(3.0, [&]
    { return far.gold() >= 5000; }));
    CHECK(h.act(far, net::ActionKind::MarketSearch, {0, 0, 0}, {""}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return far.market() && far.market()->total == 500; }));
    CHECK(far.market()->broker == sim::GameServer::kAnyBroker);
    h.settle(1.0); // still open: no Broker to walk away from
    CHECK(far.market()->broker == sim::GameServer::kAnyBroker);
}

TEST_CASE("economy: --dev-broker puts a Broker by spawn for the play test (Stage 13 milestone 14, ENet)")
{
    Harness h(27346, kBrokerJson);
    h.tweak = [](sim::GameServerConfig& c)
    { c.devBroker = true; };
    h.restart();
    auto& a = h.addBot("Tester", {-17.5f, 3.5f});
    REQUIRE(h.connectAll());
    REQUIRE(h.server->vendors().size() == 1); // only the Broker: the dev merchants have their own flag
    const i32 bid = static_cast<i32>(h.server->vendors().front());
    REQUIRE(h.act(a, net::ActionKind::VendorOpen, {bid}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.market() && a.market()->broker == static_cast<net::NetId>(bid); }));
}

TEST_CASE("economy: a vendor sells gear built from parts, and the General Store a fishing rod (Stage 16 milestone 12, ENet)")
{
    // Read and checked: parts in the template's order, by the same rules as at a workbench.
    auto problems = [](const std::string& entry)
    {
        vfs::AssetSystem assets;
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        auto content = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(content, err);
        std::vector<std::string> errors;
        content->items.parse(R"({"vendors":[{"id":"t","creature":"merchant_npc","sells":[)" + entry + "]}]}", "t.json", errors);
        if (errors.empty()) content->items.validate(&content->blockRegistry, errors);
        return errors.empty() ? std::string() : errors.front();
    };
    CHECK(problems(R"({"gear":"fishing_rod","parts":{"line":"bowstring:linen","pole":"fishing_pole:oak"}})").empty());
    CHECK(problems(R"({"gear":"fishing_rod","parts":{"pole":"fishing_pole:oak"}})").find("needs a line") != std::string::npos);
    CHECK(problems(R"({"gear":"fishing_rod","parts":{"line":"bowstring:linen","pole":"fishing_pole:iron"}})").find("can't be made of") != std::string::npos);
    CHECK(problems(R"({"gear":"fishing_rod","parts":{"line":"bowstring","pole":"fishing_pole:oak"}})").find("part:material") != std::string::npos);
    CHECK(problems(R"({"gear":"nope"})").find("unknown gear") != std::string::npos);
    CHECK(problems(R"({"gear":"fishing_rod","count":2,"parts":{"line":"bowstring:linen","pole":"fishing_pole:oak"}})").find("takes no item") != std::string::npos);

    Harness h(27330, R"({ "vendors": [] })");
    auto& a = h.addBot("Angler", {30.5f, 2.5f});
    REQUIRE(h.connectAll());
    const net::NetId store = h.server->debugSpawnVendor("general_store", {30.5f, 4.5f});
    REQUIRE(store);
    h.settle(1.0);
    const i32 vid = static_cast<i32>(store);
    REQUIRE(h.act(a, net::ActionKind::VendorOpen, {vid}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.vendor().has_value(); }));
    i32 at = -1;
    for (size_t i = 0; i < a.vendor()->items.size(); ++i)
        if (const auto* g = std::get_if<GearInstance>(&a.vendor()->items[i].item); g && g->gear == "fishing_rod") at = static_cast<i32>(i);
    REQUIRE(at >= 0);
    const auto offer = a.vendor()->items[static_cast<size_t>(at)];
    const auto& items = h.content->items;
    CHECK(offer.price == static_cast<u32>(std::ceil(itemValue(items, offer.item) * items.vendor("general_store")->markup)));
    MESSAGE("a fishing rod costs " << offer.price << " gold");
    CHECK_FALSE(h.act(a, net::ActionKind::VendorBuy, {vid, at, 1}).ok); // no gold
    h.server->debugGiveGold(a.entityId(), 1000);
    const auto r = h.act(a, net::ActionKind::VendorBuy, {vid, at, 2});
    REQUIRE_MESSAGE(r.ok, r.message);
    CHECK(r.message == std::format("Bought 2 x Oak Fishing Rod for {} gold", 2 * offer.price));
    CHECK(h.server->goldOf(a.entityId()) == 1000 - 2 * offer.price);
    std::vector<GearInstance> rods;
    const Inventory& inv = *h.server->inventoryOf(a.entityId());
    for (int i = 0; i < kInventorySlots; ++i)
        if (const auto* g = std::get_if<GearInstance>(&inv.at(i)); g && g->gear == "fishing_rod") rods.push_back(*g);
    REQUIRE(rods.size() == 2);
    CHECK(rods[0].uid != 0);
    CHECK(rods[0].uid != rods[1].uid);
    CHECK(rods[0].parts.front().slot == "pole");
    CHECK(gearProblems(items, rods[0]).empty());
    CHECK(h.act(a, net::ActionKind::VendorBuy, {vid, at, 2}).message == "Only 1 left");
}
