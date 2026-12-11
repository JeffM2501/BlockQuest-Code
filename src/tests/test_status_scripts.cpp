// Status scripts (docs/ENGINEERING_GUIDE.md#44-hook-modules): a status's `script` module gets
// onApply, onTick, onDamageDealt, onDamageTaken and onExpire, on a real server.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/script/ScriptHost.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <glm/vec3.hpp>
#include <sol/sol.hpp>

#include <functional>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

// A probe status (ticks, stacks) and one whose onApply applies itself, next to the game's own.
constexpr const char* kStatuses = R"({"statuses":[
  {"id":"test_probe","name":"Probe","duration":2,"tick_interval":1,"tick_power":5,"tick_type":"magic","stacking":"stack","max_stacks":3,
   "script":"assets:/scripts/test/status_probe.lua"},
  {"id":"test_loop","name":"Loop","duration":5,"script":"assets:/scripts/test/status_loop.lua"}]})";

// Everything it sees goes into the global `out`, which the test reads.
constexpr const char* kProbe = R"(
return {
  onApply = function(ctx)
    out.applies = (out.applies or 0) + 1
    out.refreshed, out.bearer, out.caster, out.stacks, out.status = ctx.refreshed, ctx.bearer, ctx.caster, ctx.stacks, ctx.status
  end,
  onTick = function(ctx, values)
    out.ticks = (out.ticks or 0) + 1
    out.tick_seen = values.amount
    values.amount = values.amount * out.tick_scale
  end,
  onDamageTaken = function(ctx, values)
    out.taken = values.amount
    out.taken_over_time, out.taken_type, out.taken_from = ctx.over_time, ctx.type, ctx.other
    if out.block_direct and ctx.over_time == 0 then values.amount = 0 end
  end,
  onDamageDealt = function(ctx, values)
    out.dealt_to = ctx.other
    values.amount = values.amount + out.dealt_bonus
  end,
  onExpire = function(ctx)
    out.ends = (out.ends or "") .. ctx.reason .. ";"
  end,
})";

constexpr const char* kLoop = R"(
return {
  onApply = function(ctx)
    out.loops = (out.loops or 0) + 1
    bq.applyStatus(ctx.bearer, "test_loop")
  end,
})";

struct Harness
{
    vfs::AssetSystem assets;
    std::optional<GameContent> content;
    JobSystem jobs;
    std::unique_ptr<sim::GameServer> server;
    std::unique_ptr<sim::BotClient> bot;
    u16 port;
    Clock::time_point start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;

    explicit Harness(u16 p) : port(p)
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        auto overlay = std::make_unique<vfs::MemoryFileSource>("test statuses");
        overlay->addText("data/statuses/zz_test.json", kStatuses);
        overlay->addText("scripts/test/status_probe.lua", kProbe);
        overlay->addText("scripts/test/status_loop.lua", kLoop);
        assets.vfs.mount("assets", std::move(overlay), 1000);
        std::string err;
        content = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(content, err);
        REQUIRE(content->combat.status("test_probe"));
        sim::GameServerConfig cfg;
        cfg.host.port = port;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content->contentHash;
        cfg.host.tickRate = 20;
        cfg.vfs = &assets.vfs;
        cfg.allowDebugSpawn = true;
        server = std::make_unique<sim::GameServer>(*content, 1337, jobs, cfg);
        REQUIRE(server->start());
    }
    // A player to deal damage with (creatures aren't hostile to each other).
    void addBot()
    {
        sim::BotConfig b;
        b.port = port;
        b.name = "Prober";
        b.contentHash = content->contentHash;
        b.streamRadius = 2;
        b.stationary = true;
        b.spawn = {-6.5f, 2.5f};
        bot = std::make_unique<sim::BotClient>(b);
        REQUIRE(bot->start());
        const double until = secondsSince(start) + 10.0;
        while (secondsSince(start) < until && !(bot->connected() && bot->character())) settle(0.05);
        REQUIRE(bot->connected());
    }
    void settle(double s)
    {
        const double until = secondsSince(start) + s;
        while (secondsSince(start) < until)
        {
            const double now = secondsSince(start);
            server->service(now, tick);
            if (now >= nextTick)
            {
                server->tick(tick++, now);
                nextTick += 0.05;
            }
            if (bot) bot->update(now);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
};

} // namespace

