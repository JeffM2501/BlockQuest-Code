// Gear durability (Stage 9; docs/ITEMS_AND_CRAFTING.md#durability): broken gear counts for
// nothing, repair costs, the wire and the save, and over real ENet wear on death, a piece breaking
// and a smith repairing it.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/items/Crafting.h"
#include "bq/net/ItemMessages.h"
#include "bq/net/SocialMessages.h"
#include "bq/persist/CharacterStore.h"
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
        cfg.devVendors = true;
        cfg.demoGear = true;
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
    net::ActionResult act(sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints = {})
    {
        const u32 id = b.sendAction(kind, std::move(ints), {});
        REQUIRE(pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        pumpUntil(0.15, []
        { return false; });
        return *b.result(id);
    }
};

GearInstance sword(i32 durability)
{
    GearInstance g;
    g.uid = 5;
    g.gear = "sword";
    g.parts = {{"blade", "blade", "iron"}, {"hilt", "hilt", "oak"}};
    g.durability = durability;
    return g;
}

} // namespace

TEST_CASE("durability: broken gear counts for nothing; repairs, the wire and the save")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    const auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    const ItemDatabase& db = content->items;
    CHECK(content->config.durability.enabled);
    CHECK(content->config.durability.deathLoss == 10);

    // Worn still works; broken gives nothing.
    Inventory inv;
    inv.set(kEquipBase, sword(30));
    const StatMap base{{"damage", 1.0}};
    const double worn = playerStats(base, inv, db).at("damage");
    CHECK(worn > 1.0);
    CHECK(inv.equipped().size() == 1);
    inv.set(kEquipBase, sword(0));
    CHECK(inv.equipped().empty());
    CHECK(playerStats(base, inv, db).at("damage") == doctest::Approx(1.0));
    CHECK(inv.gearAt(kEquipBase) != nullptr); // still worn, still visible
    CHECK(net::appearanceOf(1, inv, 0, 0.0f).slots.size() == 1);

    // Repair: value x lost share x rate, at least 1, nothing when whole.
    CHECK(repairCost(db, sword(kMaxDurability), 0.25) == 0);
    const u32 value = itemValue(db, sword(kMaxDurability));
    CHECK(repairCost(db, sword(0), 0.25) == static_cast<u32>(std::ceil(value * 0.25)));
    CHECK(repairCost(db, sword(50), 0.25) == static_cast<u32>(std::ceil(value * 0.5 * 0.25)));
    CHECK(repairCost(db, sword(99), 0.01) == 1);

    // The wire carries it; out of range is refused.
    net::InventoryUpdate up;
    up.slots = {{kEquipBase, sword(37)}};
    const auto d = net::decodeInventoryUpdate(net::encode(up));
    REQUIRE(d);
    CHECK(std::get<GearInstance>(d->slots[0].content).durability == 37);
    auto bytes = net::encode(up);
    bytes.back() = 101; // the durability byte comes last
    CHECK_FALSE(net::decodeInventoryUpdate(bytes));
    net::VendorStock vs;
    vs.vendor = 3;
    vs.name = "Smith";
    vs.repairRate = 0.25f;
    const auto dv = net::decodeVendorStock(net::encode(vs));
    REQUIRE(dv);
    CHECK(dv->repairRate == doctest::Approx(0.25f));

    // The save keeps it (inventory.durability, schema v5).
    persist::Database pdb;
    REQUIRE(pdb.open(":memory:"));
    REQUIRE(persist::store::migrate(pdb));
    REQUIRE(persist::store::upsertAccount(pdb, {"wearer", "Wearer", "", "", 0, 0}));
    persist::CharacterRecord c;
    c.inventorySaved = true;
    c.inventory = {{kEquipBase, sword(12)}, {kBankBase + 3, sword(0)}};
    const persist::store::SaveRow row{"wearer", c, true};
    REQUIRE(persist::store::saveCharacters(pdb, std::span(&row, 1)));
    const auto back = persist::store::loadCharacter(pdb, "wearer");
    REQUIRE(back);
    REQUIRE(back->inventory.size() == 2);
    CHECK(std::get<GearInstance>(back->inventory[0].second).durability == 12);
    CHECK(std::get<GearInstance>(back->inventory[1].second).durability == 0);
}

TEST_CASE("durability over the network: deaths wear gear, broken gear stops counting, a smith repairs it")
{
    Harness h(27294);
    auto& a = h.addBot("Wearer", {-6.5f, 2.5f}); // the dev trader (who repairs) stands at (-6.5, 4.5)
    REQUIRE(h.pumpUntil(20.0, [&]
    { return a.connected() && a.character() && a.haveInventory() && h.server->vendors().size() == 3; }));
    net::NetId trader = 0;
    for (net::NetId v : h.server->vendors())
        if (const sim::Combatant* c = h.server->combatantOf(v); c && std::abs(c->position.x + 6.5f) < 0.6f) trader = v;
    REQUIRE(trader);
    h.pumpUntil(1.0, []
    { return false; });
    const net::NetId me = a.entityId();
    Inventory* inv = h.server->inventoryOf(me);
    REQUIRE(inv);
    REQUIRE(inv->gearAt(kEquipBase)); // demo gear: a weapon
    const double fullDamage = h.server->statsOf(me)->at("damage");

    // A death takes 10 from every equipped piece.
    h.server->debugKill(me, 0);
    h.pumpUntil(0.3, []
    { return false; });
    CHECK(inv->gearAt(kEquipBase)->durability == kMaxDurability - 10);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return std::get_if<GearInstance>(&a.inventory().at(kEquipBase)) && std::get<GearInstance>(a.inventory().at(kEquipBase)).durability == 90; }));
    REQUIRE(h.act(a, net::ActionKind::Respawn).ok);
    CHECK(h.server->statsOf(me)->at("damage") == doctest::Approx(fullDamage)); // worn still works

    // Nearly worn out: the next death breaks it, and its stats go.
    GearInstance weak = *inv->gearAt(kEquipBase);
    weak.durability = 5;
    inv->set(kEquipBase, weak);
    h.pumpUntil(0.3, []
    { return false; });
    h.server->debugKill(me, 0);
    h.pumpUntil(0.5, []
    { return false; });
    CHECK(inv->gearAt(kEquipBase)->broken());
    REQUIRE(h.act(a, net::ActionKind::Respawn).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return h.server->statsOf(me)->at("damage") < fullDamage - 0.5; }));

    // Repairs at the trader (who repairs), for gold, everything at once. Back next to them first:
    // respawning put us at the spawn point.
    h.server->debugTeleport(me, h.server->combatantOf(trader)->position + glm::vec3(0.0f, 0.0f, -2.0f));
    h.pumpUntil(0.5, []
    { return false; });
    h.server->debugGiveGold(me, 5000);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() >= 5000; }));
    const u64 before = a.gold();
    const auto r = h.act(a, net::ActionKind::VendorRepair, {static_cast<i32>(trader), -1});
    REQUIRE_MESSAGE(r.ok, r.message);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.gold() < before; }));
    for (int i = 0; i < kEquipSlots; ++i)
        if (const GearInstance* g = inv->gearAt(kEquipBase + i)) CHECK(g->durability == kMaxDurability);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return h.server->statsOf(me)->at("damage") == doctest::Approx(fullDamage); }));
    CHECK_FALSE(h.act(a, net::ActionKind::VendorRepair, {static_cast<i32>(trader), -1}).ok); // nothing to do
    REQUIRE(a.vendor().has_value());
    CHECK(a.vendor()->repairRate == doctest::Approx(0.25f));
}
