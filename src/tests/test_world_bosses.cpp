// Stage 15 milestone 8: world bosses (docs/COMBAT.md#world-bosses): the Elder Dragon and the
// Ancient Golem load with places in their biomes and are checked; over real ENet one is announced
// and rises, its health follows its fighters, everyone who hit it or healed a fighter gets a roll
// (by mail when the bag is full), its timer starts again, and an empty arena makes it start over.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/net/DungeonMessages.h"
#include "bq/persist/CharacterStore.h"
#include "bq/script/ScriptHost.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <functional>
#include <sol/sol.hpp>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

struct BossHarness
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

    sim::GameServerConfig config;

    explicit BossHarness(u16 p, const std::filesystem::path& dataDir = {}, double timerScale = 0.001)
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
        cfg.noAggro = true; // the bosses don't fight back: the test deals every blow
        cfg.vfs = &assets.vfs;
        cfg.worldBosses = true;
        cfg.worldBossTimerScale = timerScale; // 0.001: 4-6 hours: 14.4-21.6 s; the empty arena: 0.12 s
        cfg.dataDir = dataDir;
        config = cfg;
        startServer();
    }
    void startServer()
    {
        server = std::make_unique<sim::GameServer>(*content, 1337, jobs, config);
        REQUIRE(server->start());
        // Stage 17: start() finds the bosses' places, which takes seconds: the first tick, with
        // people already waiting, used to.
        for (const CreatureDef& c : content->combat.creatures())
            if (c.worldBoss) CHECK_MESSAGE(server->worldBossInfo(c.id).places > 0, c.id);
        const double t0 = secondsSince(start);
        server->service(t0, tick);
        server->tick(tick++, t0);
    }
    void restart(const std::function<void()>& between = {})
    {
        server->shutdown();
        server.reset();
        if (between) between();
        startServer();
        settle(0.3);
    }
    sim::BotClient& addBot(const char* name)
    {
        sim::BotConfig b;
        b.port = port;
        b.name = name;
        b.contentHash = content->contentHash;
        b.streamRadius = 2;
        b.stationary = true;
        b.spawn = {0.0f, 0.0f};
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
};

bool chatHas(const sim::BotClient& b, std::string_view text)
{
    for (const auto& m : b.chat())
        if (m.text.find(text) != std::string::npos) return true;
    return false;
}

int bagCount(const sim::BotClient& b)
{
    int n = 0;
    for (int i = 0; i < kInventorySlots; ++i) n += !std::holds_alternative<std::monostate>(b.inventory().at(i));
    return n;
}

} // namespace

TEST_CASE("world bosses: two, a boss each with a biome, a loot table and an arena; the checks catch bad ones")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    const auto c = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(c, err);
    std::vector<std::string> ids;
    for (const auto& d : c->combat.creatures())
        if (d.worldBoss)
        {
            ids.push_back(d.id);
            CHECK(d.boss);
            CHECK(c->items.lootTable(d.loot));
            CHECK(d.worldBoss->respawnMin == doctest::Approx(14400.0));
            CHECK(d.worldBoss->respawnMax == doctest::Approx(21600.0));
            CHECK(d.worldBoss->warning == doctest::Approx(300.0));
        }
    std::sort(ids.begin(), ids.end());
    CHECK(ids == std::vector<std::string>{"ancient_golem", "elder_dragon"});
    CHECK(rareContentError(*c).empty());
    GameContent bad = *c;
    for (auto& d : const_cast<std::vector<CreatureDef>&>(bad.combat.creatures()))
        if (d.id == "elder_dragon") d.worldBoss->biome = "lava_sea";
    CHECK(rareContentError(bad).find("is not a biome") != std::string::npos);
    bad = *c;
    for (auto& d : const_cast<std::vector<CreatureDef>&>(bad.combat.creatures()))
        if (d.id == "ancient_golem") d.loot = "";
    CHECK(rareContentError(bad).find("loot table") != std::string::npos);
}

