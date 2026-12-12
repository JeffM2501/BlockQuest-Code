// Consumables (Stage 9; docs/ITEMS_AND_CRAFTING.md#consumables): the data checks, and over real
// ENet a potion in combat, the shared potion cooldown, food refused in combat and eaten out of it
// with its cast time and buff, a bandage interrupted by moving and by taking damage, and a cure
// that clears harmful statuses. Then cooking at a campfire and brewing at an alchemy table.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <cmath>
#include <functional>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

std::vector<std::string> parseErrors(const char* json)
{
    ItemDatabase db;
    std::vector<std::string> errors;
    db.parse(json, "test", errors);
    return errors;
}

constexpr const char* kTestItems = R"({"items":[
  {"id":"test_cure","name":"Cure","category":"consumable","consumable":{"clear_status":["harmful"]}}]})";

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

    explicit Harness(u16 p) : port(p)
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        auto overlay = std::make_unique<vfs::MemoryFileSource>("test items");
        overlay->addText("data/items/zz_test.json", kTestItems);
        assets.vfs.mount("assets", std::move(overlay), 1000);
        std::string err;
        content = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(content, err);
        sim::GameServerConfig cfg;
        cfg.host.port = port;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content->contentHash;
        cfg.host.tickRate = 20;
        cfg.allowDebugSpawn = true;
        cfg.starterKit = sim::demoStarterKit();
        cfg.starterKit.push_back({"recipe_mana_potion", {}, 1}); // brew_mana is learned (Stage 10)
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
    net::ActionResult use(sim::BotClient& b, int slot)
    {
        const u32 id = b.sendAction(net::ActionKind::UseItem, {slot}, {});
        REQUIRE(pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        return *b.result(id);
    }
};

int slotOf(const Inventory& inv, const std::string& item)
{
    for (int i = 0; i < kInventorySlots; ++i)
        if (const auto* st = std::get_if<ItemStack>(&inv.at(i)); st && st->item == item) return i;
    return -1;
}

void setFighting(sim::Combatant& c, bool fighting) { c.lastHostile = fighting ? 1e12 : -1e12; }

} // namespace

TEST_CASE("consumable data: the block, the category and the rules")
{
    CHECK(parseErrors(R"({"items":[{"id":"p","category":"consumable","consumable":{"heal":10}}]})").empty());
    CHECK_FALSE(parseErrors(R"({"items":[{"id":"p","category":"consumable"}]})").empty());                          // no block
    CHECK_FALSE(parseErrors(R"({"items":[{"id":"p","category":"misc","consumable":{"heal":10}}]})").empty());       // wrong category
    CHECK_FALSE(parseErrors(R"({"items":[{"id":"p","category":"consumable","consumable":{"cooldown":5}}]})").empty()); // does nothing
    CHECK_FALSE(parseErrors(R"({"items":[{"id":"p","category":"consumable","consumable":{"heal":1,"use":"sometimes"}}]})").empty());
    CHECK_FALSE(parseErrors(R"({"items":[{"id":"p","category":"consumable","consumable":{"heal":-1}}]})").empty());

    ItemDatabase db;
    std::vector<std::string> errors;
    db.parse(R"({"items":[{"id":"stew","category":"consumable","consumable":{"cast_time":2,"use":"out_of_combat","stamina":5,"apply_status":["well_fed"]}}]})", "t", errors);
    REQUIRE(errors.empty());
    const StackItemDef* stew = db.item("stew");
    REQUIRE(stew);
    REQUIRE(stew->consumable);
    CHECK(stew->consumable->cooldownGroup == "stew"); // its own group by default
    CHECK(stew->consumable->when == ConsumableDef::When::OutOfCombat);
    CHECK(stew->consumable->castTime == doctest::Approx(2.0));
    CHECK(std::string(nameOf(stew->category)) == "consumable");
}

