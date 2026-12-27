// Exploration for the world map (Stage 10; docs/WORLD_MAP_AND_TRAVEL.md#exploration): revealing
// fog-of-war cells, visited towns, the save forms, MapState and the client's copy, and over real ENet
// a player revealing cells as they move, discovering a town, the bind point on the map, and all of it
// after a server restart; the world map window's tiles.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/net/MapMessages.h"
#include "bq/persist/CharacterStore.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/ui/WorldMapTiles.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/worldgen/TownPlanner.h"
#include "bq/worldgen/WorldGenerator.h"
#include "bq/worldgen/WorldPreview.h"
#include "bq/world/Exploration.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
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
    std::filesystem::path dataDir; // set: a persistent server (restart() keeps the saves)

    explicit Harness(u16 p, std::filesystem::path dir = {}) : port(p), dataDir(std::move(dir))
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        content = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(content, err);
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
        cfg.allowDebugSpawn = true;
        cfg.devCommands = true;
        cfg.devVendors = true;
        cfg.starterKit = sim::demoStarterKit();
        cfg.vfs = &assets.vfs;
        cfg.dataDir = dataDir;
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

net::NetId findPriest(const sim::GameServer& s)
{
    for (net::NetId id : s.creatures())
        if (const sim::Combatant* c = s.combatantOf(id); c && std::abs(c->position.x + 15.5f) < 0.6f && std::abs(c->position.z - 4.5f) < 0.6f) return id;
    return 0;
}

} // namespace

TEST_CASE("exploration: revealing cells, visiting towns, the save forms and MapState")
{
    CHECK(mapCellOf(0.0f, 0.0f) == MapCell{0, 0});
    CHECK(mapCellOf(-0.5f, 63.9f) == MapCell{-1, 0});
    CHECK(mapCellOf(-64.0f, 64.0f) == MapCell{-1, 1});
    CHECK(mapCellOf(1e9f, -1e9f) == MapCell{32767, -32768});

    // Standing at a cell corner reveals the 4 x 4 cells around it (the far corners are 90.5 m away).
    Exploration ex;
    CHECK(ex.reveal(0.0f, 0.0f).size() == 16);
    CHECK(ex.explored({-2, -2}));
    CHECK(ex.explored({1, 1}));
    CHECK_FALSE(ex.explored({2, 0}));
    CHECK(ex.reveal(0.0f, 0.0f).empty()); // nothing new
    const auto more = ex.reveal(40.0f, 0.0f);
    CHECK(std::find(more.begin(), more.end(), MapCell{2, 0}) != more.end());
    CHECK(ex.visit({3, -1}));
    CHECK_FALSE(ex.visit({3, -1}));
    CHECK(ex.visit({-2, 5}));

    // Save forms round trip; junk is skipped.
    Exploration back;
    back.loadCells(ex.cellsBlob());
    back.loadTowns(ex.townsText());
    CHECK(back.cellCount() == ex.cellCount());
    for (const MapCell& c : ex.cells()) CHECK(back.explored(c));
    CHECK(back.towns() == ex.towns());
    CHECK(ex.townsText() == "3,-1;-2,5");
    CHECK(back.cellsBlob() == ex.cellsBlob());
    back.loadTowns("1,2;x,3;4;5,6,7;-8,9");
    REQUIRE(back.towns().size() == 2);
    CHECK(back.towns()[1] == TownKey{-8, 9});

    // MapState and the client's copy: a full message replaces, a delta adds.
    net::MapState m;
    m.full = true;
    m.cells = {{1, 2}, {-3, 4}};
    m.towns = {{5, -6}};
    m.hasBind = true;
    m.bindX = -15.5f;
    m.bindZ = 4.25f;
    m.bindName = "Ashford";
    const auto d = net::decodeMapState(net::encode(m));
    REQUIRE(d);
    CHECK(d->full);
    CHECK(d->cells.size() == 2);
    CHECK(d->cells[1] == MapCell{-3, 4});
    CHECK(d->towns.front() == TownKey{5, -6});
    CHECK(d->bindName == "Ashford");
    net::MapView view;
    view.explored.add({9, 9});
    view.apply(*d);
    CHECK(view.have);
    CHECK_FALSE(view.explored.explored({9, 9}));
    CHECK(view.explored.cellCount() == 2);
    CHECK(view.bindX == doctest::Approx(-15.5f));
    net::MapState delta;
    delta.cells = {{7, 7}};
    view.apply(*net::decodeMapState(net::encode(delta)));
    CHECK(view.explored.cellCount() == 3);
    CHECK_FALSE(view.hasBind);
    auto bad = net::encode(m);
    bad[1] = 2; // `full` must be 0 or 1
    CHECK_FALSE(net::decodeMapState(bad));
    auto cut = net::encode(m);
    cut.pop_back();
    CHECK_FALSE(net::decodeMapState(cut));

    // The character save keeps both (schema v6).
    persist::Database pdb;
    REQUIRE(pdb.open(":memory:"));
    REQUIRE(persist::store::migrate(pdb));
    REQUIRE(persist::store::upsertAccount(pdb, {"mapper", "Mapper", "", "", 0, 0}));
    persist::CharacterRecord c;
    c.explored = ex.cellsBlob();
    c.townsVisited = ex.townsText();
    const persist::store::SaveRow row{"mapper", c, false};
    REQUIRE(persist::store::saveCharacters(pdb, std::span(&row, 1)));
    const auto rec = persist::store::loadCharacter(pdb, "mapper");
    REQUIRE(rec);
    CHECK(rec->explored == ex.cellsBlob());
    CHECK(rec->townsVisited == ex.townsText());

    // Nothing explored yet saves too (an empty blob is not NULL).
    persist::CharacterRecord fresh;
    REQUIRE(persist::store::upsertAccount(pdb, {"newcomer", "Newcomer", "", "", 0, 0}));
    const persist::store::SaveRow none{"newcomer", fresh, false};
    REQUIRE(persist::store::saveCharacters(pdb, std::span(&none, 1)));
    const auto empty = persist::store::loadCharacter(pdb, "newcomer");
    REQUIRE(empty);
    CHECK(empty->explored.empty());
}

