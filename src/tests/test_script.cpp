#include <doctest.h>

#include "bq/script/ScriptHost.h"
#include "bq/sim/EventBus.h"
#include "bq/vfs/LooseFileSource.h"
#include "bq/vfs/MemoryFileSource.h"
#include "bq/vfs/Vfs.h"

#include <filesystem>
#include <fstream>
#include <thread>

using namespace bq;
using namespace bq::script;

namespace
{

std::unique_ptr<vfs::Vfs> memVfs(std::vector<std::pair<std::string, std::string>> files)
{
    auto mem = std::make_unique<vfs::MemoryFileSource>();
    for (auto& [p, t] : files) mem->addText(p, t);
    auto fs = std::make_unique<vfs::Vfs>();
    fs->mount("assets", std::move(mem));
    return fs;
}

} // namespace

TEST_CASE("Scripts run in private environments inside the sandbox")
{
    auto fs = memVfs({{"scripts/a.lua", "secret = 1; return { value = function() return secret end }"},
        {"scripts/b.lua", "assert(secret == nil, 'globals must not leak between scripts')"}});
    ScriptHost host(*fs);
    CHECK(host.loadDirectory("assets:/scripts") == 2);
    CHECK_FALSE(host.runString("assert(io == nil and os == nil and package == nil and debug == nil)").has_value());
    CHECK_FALSE(host.runString("assert(dofile == nil and loadfile == nil)").has_value());
    CHECK_FALSE(host.runString("assert(load(string.dump(function() end)) == nil)").has_value());
    CHECK(host.runString("bq.require('../secret')").has_value()); // only scripts/ paths
}

TEST_CASE("Scripts that require the same module share one copy of it (Stage 11)")
{
    // Escort state in scripts/lib/quest_events is shared by a quest script and a creature's hooks.
    auto fs = memVfs({{"scripts/lib/counter.lua", "return { n = 0 }"},
        {"scripts/a.lua", "local c = bq.require('scripts/lib/counter'); c.n = c.n + 1"},
        {"scripts/b.lua", "local c = bq.require('scripts/lib/counter'); c.n = c.n + 1"}});
    ScriptHost host(*fs);
    CHECK(host.loadScript("assets:/scripts/a.lua"));
    CHECK(host.loadScript("assets:/scripts/b.lua"));
    CHECK_FALSE(host.runString("assert(bq.require('scripts/lib/counter').n == 2)").has_value());
    // Reloading a script that uses it keeps the module (a change to the module reloads everything).
    CHECK(host.loadScript("assets:/scripts/a.lua"));
    CHECK_FALSE(host.runString("assert(bq.require('scripts/lib/counter').n == 3)").has_value());
}

TEST_CASE("Runaway scripts hit the instruction limit; errors never escape")
{
    auto fs = memVfs({});
    ScriptLimits limits;
    limits.instructionsPerCall = 200'000;
    ScriptHost host(*fs, limits);
    auto err = host.runString("while true do end");
    REQUIRE(err);
    CHECK(err->find("instruction limit") != std::string::npos);
    CHECK(host.stats().instructionAborts == 1);
    CHECK_FALSE(host.runString("local x = 0 for i = 1, 1000 do x = x + i end assert(x == 500500)").has_value()); // budget resets
    auto boom = host.runString("error('boom')");
    REQUIRE(boom);
    CHECK(boom->find("boom") != std::string::npos);
}

TEST_CASE("The memory cap stops scripts from exhausting the server")
{
    auto fs = memVfs({});
    ScriptLimits limits;
    limits.memoryBytes = 8u << 20;
    limits.instructionsPerCall = 50'000'000;
    ScriptHost host(*fs, limits);
    auto err = host.runString("local t = {} for i = 1, 1e8 do t[i] = string.rep('x', 1000) .. i end");
    REQUIRE(err);
    CHECK(err->find("memory") != std::string::npos);
    CHECK_FALSE(host.runString("local s = 'still works'").has_value());
}