TEST_CASE("world bosses: announced, it rises; health follows its fighters; credit, rolls and mail; then its timer; an empty arena resets it")
{
    BossHarness h(27368);
    auto& a = h.addBot("Ajax");
    auto& b = h.addBot("Brin");
    auto& c = h.addBot("Cass"); // heals Ajax
    REQUIRE(h.pumpUntil(15.0, [&]
    { return a.connected() && b.connected() && c.connected() && a.self().maxHealth > 0 && b.self().maxHealth > 0 && c.self().maxHealth > 0; }));

    // Stage 15 milestone 12: scripts hear it rise and reset (only the dragon: the other boss keeps its own timer).
    sol::state& lua = h.server->scripts()->lua();
    lua["wb"] = lua.create_table_with("risen", lua.create_table(), "reset", lua.create_table()); // chunks run in their own environment
    REQUIRE_FALSE(h.server->scripts()->runString(R"(
        bq.events.on('OnWorldBossRisen', function(e) if e.creature == 'elder_dragon' then wb.risen[#wb.risen + 1] = e.creature .. ':' .. tostring(e.boss > 0) .. ':' .. tostring(e.x ~= nil and e.z ~= nil) end end)
        bq.events.on('OnWorldBossReset', function(e) if e.creature == 'elder_dragon' then wb.reset[#wb.reset + 1] = e.creature .. ':' .. tostring(e.boss > 0) end end)
    )", "test").has_value());
    sol::table wb = lua["wb"];

    // Announced, then risen.
    h.server->debugRiseWorldBoss("elder_dragon", 2.0);
    REQUIRE(h.pumpUntil(5.0, [&]
    { return chatHas(b, "The Elder Dragon stirs") && h.server->worldBossInfo("elder_dragon").alive != 0; }));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return chatHas(b, "The Elder Dragon has risen"); }));
    auto info = h.server->worldBossInfo("elder_dragon");
    REQUIRE(wb.get<sol::table>("risen").size() == 1);
    CHECK(wb.get<sol::table>("risen").get<std::string>(1) == "elder_dragon:true:true");
    CHECK(info.places >= 1);
    CHECK(info.maxHealth == doctest::Approx(info.baseHealth * 0.46));
    const net::NetId boss = info.alive;
    const glm::vec3 place = info.place;
    CHECK(glm::length(h.server->combatantOf(boss)->position - place) < 3.0f);

    // In its arena: the boss frame.
    for (auto* bot : {&a, &b, &c}) h.server->debugTeleport(bot->entityId(), place + glm::vec3(8.0f, 1.0f, 0.0f));
    REQUIRE(h.pumpUntil(5.0, [&]
    { return b.encounter() && b.encounter()->boss == boss && b.encounter()->name == "The Elder Dragon"; }));
    h.settle(2.0); // the ground streams in

    // Two fighters in its first minute: 0.4 + 0.6 x 2/10.
    h.server->debugHit(a.entityId(), boss, 50.0);
    h.server->debugHit(b.entityId(), boss, 50.0);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return h.server->worldBossInfo("elder_dragon").maxHealth == doctest::Approx(info.baseHealth * 0.52); }));
    CHECK(h.server->worldBossInfo("elder_dragon").fighters == 2);
    // Healing a fighter is credit too (not a fighter for scaling).
    h.server->debugHit(c.entityId(), a.entityId(), 10.0, true);
    CHECK(h.server->worldBossInfo("elder_dragon").credit == 3);
    CHECK(h.server->worldBossInfo("elder_dragon").fighters == 2);

    // The kill: a roll each; Ajax's full bag sends his to the mail.
    h.server->debugFillBag(a.entityId(), "coal");
    h.settle(0.5);
    const int bBag = bagCount(b), cBag = bagCount(c);
    h.server->debugKill(boss, a.entityId());
    REQUIRE(h.pumpUntil(5.0, [&]
    { return chatHas(b, "The Elder Dragon has fallen") && chatHas(a, "Your share") && chatHas(b, "Your share") && chatHas(c, "Your share"); }));
    CHECK(chatHas(b, "3 heroes"));
    CHECK(h.pumpUntil(3.0, [&]
    { return bagCount(b) > bBag && bagCount(c) > cBag; }));
    CHECK_FALSE(h.server->debugMailedItems("Ajax").empty());
    info = h.server->worldBossInfo("elder_dragon");
    CHECK(info.alive == 0);
    CHECK(info.riseIn >= 14.0);
    CHECK(info.riseIn <= 21.7);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.encounter() && b.encounter()->boss == 0; })); // the frame goes

    // Again; this time everyone leaves the arena mid-fight, and it starts over at full health.
    h.server->debugRiseWorldBoss("elder_dragon", 0.5);
    REQUIRE(h.pumpUntil(5.0, [&]
    { return h.server->worldBossInfo("elder_dragon").alive != 0; }));
    info = h.server->worldBossInfo("elder_dragon");
    for (auto* bot : {&a, &b, &c}) h.server->debugTeleport(bot->entityId(), info.place + glm::vec3(8.0f, 1.0f, 0.0f));
    h.settle(2.0);
    h.server->debugHit(a.entityId(), info.alive, 500.0);
    CHECK(h.server->worldBossInfo("elder_dragon").credit == 1);
    CHECK(h.server->combatantOf(info.alive)->vitals.health < h.server->combatantOf(info.alive)->vitals.maxHealth);
    for (auto* bot : {&a, &b, &c}) h.server->debugTeleport(bot->entityId(), info.place + glm::vec3(200.0f, 1.0f, 0.0f));
    REQUIRE(h.pumpUntil(5.0, [&]
    { return chatHas(b, "driven off its attackers"); }));
    CHECK(h.server->worldBossInfo("elder_dragon").credit == 0);
    CHECK(wb.get<sol::table>("risen").size() == 2);
    REQUIRE(wb.get<sol::table>("reset").size() == 1);
    CHECK(wb.get<sol::table>("reset").get<std::string>(1) == "elder_dragon:true");
    const sim::Combatant* bc = h.server->combatantOf(info.alive);
    REQUIRE(bc);
    CHECK(bc->vitals.health == doctest::Approx(bc->vitals.maxHealth));
}