TEST_CASE("consumables over the network: potions, cooldowns, food, bandages and cures")
{
    Harness h(27290);
    auto& a = h.addBot("Drinker", {3.5f, 3.5f});
    REQUIRE(h.pumpUntil(10.0, [&]
    { return a.connected() && a.haveInventory(); }));
    h.settle(1.0);
    const net::NetId me = a.entityId();
    Inventory* inv = h.server->inventoryOf(me);
    sim::Combatant* c = h.server->combatantOf(me);
    REQUIRE(inv);
    REQUIRE(c);
    REQUIRE(inv->count("minor_healing_potion") == 5);

    // A healing potion in a fight: heals, takes one, starts the potion cooldown.
    setFighting(*c, true);
    c->vitals.health = 30.0;
    REQUIRE(h.use(a, slotOf(*inv, "minor_healing_potion")).ok);
    CHECK(c->vitals.health == doctest::Approx(std::min(90.0, c->vitals.maxHealth)).epsilon(0.02));
    CHECK(inv->count("minor_healing_potion") == 4);
    CHECK(h.server->itemCooldownLeft(me, "potion") > 25.0);
    // The client hears of it with the ability cooldowns, under the group's hash (the bar's sweep).
    REQUIRE(h.pumpUntil(2.0, [&]
    {
        if (!a.character()) return false;
        for (const auto& cd : a.character()->cooldowns)
            if (cd.ability == itemCooldownHash("potion")) return cd.total == doctest::Approx(30.0f) && cd.remaining > 25.0f;
        return false;
    }));

    // The cooldown is shared by every potion.
    CHECK_FALSE(h.use(a, slotOf(*inv, "minor_healing_potion")).ok);
    REQUIRE(inv->add({"minor_mana_potion", "", 1}, h.content->items) == 0);
    h.settle(0.2);
    CHECK_FALSE(h.use(a, slotOf(*inv, "minor_mana_potion")).ok);
    CHECK(inv->count("minor_healing_potion") == 4);
    CHECK(inv->count("minor_mana_potion") == 1);

    // Food: not in a fight; out of one it takes its cast time, then the buff lands.
    CHECK_FALSE(h.use(a, slotOf(*inv, "cooked_meat")).ok);
    setFighting(*c, false);
    REQUIRE(h.use(a, slotOf(*inv, "cooked_meat")).ok);
    CHECK(h.server->usingItem(me));
    CHECK(inv->count("cooked_meat") == 5); // not yet
    CHECK_FALSE(h.use(a, slotOf(*inv, "linen_bandage")).ok); // one thing at a time
    REQUIRE(h.pumpUntil(4.0, [&]
    { return !h.server->usingItem(me); }));
    CHECK(inv->count("cooked_meat") == 4);
    CHECK(c->statuses.has("well_fed"));

    // A bandage: moving interrupts it, so does getting hurt; nothing is used up either time.
    REQUIRE(h.use(a, slotOf(*inv, "linen_bandage")).ok);
    h.server->debugTeleport(me, c->position + glm::vec3(3.0f, 0.0f, 0.0f));
    REQUIRE(h.pumpUntil(2.0, [&]
    { return !h.server->usingItem(me); }));
    CHECK(inv->count("linen_bandage") == 5);
    CHECK(h.server->itemCooldownLeft(me, "bandage") == 0.0);
    h.settle(0.5);
    setFighting(*c, true); // (no regen)
    c->vitals.health = 50.0;
    REQUIRE(h.use(a, slotOf(*inv, "linen_bandage")).ok);
    h.settle(0.3);
    c->vitals.health = 40.0;
    REQUIRE(h.pumpUntil(2.0, [&]
    { return !h.server->usingItem(me); }));
    CHECK(inv->count("linen_bandage") == 5);
    // Left alone it lands.
    REQUIRE(h.use(a, slotOf(*inv, "linen_bandage")).ok);
    REQUIRE(h.pumpUntil(5.0, [&]
    { return !h.server->usingItem(me); }));
    CHECK(inv->count("linen_bandage") == 4);
    CHECK(c->vitals.health == doctest::Approx(std::min(85.0, c->vitals.maxHealth)).epsilon(0.02));
    CHECK(h.server->itemCooldownLeft(me, "bandage") > 15.0);

    // A cure clears harmful statuses and keeps the helpful ones.
    const StatusDef* rooted = h.content->combat.status("rooted");
    REQUIRE(rooted);
    c->statuses.apply(*rooted, 0, 0.0, 1);
    REQUIRE(c->statuses.has("rooted"));
    REQUIRE(inv->add({"test_cure", "", 1}, h.content->items) == 0);
    h.settle(0.2);
    REQUIRE(h.use(a, slotOf(*inv, "test_cure")).ok);
    CHECK_FALSE(c->statuses.has("rooted"));
    CHECK(c->statuses.has("well_fed"));
    CHECK(inv->count("test_cure") == 0);
    CHECK(slotOf(*inv, "test_cure") < 0); // the emptied slot is empty

    // Not a consumable, not a slot: refused.
    CHECK_FALSE(h.use(a, slotOf(*inv, "coal")).ok);
    CHECK_FALSE(h.use(a, 99).ok);
}

