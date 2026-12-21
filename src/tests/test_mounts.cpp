// Stage 15 milestone 9: mounts (docs/ITEMS_AND_CRAFTING.md#mounts): the Bridles and their riding
// statuses load and are checked, protocol v26 carries the mount, and over real ENet a player buys a
// Riding Horse from the Stablemaster (a `mounts` gold sink), summons it, rides faster, is seen
// riding, gets off, can't gather while riding, and a blow or an attack gets them off.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/net/ItemMessages.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

struct MountHarness
{
    vfs::AssetSystem assets;
    std::optional<GameContent> content;
    JobSystem jobs;
    std::unique_ptr<sim::GameServer> server;
    std::vector<std::unique_ptr<sim::BotClient>> bots;
    Clock::time_point start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;
    u16 port = 0;

    explicit MountHarness(u16 p)
        : port(p)
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        content = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(content, err);
        sim::GameServerConfig cfg;
        cfg.host.port = port;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content->contentHash;
        cfg.host.tickRate = 20;
        cfg.allowDebugSpawn = true;
        cfg.devCommands = true;
        cfg.noAggro = true;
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
    void settle(double seconds)
    {
        pumpUntil(seconds, []
        { return false; });
    }
    net::ActionResult act(sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints = {}, std::vector<std::string> strs = {})
    {
        const u32 id = b.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        return *b.result(id);
    }
};

int bagSlotOf(const Inventory& inv, std::string_view item)
{
    for (int i = 0; i < kInventorySlots; ++i)
        if (const auto* st = std::get_if<ItemStack>(&inv.at(i)); st && st->item == item) return i;
    return -1;
}

u32 seenMount(const sim::BotClient& watcher, net::NetId who)
{
    const net::EntityAppearance* a = watcher.appearanceOf(who);
    return a ? a->mount : 0u;
}

} // namespace

TEST_CASE("mounts: four Bridles with riding statuses; the Stablemaster, the stables, the Heroic drop and the faction reward; v26 carries the mount")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    const auto c = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(c, err);
    std::map<std::string, double> speed;
    for (const StackItemDef& i : c->items.items())
        if (i.mount)
        {
            CHECK(i.category == ItemCategory::Mount);
            CHECK(i.maxStack == 1);
            const StatusDef* s = c->combat.status(i.mount->status);
            REQUIRE(s);
            REQUIRE(s->mount);
            CHECK_FALSE(s->harmful);
            CHECK(s->duration >= 1.0e6);
            speed[i.id] = s->percent.at("move_speed");
        }
    CHECK(speed == std::map<std::string, double>{{"bridle_clockwork_strider", 0.8}, {"bridle_frost_charger", 1.0}, {"bridle_riding_horse", 0.6}, {"bridle_warhorse", 1.0}});
    CHECK(c->items.item("bridle_warhorse")->mount->level == 20);
    // The Stablemaster: 800 and 4 000 gold.
    const VendorDef* stable = c->items.vendor("stablemaster");
    REQUIRE(stable);
    REQUIRE(stable->sells.size() == 2);
    CHECK(stable->sells[0].item == "bridle_riding_horse");
    CHECK(stable->sells[0].price == 800);
    CHECK(stable->sells[1].item == "bridle_warhorse");
    CHECK(stable->sells[1].price == 4000);
    // The stables stand in towns, with him at the gate.
    const auto* st = c->stamps.find("stables");
    REQUIRE(st);
    CHECK(std::any_of(st->meta.markers.begin(), st->meta.markers.end(), [](const auto& m)
    { return m.type == StampMarkerType::NpcAnchor && m.tag == "stablemaster"; }));
    // The Frost Wight's Heroic can drop the Frost Charger; the Artificers sell a strider at Friendly.
    const LootTable* heroic = c->items.lootTable("frost_wight_heroic_mount");
    REQUIRE(heroic);
    CHECK(std::any_of(heroic->entries.begin(), heroic->entries.end(), [](const LootEntry& e)
    { return e.item == "bridle_frost_charger"; }));
    const VendorDef* art = c->items.vendor("artificer");
    REQUIRE(art);
    CHECK(std::any_of(art->sells.begin(), art->sells.end(), [](const VendorEntry& e)
    { return e.item == "bridle_clockwork_strider" && !e.needsTier.empty(); }));

    net::EntityAppearance a;
    a.id = 9;
    a.mount = ItemDatabase::hashId("warhorse");
    const auto d = net::decodeEntityAppearance(net::encode(a));
    REQUIRE(d);
    CHECK(d->mount == a.mount);
    CHECK(net::kProtocolVersion >= 26);
}

