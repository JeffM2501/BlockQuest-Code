// Action bar (ADR-0015): the model and its save format, the ActionBarState message, and the
// server keeping each character's bar (validated edits, restored on reconnect and from disk).
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/items/ActionBar.h"
#include "bq/net/ItemMessages.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <thread>

using namespace bq;

namespace
{

std::optional<GameContent> loadContent(vfs::AssetSystem& assets)
{
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    return content;
}

} // namespace

TEST_CASE("Action bar: validation, defaults and the save format")
{
    vfs::AssetSystem assets;
    auto content = loadContent(assets);
    const ItemDatabase& db = content->items;

    CHECK(validateBarSlot({}, db).empty());
    CHECK(validateBarSlot({BarKind::Action, "interact"}, db).empty());
    CHECK(validateBarSlot({BarKind::Action, "attack"}, db).empty());
    CHECK(validateBarSlot({BarKind::Item, "workbench"}, db).find("crafting menu") != std::string::npos); // placed from the crafting menu
    CHECK_FALSE(validateBarSlot({BarKind::Action, "fireball"}, db).empty()); // not an action (yet)
    CHECK_FALSE(validateBarSlot({BarKind::Item, "oak_log"}, db).empty());    // not placeable
    CHECK(validateBarSlot({BarKind::Item, "minor_healing_potion"}, db).empty()); // consumables too (Stage 9)
    CHECK_FALSE(validateBarSlot({BarKind::Item, "no_such_item"}, db).empty());
    CHECK_FALSE(validateBarSlot({BarKind::Empty, "interact"}, db).empty());
    for (const ActionDef& a : actionDefs()) CHECK(findAction(a.id) == &a);

    // Default: Auto Attack, then Interact; placeables carried stay off it (the crafting menu has them).
    Inventory inv;
    inv.add({"oak_log", {}, 5}, db);
    inv.add({"forge", {}, 1}, db);
    inv.add({"lantern_kit", {}, 2}, db);
    const ActionBar bar = defaultActionBar(inv, db);
    CHECK(bar[0] == BarSlot{BarKind::Action, "attack"});
    CHECK(bar[1] == BarSlot{BarKind::Action, "interact"});
    for (size_t i = 2; i < bar.size(); ++i) CHECK(bar[i].kind == BarKind::Empty);
    // Bars saved before Auto Attack get it: the first slot if free, else the first free one.
    ActionBar old;
    old[0] = {BarKind::Action, "interact"};
    CHECK(ensureAutoAttack(old));
    CHECK(old[1] == BarSlot{BarKind::Action, "attack"});
    CHECK_FALSE(ensureAutoAttack(old));
    ActionBar full;
    for (auto& s : full) s = {BarKind::Action, "camera"};
    CHECK_FALSE(ensureAutoAttack(full));

    // Round trip, and stale or malformed entries load as empty slots.
    ActionBar b2 = bar;
    b2[11] = {BarKind::Action, "camera"};
    const auto back = actionBarFromJson(actionBarToJson(b2), db);
    REQUIRE(back);
    CHECK(*back == b2);
    const auto stale = actionBarFromJson(
        R"({"version":1,"slots":[{"action":"gone"},{"item":"oak_log"},{"item":"forge"},7,{"action":1},{"a":"b","c":"d"},{"action":"fly"}]})", db);
    REQUIRE(stale);
    CHECK((*stale)[0].kind == BarKind::Empty);
    CHECK((*stale)[1].kind == BarKind::Empty);
    CHECK((*stale)[2].kind == BarKind::Empty); // placeables left the bar for the crafting menu
    CHECK((*stale)[3].kind == BarKind::Empty);
    CHECK((*stale)[6] == BarSlot{BarKind::Action, "fly"});
    CHECK_FALSE(actionBarFromJson("not json", db));
    CHECK_FALSE(actionBarFromJson(R"({"slots": 3})", db));
}

TEST_CASE("ActionBarState round-trips; malformed packets are rejected")
{
    net::ActionBarState m;
    m.bar[0] = {BarKind::Action, "interact"};
    m.bar[5] = {BarKind::Item, "campfire_kit"};
    const auto p = net::encode(m);
    const auto d = net::decodeActionBarState(p);
    REQUIRE(d);
    CHECK(d->bar == m.bar);

    auto bad = p;
    bad[1] = 11; // wrong slot count
    CHECK_FALSE(net::decodeActionBarState(bad));
    bad = p;
    bad[2] = 9; // unknown kind
    CHECK_FALSE(net::decodeActionBarState(bad));
    bad = p;
    bad.push_back(0); // trailing byte
    CHECK_FALSE(net::decodeActionBarState(bad));
    bad = p;
    bad.resize(bad.size() - 1);
    CHECK_FALSE(net::decodeActionBarState(bad));
    // An empty slot with an id is malformed too.
    net::Packet odd = {static_cast<u8>(net::MessageType::ActionBarState), static_cast<u8>(kActionBarSlots)};
    for (int i = 0; i < kActionBarSlots; ++i)
    {
        odd.push_back(0);
        if (i == 0)
        {
            odd.push_back(1);
            odd.push_back(0);
            odd.push_back('x');
        }
        else
        {
            odd.push_back(0);
            odd.push_back(0);
        }
    }
    CHECK_FALSE(net::decodeActionBarState(odd));

    for (auto k : {net::ActionKind::SetBarSlot, net::ActionKind::SwapBarSlots})
    {
        net::PlayerAction a;
        a.kind = k;
        a.ints = {1, 2};
        CHECK(net::decodePlayerAction(net::encode(a)).has_value());
    }
}

