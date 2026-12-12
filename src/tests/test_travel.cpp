// Caravans (Stage 10; docs/WORLD_MAP_AND_TRAVEL.md#caravans): game.json travel, the Caravan Master
// creature, CaravanState and the dialog's Travel flag, and over real ENet a Caravan Master at a
// town's arrival point listing the towns a player has visited, refusing one they haven't,
// charging the fare and taking them there, and closing the window when they walk away.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/net/MapMessages.h"
#include "bq/net/QuestMessages.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/worldgen/TownPlanner.h"
#include "bq/worldgen/WorldPreview.h"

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
    std::filesystem::path dataDir;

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

// The Caravan Master stands on a town's arrival point.
net::NetId masterAt(const sim::GameServer& s, const TownPlan& plan)
{
    for (net::NetId id : s.creatures())
        if (const sim::Combatant* c = s.combatantOf(id);
            c && std::abs(c->position.x - (plan.spawnX + 0.5f)) < 0.6f && std::abs(c->position.z - (plan.spawnZ + 0.5f)) < 0.6f)
            return id;
    return 0;
}

} // namespace

TEST_CASE("caravans: game.json travel, the Caravan Master, CaravanState and the Travel flag")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    const auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    const auto& t = content->config.travel;
    CHECK(t.master == "caravan_master");
    CHECK(t.baseFee == 5);
    CHECK(t.feePer100m == 1);
    CHECK(t.maxFee == 250);
    const CreatureDef* m = content->combat.creature(t.master);
    REQUIRE(m);
    CHECK(m->npc);
    CHECK(m->caravan);
    CHECK_FALSE(content->combat.creature("priest_npc")->caravan);

    // Bad travel settings are refused.
    CHECK(parseGameConfig(R"({"travel": {"base_fee": 10, "max_fee": 5}})", &err) == std::nullopt);
    CHECK(err.find("travel") != std::string::npos);
    CHECK(parseGameConfig(R"({"travel": {"master": ""}})") == std::nullopt);
    const auto ok = parseGameConfig(R"({"travel": {"base_fee": 2, "fee_per_100m": 3, "max_fee": 40}})");
    REQUIRE(ok);
    CHECK(ok->travel.baseFee == 2);
    CHECK(ok->travel.feePer100m == 3);
    CHECK(ok->travel.maxFee == 40);

    // CaravanState round trip; master 0 closes and carries nothing.
    net::CaravanState s;
    s.master = 12;
    s.from = "Ashford";
    s.destinations = {{{3, -2}, "Millbrook", 14, 860}, {{-7, 5}, "Stonereach", 250, 30000}};
    const auto d = net::decodeCaravanState(net::encode(s));
    REQUIRE(d);
    CHECK(d->master == 12);
    CHECK(d->from == "Ashford");
    REQUIRE(d->destinations.size() == 2);
    CHECK(d->destinations[1].town == TownKey{-7, 5});
    CHECK(d->destinations[1].name == "Stonereach");
    CHECK(d->destinations[1].fee == 250);
    CHECK(d->destinations[1].metres == 30000);
    net::CaravanState closed;
    closed.destinations = s.destinations;
    const auto c = net::decodeCaravanState(net::encode(closed));
    REQUIRE(c);
    CHECK(c->master == 0);
    CHECK(c->destinations.empty());
    auto bad = net::encode(s);
    bad.pop_back();
    CHECK_FALSE(net::decodeCaravanState(bad));

    // The dialog's Travel flag.
    net::QuestOffer o;
    o.entity = 4;
    o.name = "Caravan Master";
    o.caravan = true;
    const auto od = net::decodeQuestOffer(net::encode(o));
    REQUIRE(od);
    CHECK(od->caravan);
    CHECK_FALSE(od->bind);
    o.caravan = false;
    CHECK_FALSE(net::decodeQuestOffer(net::encode(o))->caravan);
}

