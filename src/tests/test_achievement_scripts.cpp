// Stage 15 milestone 12: Lua for bosses and achievements (docs/ENGINEERING_GUIDE.md#42-the-bq-api,
// docs/ACHIEVEMENTS.md#scripting). A creature's onPhase hook runs when bq.setPhase changes its
// phase (with the old one), and a hook setting the phase again is cut off; bq.achievement gives,
// adds to (only "script" achievements), reads and sums a player's achievements, and refuses typos.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/script/ScriptHost.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/vfs/MemoryFileSource.h"

#include <sol/sol.hpp>

#include <format>
#include <functional>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

constexpr const char* kCreatures = R"({"creatures": [
  {"id": "test_phaser", "model": "wolf", "clips": ["wolf"], "name": "Phaser", "faction": "wild_beasts", "level": 2, "health": 90, "armor": 5,
   "damage": 9, "attack_range": 1.8, "attack_arc": 90, "windup": 0.45, "attack_interval": 1.6, "move_speed": 5.0, "aggro_radius": 14,
   "leash_radius": 32, "xp": 40, "respawn_seconds": 30, "loot": "wolf_drops", "size": [0.6, 0.9, 1.2], "color": "#7B7F86",
   "script": "assets:/scripts/test/phaser.lua"}]})";

// onPhase records each change; reaching 5 keeps pushing it up (the depth guard stops it).
constexpr const char* kPhaser = R"(return {
  onPhase = function(ctx)
    phases[#phases + 1] = ctx.from .. '>' .. ctx.phase .. ':' .. ctx.id .. ':' .. tostring(ctx.creature > 0)
    if ctx.phase >= 5 then bq.setPhase(ctx.creature, ctx.phase + 1) end
  end,
})";

constexpr const char* kAchievements = R"({"categories": [{"id": "test_cat", "name": "Test"}], "achievements": [
  {"id": "test_rings", "name": "Ring Bearer", "text": "Ring the bell three times.", "category": "test_cat", "points": 15, "kind": "script", "n": 3,
   "title": "the Ringer"},
  {"id": "test_secret", "name": "Secret", "text": "Found by a script.", "category": "test_cat", "points": 5, "kind": "script"}]})";

struct Harness
{
    vfs::AssetSystem assets;
    std::optional<GameContent> content;
    JobSystem jobs;
    std::unique_ptr<sim::GameServer> server;
    std::unique_ptr<sim::BotClient> bot;
    Clock::time_point start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;
    u16 port;

    explicit Harness(u16 p) : port(p)
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        auto overlay = std::make_unique<vfs::MemoryFileSource>("test boss and achievement scripts");
        overlay->addText("data/creatures/zz_test.json", kCreatures);
        overlay->addText("scripts/test/phaser.lua", kPhaser);
        overlay->addText("data/achievements/zz_test.json", kAchievements);
        assets.vfs.mount("assets", std::move(overlay), 1000);
        std::string err;
        content = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(content, err);
        REQUIRE(content->achievements.find("test_rings"));
        sim::GameServerConfig cfg;
        cfg.host.port = port;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content->contentHash;
        cfg.host.tickRate = 20;
        cfg.allowDebugSpawn = true;
        cfg.noAggro = true;
        cfg.vfs = &assets.vfs;
        server = std::make_unique<sim::GameServer>(*content, 1337, jobs, cfg);
        REQUIRE(server->start());
        sim::BotConfig b;
        b.port = port;
        b.name = "Ringer";
        b.contentHash = content->contentHash;
        b.streamRadius = 2;
        b.stationary = true;
        b.spawn = {0.5f, 0.5f};
        bot = std::make_unique<sim::BotClient>(b);
        REQUIRE(bot->start());
        REQUIRE(pumpUntil(15.0, [&]
        { return bot->character() && bot->self().maxHealth > 0 && bot->achievementStates() > 0; }));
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
            bot->update(now);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
    // A chunk's error, or "" when it ran.
    std::string run(const std::string& src) { return server->scripts()->runString(src, "test").value_or(""); }
};

bool heard(const sim::BotClient& b, std::string_view text)
{
    for (const auto& m : b.messages())
        if (m.find(text) != std::string::npos) return true;
    for (const auto& m : b.chat())
        if (m.text.find(text) != std::string::npos) return true;
    return false;
}

} // namespace

