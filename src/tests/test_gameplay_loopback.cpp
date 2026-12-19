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

int findSlot(const Inventory& inv, const std::string& item, const std::string& variant = {})
{
    for (int i = 0; i < kInventorySlots; ++i)
        if (const auto* s = std::get_if<ItemStack>(&inv.at(i)); s && s->item == item && s->variant == variant) return i;
    return -1;
}

int findGear(const Inventory& inv, const std::string& gear)
{
    for (int i = 0; i < kInventorySlots; ++i)
        if (const auto* g = std::get_if<GearInstance>(&inv.at(i)); g && g->gear == gear) return i;
    return -1;
}

} // namespace

TEST_CASE("Loopback gameplay: craft, equip and affix; stats and appearance replicate")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);

    JobSystem jobs;
    sim::GameServerConfig cfg;
    cfg.host.port = 27217;
    cfg.host.bindLoopbackOnly = true;
    cfg.host.contentHash = content->contentHash;
    cfg.host.tickRate = 20;
    cfg.allowDebugSpawn = true;
    cfg.vfs = &assets.vfs;
    cfg.starterKit = sim::demoStarterKit();
    cfg.skillGates = false; // iron ingots and blades at skill level 1 (requirements: test_skills.cpp)
    sim::GameServer server(*content, 1337, jobs, cfg);
    REQUIRE(server.start());

    std::vector<std::unique_ptr<sim::BotClient>> bots;
    for (int i = 0; i < 2; ++i)
    {
        sim::BotConfig b;
        b.port = 27217;
        b.name = i == 0 ? "crafter" : "watcher";
        b.contentHash = content->contentHash;
        b.streamRadius = 3;
        b.stationary = true;
        b.spawn = {static_cast<float>(i) * 3.0f + 0.5f, 0.5f};
        bots.push_back(std::make_unique<sim::BotClient>(b));
        REQUIRE(bots.back()->start());
    }
    sim::BotClient& a = *bots[0];
    sim::BotClient& b = *bots[1];

    const auto start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;
    auto pumpUntil = [&](double timeout, const std::function<bool()>& done)
    {
        const double until = secondsSince(start) + timeout;
        while (secondsSince(start) < until)
        {
            const double now = secondsSince(start);
            server.service(now, tick);
            if (now >= nextTick)
            {
                server.tick(tick++, now);
                nextTick += 0.05;
            }
            for (auto& bot : bots) bot->update(now);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    };
    // Send an action and wait for its result; also wait one more round trip so the inventory
    // delta (sent after the result in the same tick) has arrived.
    auto act = [&](net::ActionKind kind, std::vector<i32> ints, std::vector<std::string> strs) -> net::ActionResult
    {
        const u32 id = a.sendAction(kind, std::move(ints), std::move(strs));
        net::ActionResult r;
        REQUIRE(pumpUntil(5.0, [&]
        { return a.result(id).has_value(); }));
        r = *a.result(id);
        pumpUntil(0.15, []
        {
            return false;
        });
        return r;
    };

    REQUIRE(pumpUntil(10.0, [&]
    { return a.connected() && b.connected() && a.haveInventory() && b.knows(a.entityId()); }));
    // The server generates columns on worker threads (slow in Debug): wait until ours exists before editing it.
    REQUIRE(pumpUntil(20.0, [&]
    { return server.world().columnReadyAt(a.position().x, a.position().z); }));
    CHECK(a.inventory().count("oak_log") == 16);
    CHECK(a.playerStats().at("move_speed") == doctest::Approx(1.0));
    const net::NetId aid = a.entityId();

    // Hand crafting works anywhere; station recipes need the station nearby.
    auto r = act(net::ActionKind::Refine, {}, {"oak_planks"});
    CHECK_MESSAGE(r.ok, r.message);
    CHECK(a.inventory().count("planks") == 4);
    r = act(net::ActionKind::CraftPart, {}, {"hilt", "oak"});
    CHECK_FALSE(r.ok);
    CHECK(r.message.find("workbench") != std::string::npos);

    // Put stations next to the crafter (prop placement arrives with gathering).
    const glm::vec3 pa = a.position();
    const auto placeNear = [&](const char* block, int dx)
    {
        const i32 x = static_cast<i32>(std::floor(pa.x)) + dx, z = static_cast<i32>(std::floor(pa.z)) + 1;
        const i32 y = static_cast<i32>(std::floor(pa.y));
        REQUIRE(server.world().setVoxel(x, y, z, Voxel::make(*content->blockRegistry.find(block))));
    };
    placeNear("workbench", -1);
    placeNear("forge", 0);
    placeNear("runeforge", 1);

    // Iron sword: 3 ingots for the blade, oak hilt.
    for (int i = 0; i < 3; ++i) CHECK(act(net::ActionKind::Refine, {}, {"smelt_iron"}).ok);
    CHECK(a.inventory().count("iron_ingot") == 3);
    CHECK(act(net::ActionKind::CraftPart, {}, {"blade", "iron"}).ok);
    CHECK(act(net::ActionKind::CraftPart, {}, {"hilt", "oak"}).ok);
    r = act(net::ActionKind::Assemble, {findSlot(a.inventory(), "blade", "iron"), findSlot(a.inventory(), "hilt", "oak"), -1}, {"sword"});
    CHECK_MESSAGE(r.ok, r.message);
    const int sword = findGear(a.inventory(), "sword");
    REQUIRE(sword >= 0);
    CHECK(act(net::ActionKind::Equip, {sword}, {}).ok);
    CHECK(a.inventory().gearAt(kEquipBase) != nullptr);
    CHECK(a.playerStats().at("damage") == doctest::Approx(1.0 + 9.8));

    // The watcher sees the sword on the crafter.
    REQUIRE(pumpUntil(3.0, [&]
    { return b.appearanceOf(aid) && !b.appearanceOf(aid)->slots.empty(); }));
    CHECK(b.appearanceOf(aid)->slots[0].gear == ItemDatabase::hashId("sword"));
    CHECK(b.appearanceOf(aid)->slots[0].parts[0].material == ItemDatabase::hashId("iron"));

    // Leather boots with Swift: faster movement for the crafter (server and its own stats).
    CHECK(act(net::ActionKind::Refine, {}, {"leather"}).ok);
    CHECK(act(net::ActionKind::Refine, {}, {"leather"}).ok);
    CHECK(act(net::ActionKind::CraftPart, {}, {"boot_soles", "leather"}).ok);
    CHECK(act(net::ActionKind::Assemble, {findSlot(a.inventory(), "boot_soles", "leather"), -1}, {"boots"}).ok);
    CHECK(act(net::ActionKind::Equip, {findGear(a.inventory(), "boots")}, {}).ok);
    const int bootsRef = kEquipBase + equipIndexFor(EquipSlot::Boots);
    r = act(net::ActionKind::Affix, {bootsRef, findSlot(a.inventory(), "rune_swift")}, {});
    CHECK_MESSAGE(r.ok, r.message);
    CHECK(a.inventory().count("rune_swift") == 0);
    CHECK(a.playerStats().at("move_speed") == doctest::Approx(1.05 * 1.12).epsilon(0.001));
    REQUIRE(server.statsOf(aid));
    CHECK(server.statsOf(aid)->at("move_speed") == doctest::Approx(1.05 * 1.12));

    // Glowing sword: the appearance carries the light.
    r = act(net::ActionKind::Affix, {kEquipBase, findSlot(a.inventory(), "rune_glowing")}, {});
    CHECK_MESSAGE(r.ok, r.message);
    REQUIRE(pumpUntil(3.0, [&]
    { return b.appearanceOf(aid) && b.appearanceOf(aid)->light != 0; }));
    CHECK(b.appearanceOf(aid)->lightRadius == doctest::Approx(6.0));

    // Multi-quantity crafting (Refine + CraftPart), and atomic rejection when asking for too many.
    const u32 logsBefore = a.inventory().count("oak_log");
    const u32 planksBefore = a.inventory().count("planks");
    r = act(net::ActionKind::Refine, {3}, {"oak_planks"});
    CHECK_MESSAGE(r.ok, r.message);
    CHECK(a.inventory().count("oak_log") == logsBefore - 3);
    CHECK(a.inventory().count("planks") >= planksBefore + 12);
    r = act(net::ActionKind::CraftPart, {2}, {"hilt", "oak"});
    CHECK_MESSAGE(r.ok, r.message);
    CHECK(a.inventory().count("hilt", "oak") >= 2);
    const u32 logsAfter = a.inventory().count("oak_log");
    CHECK_FALSE(act(net::ActionKind::Refine, {999}, {"oak_planks"}).ok);
    CHECK(a.inventory().count("oak_log") == logsAfter);

    // Bad requests fail cleanly and change nothing.
    const u32 before = a.inventory().count("coal");
    CHECK_FALSE(act(net::ActionKind::Move, {0, 99, 0}, {}).ok);
    CHECK_FALSE(act(net::ActionKind::Refine, {}, {"no_such_recipe"}).ok);
    CHECK_FALSE(act(net::ActionKind::Assemble, {0, 0}, {"sword"}).ok);
    CHECK(a.inventory().count("coal") == before);
    // The server's copy matches the client's mirror.
    REQUIRE(server.inventoryOf(aid));
    for (int i = 0; i < kInventorySlots; ++i) CHECK(server.inventoryOf(aid)->at(i) == a.inventory().at(i));

    for (auto& bot : bots) bot->stop();
    pumpUntil(0.3, []
    {
        return false;
    });
    server.shutdown();
}
