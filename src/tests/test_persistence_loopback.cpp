// Stage 6A: progress survives a server restart (docs/PERSISTENCE.md). Real ENet bots against a
// GameServer that is shut down and rebuilt on the same data folder.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <glm/geometric.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

constexpr u16 kPort = 27240;

struct Rig
{
    vfs::AssetSystem assets;
    std::optional<GameContent> content;
    JobSystem jobs;
    std::filesystem::path dir = std::filesystem::temp_directory_path() / "bq_test_persistence";
    std::unique_ptr<sim::GameServer> server;
    std::vector<sim::BotClient*> bots;
    Clock::time_point start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;

    Rig()
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        content = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(content, err);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    void startServer()
    {
        sim::GameServerConfig cfg;
        cfg.host.port = kPort;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content->contentHash;
        cfg.host.tickRate = 20;
        cfg.allowDebugSpawn = true;
        cfg.devCommands = true;
        cfg.starterKit = sim::demoStarterKit();
        cfg.demoGear = true;
        cfg.dataDir = dir;
        cfg.vfs = &assets.vfs;
        server = std::make_unique<sim::GameServer>(*content, 1337, jobs, cfg);
        REQUIRE(server->persistent());
        REQUIRE(server->start());
    }
    void stopServer()
    {
        bots.clear();
        server->shutdown();
        server.reset();
    }
    std::unique_ptr<sim::BotClient> bot(const char* name, glm::vec2 spawn, std::optional<std::array<u8, net::kAccountKeySize>> key = {})
    {
        sim::BotConfig b;
        b.port = kPort;
        b.name = name;
        b.contentHash = content->contentHash;
        b.streamRadius = 2;
        b.stationary = true;
        b.spawn = spawn;
        b.accountKey = key;
        auto out = std::make_unique<sim::BotClient>(b);
        REQUIRE(out->start());
        bots.push_back(out.get());
        return out;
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
                nextTick = now + 0.05;
            }
            for (auto* b : bots) b->update(now);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
    net::ActionResult act(sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints, std::vector<std::string> strs = {})
    {
        const u32 id = b.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        pumpUntil(0.15, []
        {
            return false;
        });
        return *b.result(id);
    }
};

int slotOf(const Inventory& inv, const std::string& item)
{
    for (int i = 0; i < kInventorySlots; ++i)
        if (const auto* s = std::get_if<ItemStack>(&inv.at(i)); s && s->item == item) return i;
    return -1;
}

u64 maxUid(const Inventory& inv)
{
    u64 m = 0;
    for (int r = 0; r < kInventorySlots; ++r)
        if (const auto* g = std::get_if<GearInstance>(&inv.at(r))) m = std::max(m, g->uid);
    for (int i = 0; i < kEquipSlots; ++i)
        if (const auto* g = std::get_if<GearInstance>(&inv.at(kEquipBase + i))) m = std::max(m, g->uid);
    return m;
}

} // namespace