TEST_CASE("boss and achievement scripts: onPhase with the old phase; bq.achievement give, add, get, points and title")
{
    Harness h(27372);
    sol::state& lua = h.server->scripts()->lua();
    lua["phases"] = lua.create_table();
    lua["out"] = lua.create_table();

    // ---- onPhase ----
    const net::NetId c = h.server->spawnCreature("test_phaser", h.server->combatantOf(h.bot->entityId())->position + glm::vec3(4.0f, 0.0f, 0.0f));
    REQUIRE(c);
    REQUIRE(h.run(std::format("bq.setPhase({}, 2)", c)).empty());
    REQUIRE(h.run(std::format("bq.setPhase({}, 2)", c)).empty()); // no change, no hook
    sol::table phases = lua["phases"];
    REQUIRE(phases.size() == 1);
    CHECK(phases.get<std::string>(1) == "1>2:test_phaser:true");
    // A hook that keeps setting the phase is cut off, not run forever.
    REQUIRE(h.run(std::format("bq.setPhase({}, 5)", c)).empty());
    CHECK(phases.size() == 5); // 2>5, 5>6, 6>7, 7>8 (four deep), then no more
    CHECK(phases.get<std::string>(2) == "2>5:test_phaser:true");
    CHECK(h.run(std::format("out.phase = bq.getPhase({})", c)).empty());
    CHECK(lua["out"]["phase"].get<double>() == doctest::Approx(9.0));

    // ---- bq.achievement ----
    const net::NetId p = h.bot->entityId();
    REQUIRE(h.run(std::format("out.got = bq.achievement.get({}, 'test_rings'); out.points = bq.achievement.points({})", p, p)).empty());
    CHECK(lua["out"]["got"]["progress"].get<double>() == 0.0);
    CHECK(lua["out"]["got"]["n"].get<double>() == 3.0);
    CHECK_FALSE(lua["out"]["got"]["done"].get<bool>());
    const double before = lua["out"]["points"];

    // add counts a script achievement, up to n; the third completes it with its title.
    REQUIRE(h.run(std::format("out.a = bq.achievement.add({}, 'test_rings')", p)).empty());
    CHECK(lua["out"]["a"].get<double>() == 1.0);
    REQUIRE(h.run(std::format("out.a = bq.achievement.add({}, 'test_rings', 5)", p)).empty());
    CHECK(lua["out"]["a"].get<double>() == 3.0);
    REQUIRE(h.pumpUntil(3.0, [&]
    {
        const auto it = h.bot->achievements().find("test_rings");
        return it != h.bot->achievements().end() && it->second.completed > 0 && heard(*h.bot, "Achievement: Ring Bearer (+15 points)");
    }));
    CHECK(h.server->achievementOf(p, "test_rings").first == 3);
    REQUIRE(h.run(std::format("out.got = bq.achievement.get({}, 'test_rings'); out.points = bq.achievement.points({})", p, p)).empty());
    CHECK(lua["out"]["got"]["done"].get<bool>());
    CHECK(lua["out"]["got"]["completed"].get<double>() > 0.0);
    CHECK(lua["out"]["points"].get<double>() == doctest::Approx(before + 15.0));
    // Done: adding more changes nothing.
    REQUIRE(h.run(std::format("out.a = bq.achievement.add({}, 'test_rings')", p)).empty());
    CHECK(lua["out"]["a"].get<double>() == 3.0);

    // give completes one outright, once.
    REQUIRE(h.run(std::format("out.g1 = bq.achievement.give({}, 'test_secret'); out.g2 = bq.achievement.give({}, 'test_secret')", p, p)).empty());
    CHECK(lua["out"]["g1"].get<bool>());
    CHECK_FALSE(lua["out"]["g2"].get<bool>());
    REQUIRE(h.pumpUntil(3.0, [&]
    { return heard(*h.bot, "Achievement: Secret (+5 points)"); }));

    // The title it gave can be worn; bq.achievement.title reads it.
    const u32 id = h.bot->sendAction(net::ActionKind::SetTitle, {}, {"the Ringer"});
    REQUIRE(h.pumpUntil(5.0, [&]
    { return h.bot->result(id).has_value(); }));
    REQUIRE_MESSAGE(h.bot->result(id)->ok, h.bot->result(id)->message);
    REQUIRE(h.run(std::format("out.title = bq.achievement.title({})", p)).empty());
    CHECK(lua["out"]["title"].get<std::string>() == "the Ringer");

    // The server counts every other kind itself; typos are errors; a missing player is not.
    CHECK(h.run(std::format("bq.achievement.add({}, 'kill_1')", p)).find("only script achievements") != std::string::npos);
    CHECK(h.run(std::format("bq.achievement.give({}, 'no_such_thing')", p)).find("unknown achievement") != std::string::npos);
    CHECK(h.run(std::format("bq.achievement.add({}, 'test_rings', 0)", p)).find("n must be") != std::string::npos);
    REQUIRE(h.run("out.none = bq.achievement.get(999999, 'test_rings') == nil; out.ng = bq.achievement.give(999999, 'test_secret')").empty());
    CHECK(lua["out"]["none"].get<bool>());
    CHECK_FALSE(lua["out"]["ng"].get<bool>());
    // give works on any kind (a quest's reward, say).
    REQUIRE(h.run(std::format("out.k = bq.achievement.give({}, 'kill_1')", p)).empty());
    CHECK(lua["out"]["k"].get<bool>());
}