TEST_CASE("exploration over the network: cells as you move, a town discovered, the bind point, and a restart")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_map";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27297, dir);
        auto* a = &h.addBot("Mapper", {-15.5f, 2.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && a->haveInventory() && a->map().have && findPriest(*h.server); }));
        h.pumpUntil(1.0, []
        { return false; });
        const net::NetId me = a->entityId();
        CHECK(a->map().explored.explored(mapCellOf(-15.5f, 2.5f)));
        CHECK(a->map().explored.towns().empty());
        CHECK_FALSE(a->map().hasBind);

        // Walk (teleport) 400 m east: the cells there arrive.
        const glm::vec3 start = h.server->combatantOf(me)->position;
        h.server->debugTeleport(me, start + glm::vec3(400.0f, 0.0f, 0.0f));
        REQUIRE(h.pumpUntil(3.0, [&]
        { return a->map().explored.explored(mapCellOf(start.x + 400.0f, start.z)); }));
        CHECK_FALSE(a->map().explored.explored(mapCellOf(start.x + 200.0f, start.z))); // passed over, not walked

        // The nearest town: walking into its middle discovers it.
        auto towns = townsAround(h.server->generator(), 0, 0, 2048);
        std::erase_if(towns, [](const auto& t)
        { return !t->ok(); });
        REQUIRE_FALSE(towns.empty());
        std::sort(towns.begin(), towns.end(), [](const auto& x, const auto& y)
        { return std::hypot(x->site.centerX, x->site.centerZ) < std::hypot(y->site.centerX, y->site.centerZ); });
        const TownSite& site = towns.front()->site;
        const float tx = static_cast<float>(site.centerX) + 0.5f, tz = static_cast<float>(site.centerZ) + 0.5f;
        h.server->debugTeleport(me, {tx, h.server->generator().surfaceHeight(site.centerX, site.centerZ) + 1.0f, tz});
        REQUIRE(h.pumpUntil(3.0, [&]
        { return !a->map().explored.towns().empty(); }));
        CHECK(a->map().explored.towns().front() == TownKey{site.regionX, site.regionZ});
        REQUIRE(h.pumpUntil(2.0, [&]
        { return std::find(a->messages().begin(), a->messages().end(), "Discovered " + site.name) != a->messages().end(); }));

        // Binding puts the bind point on the map.
        const net::NetId priest = findPriest(*h.server);
        h.server->debugTeleport(me, h.server->combatantOf(priest)->position + glm::vec3(0.0f, 0.0f, -2.0f));
        h.pumpUntil(0.5, []
        { return false; });
        REQUIRE(h.act(*a, net::ActionKind::Bind, {static_cast<i32>(priest)}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return a->map().hasBind; }));
        CHECK(a->map().bindName == "Temple Priest");
        CHECK(std::abs(a->map().bindX + 15.5f) < 3.0f);
        const size_t cells = a->map().explored.cellCount();

        // A restart keeps it all; the full map arrives at join.
        a->stop();
        REQUIRE(h.pumpUntil(5.0, [&]
        { return h.server->playerCount() == 0; }));
        h.restart();
        a = &h.addBot("Mapper", {6.5f, 6.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && a->map().have && a->map().explored.cellCount() >= cells; }));
        CHECK(a->map().explored.explored(mapCellOf(start.x + 400.0f, start.z)));
        CHECK(a->map().explored.visited({site.regionX, site.regionZ}));
        CHECK(a->map().hasBind);
        CHECK(a->map().bindName == "Temple Priest");
        a->stop();
        h.pumpUntil(0.5, []
        { return false; });
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("world map tiles: painted from the seed, fog over what is unexplored")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    const auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    const WorldGenerator gen(content->config.worldSeed, content->worldgen, content->blockRegistry, content->stamps);

    // A tile is the world preview's picture of its cell: deterministic, opaque, not all one colour.
    const ui::WorldTile a = ui::paintWorldTile(gen, {0, 0});
    const ui::WorldTile b = ui::paintWorldTile(gen, {0, 0});
    REQUIRE(a.px.size() == static_cast<size_t>(ui::kWorldTilePx * ui::kWorldTilePx));
    CHECK(a.px == b.px);
    CHECK(std::all_of(a.px.begin(), a.px.end(), [](u32 c)
    { return (c & 0xFFu) == 0xFFu; }));
    const auto t0 = Clock::now();
    const ui::WorldTile far = ui::paintWorldTile(gen, {40, -25});
    MESSAGE("a tile in land not looked at before took ", secondsSince(t0) * 1000.0, " ms"); // so it's painted off the main thread
    CHECK(far.px != a.px);

    // Composing: fog where unexplored, the tile where explored and painted, `pending` in between.
    Exploration ex;
    ex.add({0, 0});
    ex.add({1, 0});
    ui::WorldMapTiles tiles;
    tiles.set({0, 0}, a);
    constexpr u32 kFog = 0x101010FFu, kPending = 0x202020FFu;
    std::vector<u8> px;
    // 4 m per pixel, 48 x 16 pixels centred on (32, 32): x -64..128 (cells -1, 0, 1), z 0..64 (cell 0).
    tiles.compose(ex, 32.0f, 32.0f, 4.0f, 48, 16, kFog, kPending, px);
    REQUIRE(px.size() == 48u * 16u * 4u);
    auto at = [&](int x, int y)
    {
        const u8* p = &px[static_cast<size_t>((y * 48 + x) * 4)];
        return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | p[3];
    };
    CHECK(at(0, 8) == kFog);      // world x -32: cell -1, unexplored
    CHECK(at(15, 8) == kFog);
    CHECK(at(16, 8) == a.px[static_cast<size_t>(8 * ui::kWorldTilePx + 0)]); // world x 0..4, z 32..36
    CHECK(at(31, 3) == a.px[static_cast<size_t>(3 * ui::kWorldTilePx + 15)]);
    CHECK(at(32, 8) == kPending); // cell 1: explored, no tile yet
    CHECK(at(47, 15) == kPending);
}