TEST_CASE("Persistence: characters, inventories, gear and world edits survive a restart; names are claimed")
{
    Rig rig;
    rig.startServer();
    auto keeper = rig.bot("Keeper", {6.5f, 6.5f});
    auto pal = rig.bot("Pal", {6.5f, 9.5f});
    REQUIRE(rig.pumpUntil(10.0, [&]
    { return keeper->character() && keeper->haveInventory() && pal->character(); }));
    // A party (Stage 6B: parties are saved too).
    CHECK(rig.act(*keeper, net::ActionKind::PartyInvite, {}, {"Pal"}).ok);
    REQUIRE(rig.pumpUntil(3.0, [&]
    { return pal->partyInvite().has_value(); }));
    CHECK(rig.act(*pal, net::ActionKind::PartyRespond, {1}).ok);
    REQUIRE(rig.pumpUntil(3.0, [&]
    { return keeper->party() && keeper->party()->members.size() == 2; }));
    REQUIRE(rig.pumpUntil(20.0, [&]
    { return rig.server->world().columnReadyAt(keeper->position().x, keeper->position().z); }));
    rig.pumpUntil(0.6, []
    {
        return false;
    });

    // Progress: a class, a level, an inventory change and a placed prop.
    CHECK(rig.act(*keeper, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
    CHECK(rig.act(*keeper, net::ActionKind::SetLevel, {6}).ok);
    const int logs = slotOf(keeper->inventory(), "oak_log");
    REQUIRE(logs >= 0);
    CHECK(rig.act(*keeper, net::ActionKind::Discard, {logs, 3}).ok);

    sim::ServerWorld& world = rig.server->world();
    const glm::vec3 pos = keeper->position();
    const glm::ivec3 spot{floorToInt(pos.x) + 2, floorToInt(pos.y), floorToInt(pos.z)};
    const auto stone = rig.content->blockRegistry.find("stone");
    const auto cobble = rig.content->blockRegistry.find("cobblestone");
    REQUIRE((stone && cobble));
    world.setVoxel(spot.x, spot.y - 1, spot.z, Voxel::make(*stone));
    world.setVoxel(spot.x, spot.y, spot.z, Voxel::air());
    const int wb = slotOf(keeper->inventory(), "workbench");
    REQUIRE(wb >= 0);
    auto placed = rig.act(*keeper, net::ActionKind::PlaceProp, {wb, spot.x, spot.y, spot.z});
    REQUIRE_MESSAGE(placed.ok, placed.message);
    const glm::ivec3 pillar{spot.x, spot.y + 4, spot.z + 2}; // a plain world edit too
    world.setVoxel(pillar.x, pillar.y, pillar.z, Voxel::make(*cobble));
    rig.pumpUntil(0.5, []
    {
        return false;
    });

    const Inventory before = keeper->inventory();
    const u64 uidBefore = maxUid(before);
    REQUIRE(uidBefore > 0);
    const glm::vec3 posBefore = keeper->position();

    // Same name, other key: refused. Same name and key while online: refused.
    std::array<u8, net::kAccountKeySize> otherKey{};
    otherKey.fill(7);
    auto impostor = rig.bot("KEEPER", {0.5f, 0.5f}, otherKey);
    REQUIRE(rig.pumpUntil(5.0, [&]
    { return impostor->state() == net::ConnectionState::Rejected; }));
    CHECK(impostor->rejection()->reason == net::DisconnectReason::NameTaken);
    auto twin = rig.bot("Keeper", {0.5f, 0.5f});
    REQUIRE(rig.pumpUntil(5.0, [&]
    { return twin->state() == net::ConnectionState::Rejected; }));
    CHECK(twin->rejection()->reason == net::DisconnectReason::AlreadyOnline);

    // ---- restart ----
    keeper->stop();
    pal->stop();
    impostor->stop();
    twin->stop();
    REQUIRE(rig.pumpUntil(5.0, [&]
    { return rig.server->playerCount() == 0; }));
    rig.stopServer();
    CHECK(std::filesystem::exists(rig.dir / "game.db"));
    CHECK(std::filesystem::exists(rig.dir / "regions"));
    rig.startServer();

    auto back = rig.bot("Keeper", {-30.5f, 40.5f}); // asks for a spawn far away: the saved spot wins
    REQUIRE(rig.pumpUntil(10.0, [&]
    { return back->character() && back->haveInventory(); }));
    // The party came back: Keeper is in it (Pal still offline), and Pal rejoins it on login.
    REQUIRE(rig.pumpUntil(3.0, [&]
    { return back->party().has_value(); }));
    CHECK(back->party()->members.size() == 2);
    CHECK(back->party()->members[1].leader); // Keeper logged out first, so the lead passed to Pal
    CHECK_FALSE(back->party()->members[1].online);
    auto palBack = rig.bot("Pal", {6.5f, 9.5f});
    REQUIRE(rig.pumpUntil(5.0, [&]
    { return palBack->party() && back->party() && back->party()->members[1].online; }));
    palBack->stop();
    CHECK(back->character()->cls == ItemDatabase::hashId("fighter"));
    CHECK(back->character()->level == 6);
    for (int r = 0; r < kInventorySlots; ++r) CHECK_MESSAGE(back->inventory().at(r) == before.at(r), "bag slot " << r);
    for (int i = 0; i < kEquipSlots; ++i) CHECK_MESSAGE(back->inventory().at(kEquipBase + i) == before.at(kEquipBase + i), "equip slot " << i);
    REQUIRE(rig.pumpUntil(10.0, [&]
    { return glm::distance(back->position(), posBefore) < 2.0f; }));

    // The world edits came back from the region file, and the prop is still Keeper's.
    REQUIRE(rig.pumpUntil(20.0, [&]
    { return rig.server->world().columnReadyAt(static_cast<float>(spot.x), static_cast<float>(spot.z)); }));
    CHECK(rig.server->world().voxelAt(pillar.x, pillar.y, pillar.z).material() == *cobble);
    CHECK(rig.server->world().voxelAt(spot.x, spot.y, spot.z).material() == *rig.content->blockRegistry.find("workbench"));
    const auto pickup = rig.act(*back, net::ActionKind::PickupProp, {spot.x, spot.y, spot.z});
    CHECK_MESSAGE(pickup.ok, pickup.message);
    CHECK(back->inventory().count("workbench") == 1);

    // New gear never reuses a saved uid.
    auto newbie = rig.bot("Newbie", {2.5f, 2.5f});
    REQUIRE(rig.pumpUntil(10.0, [&]
    { return newbie->haveInventory(); }));
    u64 minNew = ~0ull;
    for (int i = 0; i < kEquipSlots; ++i)
        if (const auto* g = std::get_if<GearInstance>(&newbie->inventory().at(kEquipBase + i))) minNew = std::min(minNew, g->uid);
    CHECK(minNew > uidBefore);

    back->stop();
    newbie->stop();
    rig.pumpUntil(0.5, []
    {
        return false;
    });
    rig.stopServer();
    std::error_code ec;
    std::filesystem::remove_all(rig.dir, ec);
}