TEST_CASE("caravans over the network: the master, visited towns only, the fare, the trip, walking away")
{
    Harness h(27298);
    auto& a = h.addBot("Traveller", {6.5f, 6.5f});
    REQUIRE(h.pumpUntil(20.0, [&]
    { return a.connected() && a.haveInventory() && a.map().have; }));
    const net::NetId me = a.entityId();

    // The three nearest towns: visit the second, then go to the first and ride to the second.
    auto towns = townsAround(h.server->generator(), 0, 0, 4096);
    std::erase_if(towns, [](const auto& t)
    { return !t->ok(); });
    REQUIRE(towns.size() >= 3);
    std::sort(towns.begin(), towns.end(), [](const auto& x, const auto& y)
    { return std::hypot(x->site.centerX, x->site.centerZ) < std::hypot(y->site.centerX, y->site.centerZ); });
    const TownPlan& home = *towns[0];
    const TownPlan& away = *towns[1];
    const TownPlan& unseen = *towns[2];
    auto goTo = [&](const TownPlan& t, float dz = 0.0f)
    {
        const float x = t.spawnX + 0.5f, z = t.spawnZ + 0.5f + dz;
        h.server->debugTeleport(me, {x, h.server->generator().surfaceHeight(floorToInt(x), floorToInt(z)) + 1.0f, z});
    };
    // (Visiting a town means its centre; the arrival point, a town's spawn_point, may be its gate.)
    auto visit = [&](const TownPlan& t)
    {
        h.server->debugTeleport(me, {t.site.centerX + 0.5f, h.server->generator().surfaceHeight(t.site.centerX, t.site.centerZ) + 1.0f, t.site.centerZ + 0.5f});
        REQUIRE(h.pumpUntil(5.0, [&]
        { return a.map().explored.visited({t.site.regionX, t.site.regionZ}); }));
    };
    visit(away);
    visit(home);
    goTo(home, 2.0f);
    REQUIRE(h.pumpUntil(5.0, [&]
    { return masterAt(*h.server, home) != 0; }));
    const net::NetId master = masterAt(*h.server, home);
    h.pumpUntil(0.5, []
    { return false; });

    // Talking opens the dialog with Travel; Travel opens the list: the visited town, not this one.
    REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(master)}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.questOffer().has_value(); }));
    CHECK(a.questOffer()->caravan);
    CHECK(a.questOffer()->name == "Caravan Master");
    REQUIRE(h.act(a, net::ActionKind::CaravanOpen, {static_cast<i32>(master)}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.caravan().has_value(); }));
    CHECK(a.caravan()->master == master);
    CHECK(a.caravan()->from == home.site.name);
    REQUIRE(a.caravan()->destinations.size() == 1);
    const auto& dest = a.caravan()->destinations.front();
    CHECK(dest.town == TownKey{away.site.regionX, away.site.regionZ});
    CHECK(dest.name == away.site.name);
    const float metres = std::hypot(static_cast<float>(away.site.centerX - home.site.centerX), static_cast<float>(away.site.centerZ - home.site.centerZ));
    const u32 fee = std::min<u32>(250, 5 + static_cast<u32>(std::ceil(metres / 100.0f)));
    CHECK(dest.fee == fee);
    CHECK(dest.metres == static_cast<u32>(metres));

    // Refused: an unvisited town, this town, too little gold.
    CHECK_FALSE(h.act(a, net::ActionKind::CaravanTravel, {unseen.site.regionX, unseen.site.regionZ}).ok);
    CHECK_FALSE(h.act(a, net::ActionKind::CaravanTravel, {home.site.regionX, home.site.regionZ}).ok);
    const u64 had = h.server->goldOf(me);
    if (had < fee)
        CHECK_FALSE(h.act(a, net::ActionKind::CaravanTravel, {away.site.regionX, away.site.regionZ}).ok);
    h.server->debugGiveGold(me, fee + 10);
    const u64 before = h.server->goldOf(me);

    // The trip: the fare is paid, the window closes, and we stand by the other town's master.
    const auto r = h.act(a, net::ActionKind::CaravanTravel, {away.site.regionX, away.site.regionZ});
    REQUIRE(r.ok);
    CHECK(r.message.find(away.site.name) != std::string::npos);
    CHECK(h.server->goldOf(me) == before - fee);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return !a.caravan().has_value(); }));
    const glm::vec3 at = h.server->combatantOf(me)->position;
    CHECK(std::abs(at.x - (away.spawnX + 0.5f)) < 1.0f);
    CHECK(std::abs(at.z - (away.spawnZ + 3.5f)) < 1.0f);

    // There a master waits too; walking away from it closes its window.
    REQUIRE(h.pumpUntil(5.0, [&]
    { return masterAt(*h.server, away) != 0; }));
    const net::NetId there = masterAt(*h.server, away);
    REQUIRE(h.act(a, net::ActionKind::CaravanOpen, {static_cast<i32>(there)}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.caravan().has_value(); }));
    CHECK(a.caravan()->destinations.size() == 1); // home
    goTo(away, 20.0f);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return !a.caravan().has_value(); }));
    // Too far to open it again.
    CHECK_FALSE(h.act(a, net::ActionKind::CaravanOpen, {static_cast<i32>(there)}).ok);
    // A non-master is refused.
    CHECK_FALSE(h.act(a, net::ActionKind::CaravanOpen, {static_cast<i32>(me)}).ok);
    a.stop();
    h.pumpUntil(0.5, []
    { return false; });
    h.server->shutdown();
}