TEST_CASE("world bosses: the Dev panel's spawn button raises one 15 m ahead, as the real thing (Stage 15 milestone 14)")
{
    BossHarness h(27375);
    auto& a = h.addBot("Ajax");
    REQUIRE(h.pumpUntil(15.0, [&]
    { return a.connected() && a.self().maxHealth > 0; }));

    const u32 req = a.sendAction(net::ActionKind::SpawnCreature, {}, {"elder_dragon"});
    REQUIRE(h.pumpUntil(5.0, [&]
    { return a.result(req).has_value(); }));
    CHECK(a.result(req)->ok);
    REQUIRE(h.pumpUntil(5.0, [&]
    { return chatHas(a, "The Elder Dragon has risen") && h.server->worldBossInfo("elder_dragon").alive != 0; }));
    const auto info = h.server->worldBossInfo("elder_dragon");
    CHECK(info.places == 1);
    const glm::vec3 at = a.position();
    CHECK(glm::length(glm::vec2(info.place.x - at.x, info.place.z - at.z)) == doctest::Approx(15.0).epsilon(0.15));
    CHECK(info.maxHealth == doctest::Approx(info.baseHealth * 0.46)); // scaled as a world boss

    // A second press while it's up is refused.
    const u32 again = a.sendAction(net::ActionKind::SpawnCreature, {}, {"elder_dragon"});
    REQUIRE(h.pumpUntil(5.0, [&]
    { return a.result(again).has_value(); }));
    CHECK_FALSE(a.result(again)->ok);
    CHECK(a.result(again)->message.find("already up") != std::string::npos);
}

TEST_CASE("creature timers: a restart keeps when rares and world bosses are due, where, and who was up (Stage 16 milestone 12)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_creature_timers";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        BossHarness h(27368, dir, 1.0); // real timers: hours
        h.settle(1.5);
        const auto dragon = h.server->worldBossInfo("elder_dragon"), golem = h.server->worldBossInfo("ancient_golem");
        REQUIRE(dragon.riseIn > 3000.0);
        h.server->debugRiseWorldBoss("ancient_golem", 0.0);
        REQUIRE(h.pumpUntil(5.0, [&]
        { return h.server->worldBossInfo("ancient_golem").alive != 0; }));

        h.restart();
        h.settle(1.5);
        auto now = h.server->worldBossInfo("elder_dragon");
        CHECK(now.riseIn == doctest::Approx(dragon.riseIn).epsilon(0.01)); // a few seconds less, not a new roll
        CHECK(now.riseIn < dragon.riseIn);
        CHECK(now.place == dragon.place);
        now = h.server->worldBossInfo("ancient_golem");
        CHECK(now.alive != 0); // it was up: it is again, in the same place
        CHECK(now.place == golem.place);

        // Time goes on while the server is down. Due meanwhile: up after the usual warning. A rare
        // that was out, or due, may appear at once; one that isn't due keeps its time.
        const double unix = static_cast<double>(std::time(nullptr));
        h.restart([&]
        {
            persist::Database db;
            REQUIRE(db.open(dir / "game.db"));
            const persist::SavedCreatureTimer rows[] = {{"elder_dragon", unix - 600.0, 999, false}, {"ancient_golem", unix + 120.0, 0, false},
                {"greyjaw", unix + 5000.0, 0, false}, {"gutrot", unix + 5000.0, 0, true}, {"sarnak", unix - 50.0, 0, false}, {"no_such_creature", unix, 0, true}};
            REQUIRE(persist::store::saveCreatureTimers(db, rows));
        });
        now = h.server->worldBossInfo("elder_dragon");
        CHECK(now.alive == 0);
        CHECK(now.riseIn > 290.0);
        CHECK(now.riseIn <= 300.0);
        now = h.server->worldBossInfo("ancient_golem");
        CHECK(now.riseIn > 100.0);
        CHECK(now.riseIn <= 121.0);
        CHECK(h.server->rareInfo("greyjaw").readyIn > 4900.0);
        CHECK(h.server->rareInfo("greyjaw").readyIn <= 5001.0);
        CHECK(h.server->rareInfo("gutrot").readyIn <= 0.0);
        CHECK(h.server->rareInfo("sarnak").readyIn <= 0.0);
        CHECK(h.server->rareInfo("hrimfang").readyIn == doctest::Approx(-1.0)); // never rolled
        h.server->shutdown();
        h.server.reset();
        persist::Database db;
        REQUIRE(db.open(dir / "game.db"));
        bool found = false;
        for (const auto& t : persist::store::loadCreatureTimers(db))
            if (t.creature == "greyjaw")
            {
                found = true;
                CHECK(t.at - unix == doctest::Approx(5000.0).epsilon(0.0002)); // saving it again doesn't drift
            }
        CHECK(found);
    }
    std::filesystem::remove_all(dir, ec);
}