TEST_CASE("mounts: buy a Riding Horse, summon it, ride faster and be seen riding; get off; no gathering; a blow or an attack gets you off")
{
    MountHarness h(27369);
    auto& a = h.addBot("Rider", {30.5f, 2.5f});
    auto& b = h.addBot("Watcher", {32.5f, 2.5f});
    REQUIRE(h.pumpUntil(15.0, [&]
    { return a.connected() && b.connected() && a.self().maxHealth > 0 && b.self().maxHealth > 0; }));
    const net::NetId vendor = h.server->debugSpawnVendor("stablemaster", {30.5f, 4.5f});
    REQUIRE(vendor);
    h.settle(1.0);
    const i32 vid = static_cast<i32>(vendor);
    h.server->debugGiveGold(a.entityId(), 5000);
    REQUIRE(h.act(a, net::ActionKind::VendorOpen, {vid}).ok);

    // The Warhorse waits for level 20; the Riding Horse is 800, sunk as `mounts`.
    const auto war = h.act(a, net::ActionKind::VendorBuy, {vid, 1, 1});
    CHECK_FALSE(war.ok);
    CHECK(war.message.find("level 20") != std::string::npos);
    const u64 sunkBefore = h.server->goldLedger().total().sunk.contains("mounts") ? h.server->goldLedger().total().sunk.at("mounts") : 0;
    const auto bought = h.act(a, net::ActionKind::VendorBuy, {vid, 0, 1});
    REQUIRE_MESSAGE(bought.ok, bought.message);
    CHECK(h.server->goldOf(a.entityId()) == 4200);
    CHECK(h.server->goldLedger().total().sunk.at("mounts") == sunkBefore + 800);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return bagSlotOf(a.inventory(), "bridle_riding_horse") >= 0; }));
    const int bridle = bagSlotOf(a.inventory(), "bridle_riding_horse");

    // Summon: 2 s standing still, then riding at +60%, and the watcher sees it.
    const double walk = h.server->statsOf(a.entityId())->at("move_speed");
    const auto use = h.act(a, net::ActionKind::UseItem, {bridle});
    REQUIRE_MESSAGE(use.ok, use.message);
    CHECK_FALSE(h.server->mountOf(a.entityId()));
    REQUIRE(h.pumpUntil(4.0, [&]
    { return h.server->mountOf(a.entityId()) != nullptr; }));
    CHECK(h.server->mountOf(a.entityId())->id == "riding_horse");
    REQUIRE(h.pumpUntil(2.0, [&]
    { return h.server->combatantOf(a.entityId())->stats.at("move_speed") == doctest::Approx(walk * 1.6); }));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return seenMount(b, a.entityId()) == ItemDatabase::hashId("riding_horse") && seenMount(a, a.entityId()) == ItemDatabase::hashId("riding_horse"); }));

    // No gathering in the saddle.
    const glm::ivec3 below{30, static_cast<int>(std::floor(h.server->combatantOf(a.entityId())->position.y)) - 1, 2};
    const auto gather = h.act(a, net::ActionKind::GatherStart, {below.x, below.y, below.z});
    CHECK_FALSE(gather.ok);
    CHECK(gather.message.find("riding") != std::string::npos);

    // Using it again gets off at once.
    CHECK(h.act(a, net::ActionKind::UseItem, {bridle}).ok);
    CHECK_FALSE(h.server->mountOf(a.entityId()));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return seenMount(b, a.entityId()) == 0; }));
    CHECK(h.server->combatantOf(a.entityId())->stats.at("move_speed") == doctest::Approx(walk));

    // An attack gets you off.
    REQUIRE(h.act(a, net::ActionKind::UseItem, {bridle}).ok);
    REQUIRE(h.pumpUntil(4.0, [&]
    { return h.server->mountOf(a.entityId()) != nullptr; }));
    const net::NetId wolf = h.server->spawnCreature("wolf", h.server->combatantOf(a.entityId())->position + glm::vec3(3.0f, 0.0f, 0.0f));
    REQUIRE(wolf);
    h.server->debugHit(a.entityId(), wolf, 5.0);
    CHECK_FALSE(h.server->mountOf(a.entityId()));

    // In combat now: no summoning.
    const auto fighting = h.act(a, net::ActionKind::UseItem, {bridle});
    CHECK_FALSE(fighting.ok);
    CHECK(fighting.message.find("combat") != std::string::npos);

    // The watcher rides; a blow knocks them off.
    h.server->debugGiveGold(b.entityId(), 1000);
    REQUIRE(h.act(b, net::ActionKind::VendorOpen, {vid}).ok);
    REQUIRE(h.act(b, net::ActionKind::VendorBuy, {vid, 0, 1}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return bagSlotOf(b.inventory(), "bridle_riding_horse") >= 0; }));
    REQUIRE(h.act(b, net::ActionKind::UseItem, {bagSlotOf(b.inventory(), "bridle_riding_horse")}).ok);
    REQUIRE(h.pumpUntil(4.0, [&]
    { return h.server->mountOf(b.entityId()) != nullptr; }));
    h.server->setNoAggro(false);
    h.server->debugHit(wolf, b.entityId(), 5.0);
    CHECK_FALSE(h.server->mountOf(b.entityId()));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return seenMount(a, b.entityId()) == 0; }));
}