TEST_CASE("cooking and alchemy: every consumable has a recipe, and the stations gate them")
{
    CHECK(stationPhrase("alchemy_table") == "an alchemy table");
    CHECK(stationPhrase("campfire") == "a campfire");
    CHECK(stationPhrase("") == "a station");

    Harness h(27291);
    // Shipped content: each consumable can be made, at a station that exists as a block.
    for (const auto& item : h.content->items.items())
    {
        if (item.category != ItemCategory::Consumable || item.id.starts_with("test_")) continue;
        const RecipeDef* made = nullptr;
        for (const auto& r : h.content->items.recipes())
            for (const auto& o : r.outputs)
                if (o.item == item.id) made = &r;
        CHECK_MESSAGE(made, item.id << " has no recipe");
        if (made) CHECK_MESSAGE(h.content->blockRegistry.find(made->station), made->id << " station " << made->station);
    }

    auto& a = h.addBot("Cook", {3.5f, 3.5f});
    REQUIRE(h.pumpUntil(10.0, [&]
    { return a.connected() && a.haveInventory(); }));
    REQUIRE(h.pumpUntil(20.0, [&]
    { return h.server->world().columnReadyAt(a.position().x, a.position().z); }));
    h.settle(1.0);
    Inventory* inv = h.server->inventoryOf(a.entityId());
    REQUIRE(inv);
    auto refine = [&](const char* recipe)
    {
        const u32 id = a.sendAction(net::ActionKind::Refine, {}, {recipe});
        REQUIRE(h.pumpUntil(5.0, [&]
        { return a.result(id).has_value(); }));
        return *a.result(id);
    };
    auto placeNear = [&](const char* block, int dx)
    {
        const glm::vec3 p = a.position();
        const i32 x = static_cast<i32>(std::floor(p.x)) + dx, y = static_cast<i32>(std::floor(p.y)), z = static_cast<i32>(std::floor(p.z)) + 1;
        REQUIRE(h.server->world().setVoxel(x, y, z, Voxel::make(*h.content->blockRegistry.find(block))));
    };

    // No campfire, no cooking; no alchemy table, no brewing.
    auto r = refine("cook_meat");
    CHECK_FALSE(r.ok);
    CHECK(r.message.find("a campfire") != std::string::npos);
    r = refine("brew_healing");
    CHECK_FALSE(r.ok);
    CHECK(r.message.find("an alchemy table") != std::string::npos);

    placeNear("campfire", -1);
    placeNear("alchemy_table", 1);
    r = refine("cook_meat");
    CHECK_MESSAGE(r.ok, r.message);
    CHECK(inv->count("raw_meat") == 3);
    CHECK(inv->count("cooked_meat") == 6);
    r = refine("bake_apple");
    CHECK_MESSAGE(r.ok, r.message);
    CHECK(inv->count("apple") == 2);
    CHECK(inv->count("baked_apple") == 1);
    r = refine("brew_healing");
    CHECK_MESSAGE(r.ok, r.message);
    CHECK(inv->count("clay_vial") == 3);
    CHECK(inv->count("wildflower") == 6);
    CHECK(inv->count("minor_healing_potion") == 6);
    r = refine("brew_mana"); // learned from a scroll first (Stage 10; test_skills.cpp)
    CHECK_FALSE(r.ok);
    int scroll = -1;
    for (int i = 0; i < kInventorySlots; ++i)
        if (const auto* st = std::get_if<ItemStack>(&inv->at(i)); st && st->item == "recipe_mana_potion") scroll = i;
    REQUIRE(scroll >= 0);
    const u32 learn = a.sendAction(net::ActionKind::UseItem, {scroll});
    REQUIRE(h.pumpUntil(5.0, [&]
    { return a.result(learn).has_value(); }));
    REQUIRE_MESSAGE(a.result(learn)->ok, a.result(learn)->message);
    r = refine("brew_mana");
    CHECK_MESSAGE(r.ok, r.message);
    CHECK(inv->count("minor_mana_potion") == 2);
}
