#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/worldgen/Noise.h"
#include "bq/worldgen/WorldGenerator.h"

#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

struct Loaded
{
    vfs::AssetSystem assets;
    std::optional<GameContent> content;
    Loaded()
    {
        if (!vfs::initAssetSystem(assets, CommandLine{})) return;
        std::string err;
        content = loadGameContent(assets.vfs, &err);
        if (!content) MESSAGE(err);
    }
};

Loaded& loaded()
{
    static Loaded l;
    return l;
}

} // namespace

TEST_CASE("gather: node blocks and features are defined and generated deterministically")
{
    auto& l = loaded();
    REQUIRE(l.content);
    const GameContent& c = *l.content;
    const auto& reg = c.blockRegistry;
    for (const char* n : {"copper_ore", "iron_ore", "coal_ore", "clay", "log", "pine_log", "flax_plant", "wildflower", "amethyst_cluster"})
    {
        const auto id = reg.find(n);
        REQUIRE_MESSAGE(id, n);
        CHECK_MESSAGE(reg.def(*id).gather.has_value(), n);
    }
    CHECK(reg.def(*reg.find("iron_ore")).gather->toolRequired);
    CHECK(reg.def(*reg.find("log")).gather->depleted == "stripped_log");
    CHECK(reg.def(*reg.find("chest")).loot->opened == "chest_open");
    CHECK(c.items.lootTable("poi_chest") != nullptr);
    CHECK(c.worldgen.features.size() >= 7);
    CHECK(c.worldgen.lootChestId == *reg.find("chest"));

    // Generate a patch of world twice: identical, and with resources in it.
    WorldGenerator a(4242, c.worldgen, reg, c.stamps), b(4242, c.worldgen, reg, c.stamps);
    std::map<std::string, int> counts;
    int foliage = 0;
    bool same = true;
    for (i32 cz = -6; cz < 6; ++cz)
        for (i32 cx = -6; cx < 6; ++cx)
        {
            const auto ca = a.generateColumn({cx, cz});
            const auto cb = b.generateColumn({cx, cz});
            for (size_t r = 0; r < ca.size(); ++r)
            {
                same &= ca[r].contentHash() == cb[r].contentHash();
                for (i32 y = 0; y < kChunkSize; ++y)
                    for (i32 z = 0; z < kChunkSize; ++z)
                        for (i32 x = 0; x < kChunkSize; ++x)
                        {
                            const Voxel v = ca[r].get(x, y, z);
                            if (!v.isEmpty() && reg.def(v.material()).gather) ++counts[reg.def(v.material()).name];
                            if (!v.isEmpty() && reg.def(v.material()).replaceable) ++foliage;
                        }
            }
        }
    CHECK(same);
    for (const auto& [name, n] : counts) MESSAGE(name << ": " << n);
    // A feature can never place more blocks than columns that pass its density test.
    for (const auto& f : c.worldgen.features)
    {
        int attempts = 0;
        for (i32 z = -6 * kChunkSize; z < 6 * kChunkSize; ++z)
            for (i32 x = -6 * kChunkSize; x < 6 * kChunkSize; ++x)
                attempts += gen::hashToUnit(gen::mix64(gen::hashCoords(gen::subSeed(4242, 0xFEA7), x, z) ^ f.salt)) < f.density ? 1 : 0;
        CHECK_MESSAGE(counts[reg.def(f.blockId).name] <= attempts + (f.block == "log" ? 100000 : 0), f.name << " attempts " << attempts);
    }
    CHECK(counts["log"] + counts["pine_log"] > 0);
    CHECK(counts["wildflower"] > 0);
    MESSAGE("decorative foliage: " << foliage);
    CHECK(foliage > 1000); // grass, ferns, flowers, cacti across 144 columns
    for (size_t id = 1; id < reg.size(); ++id)
        if (reg.def(static_cast<MaterialId>(id)).replaceable) CHECK_FALSE(reg.solid(static_cast<MaterialId>(id)));
    CHECK(counts["copper_ore"] + counts["coal_ore"] + counts["iron_ore"] > 0);
}