TEST_CASE("Event handlers run in order, can modify the payload, and reject unknown events")
{
    auto fs = memVfs({{"scripts/a.lua", "bq.events.on('OnItemGathered', function(e) e.count = e.count * 2; e.seen_a = true end)"},
        {"scripts/b.lua", "bq.events.on('OnItemGathered', function(e) e.count = e.count + 1 end)"},
        {"scripts/bad.lua", "bq.events.on('OnItemGatherd', function(e) end)"}});
    ScriptHost host(*fs);
    host.setKnownEvents(sim::gameEventNames());
    CHECK(host.loadDirectory("assets:/scripts") == 2); // bad.lua fails: typo in the event name
    CHECK(host.stats().lastError.find("unknown event") != std::string::npos);
    ScriptTable payload{{"count", 3.0}, {"item", std::string("iron_ore")}};
    CHECK(host.dispatch("OnItemGathered", payload) == 2);
    CHECK(std::get<double>(payload["count"]) == doctest::Approx(7.0)); // (3 * 2) + 1, a.lua then b.lua
    CHECK(std::get<bool>(payload["seen_a"]));

    sim::EventBus bus;
    int cppSeen = 0;
    bus.subscribe(sim::GameEvent::OnItemGathered, [&](const ScriptTable& p)
    {
        cppSeen += static_cast<int>(std::get<double>(p.at("count")));
    });
    bus.emit(sim::GameEvent::OnItemGathered, {{"count", 1.0}});
    bus.emit(sim::GameEvent::OnItemCrafted, {{"item", std::string("sword")}});
    CHECK(bus.dispatch(&host) == 2);
    CHECK(cppSeen == 1);
    CHECK(bus.queued() == 0);
}

TEST_CASE("Hooks are called by script path and can change values")
{
    auto fs = memVfs({{"scripts/affixes/swift.lua", R"(
        return {
            modifyStats = function(ctx, stats) stats.move_speed = stats.move_speed * (1 + ctx.level * 0.1) end,
            tooltip = function(ctx) return { "Swift " .. ctx.level, "Feels light" } end,
        })"}});
    ScriptHost host(*fs);
    REQUIRE(host.loadScript("assets:/scripts/affixes/swift.lua"));
    std::map<std::string, double> stats{{"move_speed", 4.0}};
    CHECK(host.callHook("assets:/scripts/affixes/swift.lua", "modifyStats", {{"level", 2.0}}, stats));
    CHECK(stats["move_speed"] == doctest::Approx(4.8));
    CHECK_FALSE(host.callHook("assets:/scripts/affixes/swift.lua", "missing", {}, stats));
    const auto lines = host.callHookStrings("assets:/scripts/affixes/swift.lua", "tooltip", {{"level", 2.0}});
    REQUIRE(lines.size() == 2);
    CHECK(lines[0] == "Swift 2");
}

TEST_CASE("Hot reload replaces a script's handlers")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_hotreload_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "scripts");
    auto write = [&](const char* text)
    {
        std::ofstream(dir / "scripts" / "h.lua") << text;
    };
    write("bq.events.on('OnItemCrafted', function(e) e.v = 1 end)");
    vfs::Vfs fs;
    fs.mount("assets", std::make_unique<vfs::LooseFileSource>(dir));
    ScriptHost host(fs);
    host.setKnownEvents(sim::gameEventNames());
    host.loadDirectory("assets:/scripts");
    host.enableHotReload("assets:/scripts");
    ScriptTable p;
    host.dispatch("OnItemCrafted", p);
    CHECK(std::get<double>(p["v"]) == 1.0);

    std::this_thread::sleep_for(std::chrono::milliseconds(1100)); // coarse file timestamps
    write("bq.events.on('OnItemCrafted', function(e) e.v = 2 end)");
    CHECK(host.pollHotReload() == 1);
    CHECK(host.handlerCount("OnItemCrafted") == 1); // replaced, not added
    host.dispatch("OnItemCrafted", p);
    CHECK(std::get<double>(p["v"]) == 2.0);
    std::filesystem::remove_all(dir);
}