TEST_CASE("status scripts: onApply, onTick, damage hooks and onExpire with its reason")
{
    Harness h(27280);
    script::ScriptHost& lua = *h.server->scripts();
    sol::table out = lua.lua().create_table();
    lua.lua()["out"] = out;
    out["tick_scale"] = 2.0;
    out["dealt_bonus"] = 0.0;
    auto run = [&](const std::string& src)
    {
        const auto err = lua.runString(src, "test");
        REQUIRE_MESSAGE(!err, src << ": " << err.value_or(""));
    };

    h.addBot();
    glm::vec3 me{0.0f};
    for (const auto& p : h.server->players())
        if (p.id == h.bot->entityId()) me = p.position;
    // Far enough that the wolf never notices the player.
    const net::NetId dummy = h.server->spawnCreature("training_dummy", me + glm::vec3(60.0f, 0.0f, 0.0f));
    const net::NetId wolf = h.server->spawnCreature("wolf", me + glm::vec3(0.0f, 0.0f, 70.0f));
    REQUIRE(dummy);
    REQUIRE(wolf);
    lua.lua()["dummy"] = static_cast<double>(dummy);
    lua.lua()["wolf"] = static_cast<double>(wolf);
    lua.lua()["me"] = static_cast<double>(h.bot->entityId());
    h.settle(0.2);

    // onApply: new, then a refresh that stacks.
    run("assert(bq.applyStatus(dummy, 'test_probe', me))");
    CHECK(out["applies"].get<int>() == 1);
    CHECK(out["refreshed"].get<int>() == 0);
    CHECK(out["bearer"].get<double>() == static_cast<double>(dummy));
    CHECK(out["caster"].get<double>() == static_cast<double>(h.bot->entityId()));
    CHECK(out["status"].get<std::string>() == "test_probe");
    run("assert(bq.applyStatus(dummy, 'test_probe', me))");
    CHECK(out["applies"].get<int>() == 2);
    CHECK(out["refreshed"].get<int>() == 1);
    CHECK(out["stacks"].get<int>() == 2);

    // onTick sees the tick (5 x 2 stacks, plus the caster's power) and doubles it; onDamageTaken
    // then sees the doubled blow, marked as over time.
    h.settle(1.15);
    REQUIRE(out["ticks"].get_or(0) >= 1);
    CHECK(out["tick_seen"].get<double>() >= 10.0);
    CHECK(out["taken_over_time"].get<int>() == 1);
    CHECK(out["taken_type"].get<std::string>() == "magic");

    // A direct blow: onDamageTaken may cancel it.
    out["block_direct"] = true;
    const double before = h.server->combatantOf(dummy)->vitals.health;
    run("got = bq.damage(0, dummy, 40)");
    CHECK(h.server->combatantOf(dummy)->vitals.health == before);
    CHECK(out["taken_over_time"].get<int>() == 0);
    out["block_direct"] = false;

    // onExpire: it runs out, then another is removed by a script.
    h.settle(1.2);
    CHECK(out["ends"].get_or(std::string()) == "expired;");
    run("assert(bq.applyStatus(dummy, 'test_probe')); assert(bq.removeStatus(dummy, 'test_probe'))");
    h.settle(0.1);
    CHECK(out["ends"].get_or(std::string()) == "expired;removed;");

    // onDamageDealt on the attacker's status adds to its blows.
    run("assert(bq.applyStatus(me, 'test_probe'))");
    out["dealt_bonus"] = 7.0;
    const double dummyBefore = h.server->combatantOf(dummy)->vitals.health;
    run("got = bq.damage(me, dummy, 3)");
    CHECK(out["dealt_to"].get<double>() == static_cast<double>(dummy));
    CHECK(dummyBefore - h.server->combatantOf(dummy)->vitals.health > 3.0);
    out["dealt_bonus"] = 0.0;
    run("assert(bq.removeStatus(me, 'test_probe'))");
    h.settle(0.1);
    CHECK(out["ends"].get_or(std::string()) == "expired;removed;removed;");

    // Dying ends the wolf's statuses.
    run("assert(bq.applyStatus(wolf, 'test_probe'))");
    run("bq.damage(0, wolf, 100000)");
    h.settle(0.1);
    CHECK(out["ends"].get_or(std::string()) == "expired;removed;removed;died;");

    // A status whose onApply applies itself stops after a few rounds instead of looping forever.
    run("bq.applyStatus(dummy, 'test_loop')");
    CHECK(out["loops"].get<int>() == 4);
    run("out.has_loop = bq.hasStatus(dummy, 'test_loop')");
    CHECK(out["has_loop"].get<bool>());
}