TEST_CASE("Loopback gathering: deplete, replicate, regrow; tools; chests; props")
{
    auto& l = loaded();
    REQUIRE(l.content);
    const GameContent& content = *l.content;
    const auto& reg = content.blockRegistry;

    JobSystem jobs;
    sim::GameServerConfig cfg;
    cfg.host.port = 27218;
    cfg.host.bindLoopbackOnly = true;
    cfg.host.contentHash = content.contentHash;
    cfg.host.tickRate = 20;
    cfg.allowDebugSpawn = true;
    cfg.vfs = &l.assets.vfs;
    cfg.starterKit = sim::demoStarterKit();
    cfg.timerScale = 0.005; // 240 s regrow -> 1.2 s
    cfg.skillGates = false; // iron at skill level 1 (requirements: test_skills.cpp)
    sim::GameServer server(content, 777, jobs, cfg);
    REQUIRE(server.start());

    std::vector<std::unique_ptr<sim::BotClient>> bots;
    for (int i = 0; i < 2; ++i)
    {
        sim::BotConfig b;
        b.port = 27218;
        b.name = i == 0 ? "gatherer" : "neighbour";
        b.contentHash = content.contentHash;
        b.streamRadius = 3;
        b.stationary = true;
        b.spawn = {static_cast<float>(i) * 3.0f + 0.5f, 0.5f};
        bots.push_back(std::make_unique<sim::BotClient>(b));
        REQUIRE(bots.back()->start());
    }
    sim::BotClient& a = *bots[0];
    sim::BotClient& nb = *bots[1];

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
    auto act = [&](sim::BotClient& who, net::ActionKind kind, std::vector<i32> ints)
    {
        const u32 id = who.sendAction(kind, std::move(ints));
        REQUIRE(pumpUntil(5.0, [&]
        { return who.result(id).has_value(); }));
        pumpUntil(0.15, []
        {
            return false;
        });
        return *who.result(id);
    };

    REQUIRE(pumpUntil(10.0, [&]
    { return a.connected() && nb.connected() && a.haveInventory() && nb.haveInventory(); }));
    // The server generates columns on worker threads (slow in Debug): wait until ours exists before editing it.
    REQUIRE(pumpUntil(20.0, [&]
    { return server.world().columnReadyAt(a.position().x, a.position().z); }));
    // Let both clients receive their columns so BlockUpdates have somewhere to go.
    pumpUntil(1.5, []
    {
        return false;
    });
    const glm::vec3 pa = a.position();
    const i32 fx = static_cast<i32>(std::floor(pa.x)), fy = static_cast<i32>(std::floor(pa.y)), fz = static_cast<i32>(std::floor(pa.z));
    auto set = [&](glm::ivec3 c, const char* block)
    { REQUIRE(server.world().setVoxel(c.x, c.y, c.z, Voxel::make(*reg.find(block)))); };
    auto at = [&](glm::ivec3 c)
    { return server.world().voxelAt(c.x, c.y, c.z); };

    // ---- copper ore by hand: depletes to stone, both clients get the BlockUpdate, then it regrows.
    const glm::ivec3 ore{fx + 1, fy, fz - 1};
    set(ore, "copper_ore");
    auto r = act(a, net::ActionKind::GatherStart, {ore.x, ore.y, ore.z});
    CHECK_MESSAGE(r.ok, r.message);
    const u32 copperBefore = a.inventory().count("copper_ore");
    REQUIRE(pumpUntil(6.0, [&]
    { return a.inventory().count("copper_ore") > copperBefore; }));
    CHECK(a.inventory().count("copper_ore") - copperBefore >= 1);
    // A shared node (Stage 10; 60 s here 0.3 s) stands a little while, then goes to stone.
    REQUIRE(pumpUntil(3.0, [&]
    { return at(ore).material() == *reg.find("stone"); }));
    auto sawUpdate = [&](sim::BotClient& who, glm::ivec3 c, const char* block)
    {
        for (const auto& u : who.blockUpdates())
            if (u.x == c.x && u.y == c.y && u.z == c.z && Voxel{u.voxel}.material() == *reg.find(block)) return true;
        return false;
    };
    REQUIRE(pumpUntil(2.0, [&]
    { return sawUpdate(a, ore, "stone") && sawUpdate(nb, ore, "stone"); }));
    REQUIRE(pumpUntil(4.0, [&]
    { return at(ore).material() == *reg.find("copper_ore"); })); // regrown
    REQUIRE(pumpUntil(2.0, [&]
    { return sawUpdate(nb, ore, "copper_ore"); }));

    // ---- iron needs a pickaxe; with one equipped it works (and goes faster).
    const glm::ivec3 iron{fx - 1, fy, fz - 1};
    set(iron, "iron_ore");
    r = act(a, net::ActionKind::GatherStart, {iron.x, iron.y, iron.z});
    CHECK_FALSE(r.ok);
    CHECK(r.message.find("pickaxe") != std::string::npos);
    {
        GearInstance pick;
        pick.uid = 900;
        pick.gear = "pickaxe";
        pick.parts = {{"head", "pick_head", "copper"}, {"haft", "haft", "oak"}};
        server.inventoryOf(a.entityId())->set(35, pick);
        pumpUntil(0.2, []
        {
            return false;
        });
        CHECK(act(a, net::ActionKind::Equip, {35}).ok);
    }
    r = act(a, net::ActionKind::GatherStart, {iron.x, iron.y, iron.z});
    CHECK_MESSAGE(r.ok, r.message);
    REQUIRE(pumpUntil(4.0, [&]
    { return a.inventory().count("iron_ore") > 24; })); // starter kit has 24

    // ---- out of reach / not a node / walking away cancels.
    CHECK_FALSE(act(a, net::ActionKind::GatherStart, {fx + 20, fy, fz}).ok);
    CHECK_FALSE(act(a, net::ActionKind::GatherStart, {fx, fy - 1, fz}).ok); // plain ground
    // Someone else depleting the node mid-gather cancels it.
    const glm::ivec3 coal{fx + 1, fy + 1, fz - 1};
    set(coal, "coal_ore");
    CHECK(act(a, net::ActionKind::GatherStart, {coal.x, coal.y, coal.z}).ok);
    server.world().setVoxel(coal.x, coal.y, coal.z, Voxel::air());
    const u32 coalBefore = a.inventory().count("coal");
    pumpUntil(2.0, []
    {
        return false;
    });
    CHECK(a.inventory().count("coal") == coalBefore);

    // ---- loot chest: rolls items, becomes chest_open, refills.
    const glm::ivec3 chest{fx, fy, fz + 2};
    set(chest, "chest");
    r = act(a, net::ActionKind::UseBlock, {chest.x, chest.y, chest.z});
    CHECK_MESSAGE(r.ok, r.message);
    CHECK(r.message.find("Looted") != std::string::npos);
    CHECK(at(chest).material() == *reg.find("chest_open"));
    CHECK_FALSE(act(a, net::ActionKind::UseBlock, {chest.x, chest.y, chest.z}).ok); // already open
    REQUIRE(pumpUntil(5.0, [&]
    { return at(chest).material() == *reg.find("chest"); }));

    // ---- loot chest dialog (autoLoot = 0): chest stays closed until emptied via LootAll/LootTake
    r = act(a, net::ActionKind::UseBlock, {chest.x, chest.y, chest.z, 0});
    CHECK_MESSAGE(r.ok, r.message);
    CHECK(at(chest).material() == *reg.find("chest"));
    r = act(a, net::ActionKind::LootAll, {});
    CHECK_MESSAGE(r.ok, r.message);
    CHECK(at(chest).material() == *reg.find("chest_open"));
    REQUIRE(pumpUntil(5.0, [&]
    { return at(chest).material() == *reg.find("chest"); }));

    // ---- gate: E opens it (walk-through), E closes it; left open, it closes by itself, but
    // not on someone standing in it.
    const glm::ivec3 gate{fx + 1, fy, fz + 2};
    REQUIRE(server.debugSetVoxel(sim::GameServer::kOverworld, gate, Voxel::make(*reg.find("gate")))); // clients hear of it
    pumpUntil(0.2, []
    {
        return false;
    });
    CHECK(reg.solid(at(gate).material()));
    // (The test's timers run 200 times fast: the 8 s it stays open is 0.04 s.)
    r = act(a, net::ActionKind::UseBlock, {gate.x, gate.y, gate.z});
    CHECK_MESSAGE(r.ok, r.message);
    REQUIRE(pumpUntil(2.0, [&]
    { return sawUpdate(a, gate, "gate_open"); }));
    CHECK_FALSE(reg.solid(*reg.find("gate_open")));
    REQUIRE(pumpUntil(2.0, [&]
    { return at(gate).material() == *reg.find("gate"); })); // closed by itself
    set(gate, "gate_open");
    CHECK(act(a, net::ActionKind::UseBlock, {gate.x, gate.y, gate.z}).ok);
    CHECK(at(gate).material() == *reg.find("gate"));
    {
        const glm::vec3 feet = a.position();
        const glm::ivec3 mine{static_cast<i32>(std::floor(feet.x)), static_cast<i32>(std::floor(feet.y + 0.1f)), static_cast<i32>(std::floor(feet.z))};
        set(mine, "gate_open");
        r = act(a, net::ActionKind::UseBlock, {mine.x, mine.y, mine.z});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "Someone is in the way");
        CHECK(at(mine).material() == *reg.find("gate_open"));
        server.world().setVoxel(mine.x, mine.y, mine.z, Voxel::air());
    }

    // ---- door: 2-block-tall model block; E on either half opens/closes both, keeps orientation,
    // and won't close on someone standing in the doorway.
    const glm::ivec3 doorBot{fx + 2, fy, fz + 2};
    const glm::ivec3 doorTop{fx + 2, fy + 1, fz + 2};
    REQUIRE(server.debugSetVoxel(sim::GameServer::kOverworld, doorBot, Voxel::make(*reg.find("door"), VoxelShape::Full, HeightLevel::Full, Orientation::East)));
    REQUIRE(server.debugSetVoxel(sim::GameServer::kOverworld, doorTop, Voxel::make(*reg.find("door_top"), VoxelShape::Full, HeightLevel::Full, Orientation::East)));
    pumpUntil(0.5, []
    {
        return false;
    });
    CHECK(reg.solid(at(doorBot).material()));
    CHECK(reg.solid(at(doorTop).material()));
    CHECK(reg.def(*reg.find("door")).render == BlockRender::Model);
    CHECK(reg.def(*reg.find("door")).model == "props/door");
    CHECK(reg.def(*reg.find("door_open")).model == "props/door_open");
    r = act(a, net::ActionKind::UseBlock, {doorBot.x, doorBot.y, doorBot.z});
    CHECK_MESSAGE(r.ok, r.message);
    CHECK(reg.def(at(doorBot).material()).name == "door_open");
    CHECK(reg.def(at(doorTop).material()).name == "door_top_open");
    REQUIRE(pumpUntil(2.0, [&]
    { return sawUpdate(a, doorBot, "door_open") && sawUpdate(a, doorTop, "door_top_open"); }));
    CHECK_FALSE(reg.solid(at(doorBot).material()));
    CHECK_FALSE(reg.solid(at(doorTop).material()));
    CHECK(at(doorBot).orientation() == Orientation::East);
    CHECK(at(doorTop).orientation() == Orientation::East);
    r = act(a, net::ActionKind::UseBlock, {doorTop.x, doorTop.y, doorTop.z});
    CHECK_MESSAGE(r.ok, r.message);
    REQUIRE(pumpUntil(2.0, [&]
    { return sawUpdate(a, doorBot, "door") && sawUpdate(a, doorTop, "door_top"); }));
    CHECK(reg.solid(at(doorBot).material()));
    CHECK(reg.solid(at(doorTop).material()));
    CHECK(at(doorBot).orientation() == Orientation::East);
    CHECK(at(doorTop).orientation() == Orientation::East);
    {
        const glm::vec3 feet = a.position();
        const glm::ivec3 mine{static_cast<i32>(std::floor(feet.x)), static_cast<i32>(std::floor(feet.y + 0.1f)), static_cast<i32>(std::floor(feet.z))};
        const glm::ivec3 mineTop{mine.x, mine.y + 1, mine.z};
        set(mine, "door_open");
        set(mineTop, "door_top_open");
        r = act(a, net::ActionKind::UseBlock, {mineTop.x, mineTop.y, mineTop.z});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "Someone is in the way");
        CHECK(at(mine).material() == *reg.find("door_open"));
        CHECK(at(mineTop).material() == *reg.find("door_top_open"));
        server.world().setVoxel(mine.x, mine.y, mine.z, Voxel::air());
        server.world().setVoxel(mineTop.x, mineTop.y, mineTop.z, Voxel::air());
    }

    // ---- props: place the starter workbench on solid ground, pickup rules.
    const int wbSlot = [&]
    {
        for (int i = 0; i < kInventorySlots; ++i)
            if (const auto* s = std::get_if<ItemStack>(&a.inventory().at(i)); s && s->item == "workbench") return i;
        return -1;
    }();
    REQUIRE(wbSlot >= 0);
    // Find an air cell on solid ground next to the gatherer.
    glm::ivec3 spot{fx - 2, fy, fz + 1};
    set({spot.x, spot.y - 1, spot.z}, "stone");
    server.world().setVoxel(spot.x, spot.y, spot.z, Voxel::air());
    CHECK_FALSE(act(a, net::ActionKind::PlaceProp, {wbSlot, spot.x, spot.y + 3, spot.z}).ok); // floating
    r = act(a, net::ActionKind::PlaceProp, {wbSlot, spot.x, spot.y, spot.z});
    CHECK_MESSAGE(r.ok, r.message);
    CHECK(at(spot).material() == *reg.find("workbench"));
    CHECK(a.inventory().count("workbench") == 0);
    REQUIRE(pumpUntil(2.0, [&]
    { return sawUpdate(nb, spot, "workbench"); }));
    r = act(nb, net::ActionKind::PickupProp, {spot.x, spot.y, spot.z});
    CHECK_FALSE(r.ok); // not theirs
    CHECK(r.message.find("gatherer") != std::string::npos);
    CHECK(act(a, net::ActionKind::PickupProp, {spot.x, spot.y, spot.z}).ok);
    CHECK(a.inventory().count("workbench") == 1);
    CHECK(at(spot).isEmpty());

    // ---- on partial-height ground the prop takes the partial's place (aimed at the cell above,
    // as the client sends it); picking it up puts the ground back.
    const glm::ivec3 slab{fx - 2, fy, fz - 1};
    set({slab.x, slab.y - 1, slab.z}, "stone");
    const Voxel half = Voxel::make(*reg.find("grass"), VoxelShape::Partial, HeightLevel::Half);
    REQUIRE(server.world().setVoxel(slab.x, slab.y, slab.z, half));
    server.world().setVoxel(slab.x, slab.y + 1, slab.z, Voxel::air());
    r = act(a, net::ActionKind::PlaceProp, {wbSlot, slab.x, slab.y + 1, slab.z});
    CHECK_MESSAGE(r.ok, r.message);
    CHECK(at(slab).material() == *reg.find("workbench"));
    CHECK(at({slab.x, slab.y + 1, slab.z}).isEmpty());
    CHECK(act(a, net::ActionKind::PickupProp, {slab.x, slab.y, slab.z}).ok);
    CHECK(at(slab) == half);

    for (auto& bot : bots) bot->stop();
    pumpUntil(0.3, []
    {
        return false;
    });
    server.shutdown();
}