TEST_CASE("Loopback: the server keeps each character's action bar")
{
    vfs::AssetSystem assets;
    auto content = loadContent(assets);
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_actionbars";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    JobSystem jobs;
    auto makeServer = [&]
    {
        sim::GameServerConfig cfg;
        cfg.host.port = 27220;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content->contentHash;
        cfg.host.tickRate = 20;
        cfg.starterKit = sim::demoStarterKit();
        cfg.dataDir = dir;
        return std::make_unique<sim::GameServer>(*content, 1337, jobs, cfg);
    };
    auto makeBot = [&](const char* name)
    {
        sim::BotConfig b;
        b.port = 27220;
        b.name = name;
        b.contentHash = content->contentHash;
        b.streamRadius = 2;
        b.stationary = true;
        auto bot = std::make_unique<sim::BotClient>(b);
        REQUIRE(bot->start());
        return bot;
    };

    auto server = makeServer();
    REQUIRE(server->start());
    std::vector<sim::BotClient*> bots;
    const auto start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;
    auto pumpUntil = [&](double timeout, const std::function<bool()>& done)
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
    };

    auto a = makeBot("Barkeeper");
    bots = {a.get()};
    REQUIRE(pumpUntil(10.0, [&]
    { return a->actionBar().has_value(); }));
    // A new character's bar: Auto Attack and Interact; the starter kit's placeables stay off it.
    CHECK((*a->actionBar())[0] == BarSlot{BarKind::Action, "attack"});
    CHECK((*a->actionBar())[1] == BarSlot{BarKind::Action, "interact"});
    for (size_t i = 2; i < kActionBarSlots; ++i) CHECK((*a->actionBar())[i].kind == BarKind::Empty);

    auto act = [&](net::ActionKind kind, std::vector<i32> ints, std::vector<std::string> strs = {})
    {
        const u32 id = a->sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(pumpUntil(5.0, [&]
        { return a->result(id).has_value(); }));
        pumpUntil(0.15, []
        { return false; }); // the ActionBarState follows the result
        return *a->result(id);
    };
    CHECK(act(net::ActionKind::SetBarSlot, {11}, {"action", "camera"}).ok);
    CHECK_FALSE(act(net::ActionKind::SetBarSlot, {10}, {"item", "oak_log"}).ok);
    CHECK_FALSE(act(net::ActionKind::SetBarSlot, {10}, {"item", "workbench"}).ok); // the crafting menu places it
    CHECK_FALSE(act(net::ActionKind::SetBarSlot, {10}, {"action", "fireball"}).ok);
    CHECK_FALSE(act(net::ActionKind::SetBarSlot, {12}, {"action", "fly"}).ok);
    CHECK_FALSE(act(net::ActionKind::SetBarSlot, {3}, {"bogus", "fly"}).ok);
    CHECK(act(net::ActionKind::SwapBarSlots, {0, 11}).ok);
    CHECK(act(net::ActionKind::SetBarSlot, {4}, {"", ""}).ok);
    ActionBar expected = *server->actionBarOf(a->entityId());
    CHECK(expected[0] == BarSlot{BarKind::Action, "camera"});
    CHECK(expected[11] == BarSlot{BarKind::Action, "attack"});
    CHECK(expected[4].kind == BarKind::Empty);
    CHECK(*a->actionBar() == expected);
    CHECK(std::filesystem::exists(dir / "game.db"));

    // Reconnecting with the same name restores it; another name gets the default.
    a->stop();
    REQUIRE(pumpUntil(5.0, [&]
    { return server->playerCount() == 0; }));
    auto a2 = makeBot("Barkeeper");
    auto other = makeBot("Newcomer");
    bots = {a2.get(), other.get()};
    REQUIRE(pumpUntil(10.0, [&]
    { return a2->actionBar().has_value() && other->actionBar().has_value(); }));
    CHECK(*a2->actionBar() == expected);
    CHECK((*other->actionBar())[1] == BarSlot{BarKind::Action, "interact"});

    // A restarted server reads it back from disk.
    a2->stop();
    other->stop();
    pumpUntil(1.0, [&]
    {
        return server->playerCount() == 0;
    });
    bots.clear();
    server->shutdown();
    server = makeServer();
    REQUIRE(server->start());
    auto a3 = makeBot("Barkeeper");
    bots = {a3.get()};
    REQUIRE(pumpUntil(10.0, [&]
    { return a3->actionBar().has_value(); }));
    CHECK(*a3->actionBar() == expected);
    a3->stop();
    pumpUntil(0.5, []
    {
        return false;
    });
    bots.clear();
    server->shutdown();
    std::filesystem::remove_all(dir, ec);
}