TEST_CASE("Play-test stations: a joining player finds a workbench, forge, runeforge, campfire and alchemy table ahead")
{
    static Loaded l;
    REQUIRE(l.content);
    const GameContent& content = *l.content;
    const auto& reg = content.blockRegistry;

    JobSystem jobs;
    sim::GameServerConfig cfg;
    cfg.host.port = 27219;
    cfg.host.bindLoopbackOnly = true;
    cfg.host.contentHash = content.contentHash;
    cfg.host.tickRate = 20;
    cfg.allowDebugSpawn = true;
    cfg.vfs = &l.assets.vfs;
    cfg.spawnStations = true;
    sim::GameServer server(content, 4242, jobs, cfg);
    REQUIRE(server.start());

    sim::BotConfig b;
    b.port = 27219;
    b.name = "tester";
    b.contentHash = content.contentHash;
    b.streamRadius = 3;
    b.stationary = true;
    b.spawn = {200.5f, -150.5f};
    sim::BotClient bot(b);
    REQUIRE(bot.start());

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
            bot.update(now);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    };
    // Each station, within 4 cells of where the player stands (crafting reach).
    auto stationNear = [&](const char* block)
    {
        const glm::vec3 p = bot.position();
        const auto id = *reg.find(block);
        for (i32 y = static_cast<i32>(std::floor(p.y)) - 4; y <= static_cast<i32>(std::floor(p.y)) + 5; ++y)
            for (i32 z = static_cast<i32>(std::floor(p.z)) - 4; z <= static_cast<i32>(std::floor(p.z)) + 4; ++z)
                for (i32 x = static_cast<i32>(std::floor(p.x)) - 4; x <= static_cast<i32>(std::floor(p.x)) + 4; ++x)
                    if (server.world().voxelAt(x, y, z).material() == id) return true;
        return false;
    };
    REQUIRE(pumpUntil(10.0, [&]
    { return bot.connected(); }));
    CHECK(pumpUntil(25.0, [&]
    { return stationNear("workbench") && stationNear("forge") && stationNear("runeforge") && stationNear("campfire") && stationNear("alchemy_table"); }));

    bot.stop();
    pumpUntil(0.3, []
    {
        return false;
    });
    server.shutdown();
}
