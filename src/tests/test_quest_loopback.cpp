// Quests over real ENet (docs/QUESTS.md): talk to an NPC, accept, make progress by talking to
// another, hand it in for the rewards; read an item for a quest; abandon; and the checks that
// keep accepting and handing in tied to the dialog the server sent.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <glm/geometric.hpp>

#include <functional>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

// Two quests just for this test, next to the game's own.
constexpr const char* kTestQuests = R"({"quests":[
  {"id":"test_report_in","name":"Report In","giver":{"npc":"town_guard"},"turn_in":{"npc":"town_guard"},
   "objectives":[{"talk":"trader_npc"}],"rewards":{"xp":10,"gold":7,"items":[{"item":"coal","count":3}]}},
  {"id":"test_read_me","name":"Read Me","giver":{"item":"weathered_letter"},"turn_in":{"npc":"town_guard"},
   "objectives":[{"collect":"weathered_letter"}],"rewards":{"gold":5}}]})";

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

    explicit Harness(u16 p) : port(p)
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        auto overlay = std::make_unique<vfs::MemoryFileSource>("test quests");
        overlay->addText("data/quests/zz_test.json", kTestQuests);
        assets.vfs.mount("assets", std::move(overlay), 1000);
        std::string err;
        content = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(content, err);
        REQUIRE(content->quests.find("test_report_in"));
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
    void settle(double s)
    {
        pumpUntil(s, [] { return false; });
    }
    net::ActionResult act(sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints = {}, std::vector<std::string> strs = {})
    {
        const u32 id = b.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(pumpUntil(5.0, [&] { return b.result(id).has_value(); }));
        settle(0.2);
        return *b.result(id);
    }
};

const net::QuestOffer::Entry* entry(const sim::BotClient& b, const std::string& quest)
{
    if (!b.questOffer()) return nullptr;
    for (const auto& e : b.questOffer()->entries)
        if (e.quest == quest) return &e;
    return nullptr;
}

const net::QuestLogState::Active* active(const sim::BotClient& b, const std::string& quest)
{
    if (!b.questLog()) return nullptr;
    for (const auto& a : b.questLog()->active)
        if (a.id == quest) return &a;
    return nullptr;
}

bool done(const sim::BotClient& b, const std::string& quest)
{
    return b.questLog() && std::find(b.questLog()->done.begin(), b.questLog()->done.end(), quest) != b.questLog()->done.end();
}

} // namespace

TEST_CASE("quests over the network: talk, accept, progress, hand in, read, abandon")
{
    Harness h(27270);
    auto& a = h.addBot("Quester", {-6.5f, 2.5f}); // the dev trader stands at (-6.5, 4.5)
    REQUIRE(h.pumpUntil(10.0, [&] { return a.connected() && a.character() && a.haveInventory() && a.questLog() && h.server->vendors().size() == 2; }));
    h.settle(0.5);
    net::NetId trader = 0;
    for (net::NetId v : h.server->vendors())
        if (const sim::Combatant* c = h.server->combatantOf(v); c && std::abs(c->position.x + 6.5f) < 0.6f) trader = v;
    REQUIRE(trader);
    glm::vec3 me{0.0f};
    for (const auto& p : h.server->players())
        if (p.id == a.entityId()) me = p.position;
    const net::NetId guard = h.server->spawnCreature("town_guard", me + glm::vec3(2.0f, 0.0f, 0.0f));
    const net::NetId farGuard = h.server->spawnCreature("town_guard", me + glm::vec3(30.0f, 0.0f, 0.0f));
    REQUIRE(guard);
    REQUIRE(farGuard);
    for (net::NetId g : {guard, farGuard}) h.server->combatantOf(g)->npc = true; // as town anchors spawn them
    h.settle(0.3);

    // Talking: the guard's quests, not too far away, and not a mob.
    CHECK_FALSE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(farGuard)}).ok);
    CHECK_FALSE(h.act(a, net::ActionKind::QuestAccept, {}, {"test_report_in"}).ok); // nothing was offered yet
    REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(guard)}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return entry(a, "test_report_in") != nullptr; }));
    CHECK(a.questOffer()->name == "Town Guard");
    CHECK(entry(a, "test_report_in")->state == net::QuestOfferState::Offer);
    CHECK_FALSE(h.act(a, net::ActionKind::QuestAccept, {}, {"test_read_me"}).ok); // not this giver's
    CHECK_FALSE(h.act(a, net::ActionKind::QuestComplete, {}, {"test_report_in"}).ok);
    REQUIRE(h.act(a, net::ActionKind::QuestAccept, {}, {"test_report_in"}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return active(a, "test_report_in") != nullptr; }));
    CHECK(active(a, "test_report_in")->progress == std::vector<u16>{0});
    CHECK_FALSE(h.act(a, net::ActionKind::QuestAccept, {}, {"test_report_in"}).ok); // already on it

    // Talking to the trader is the objective; it has no quests, so its shop opens instead.
    REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(trader)}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return active(a, "test_report_in") && active(a, "test_report_in")->progress == std::vector<u16>{1}; }));
    CHECK(h.pumpUntil(2.0, [&] { return a.vendor().has_value(); }));
    CHECK_FALSE(h.act(a, net::ActionKind::QuestComplete, {}, {"test_report_in"}).ok); // the trader isn't who it goes back to

    // Back to the guard: ready to hand in.
    const u64 gold = h.server->goldOf(a.entityId());
    const u32 coal = h.server->inventoryOf(a.entityId())->count("coal");
    REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(guard)}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return entry(a, "test_report_in") && entry(a, "test_report_in")->state == net::QuestOfferState::TurnIn; }));
    REQUIRE(h.act(a, net::ActionKind::QuestComplete, {}, {"test_report_in"}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return done(a, "test_report_in"); }));
    CHECK_FALSE(active(a, "test_report_in"));
    CHECK(h.server->goldOf(a.entityId()) == gold + 7);
    CHECK(h.server->inventoryOf(a.entityId())->count("coal") == coal + 3);
    CHECK_FALSE(h.act(a, net::ActionKind::QuestComplete, {}, {"test_report_in"}).ok); // only once
    REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(guard)}).ok);
    h.settle(0.2);
    CHECK_FALSE(entry(a, "test_report_in")); // done: not offered again

    // An item gives a quest: read it from the bag.
    Inventory* inv = h.server->inventoryOf(a.entityId());
    REQUIRE(inv);
    REQUIRE(inv->add({"weathered_letter", "", 1}, h.content->items) == 0);
    h.settle(0.3);
    int slot = -1;
    for (int i = 0; i < kInventorySlots && slot < 0; ++i)
        if (const auto* st = std::get_if<ItemStack>(&inv->at(i)); st && st->item == "weathered_letter") slot = i;
    REQUIRE(slot >= 0);
    CHECK_FALSE(h.act(a, net::ActionKind::UseItem, {static_cast<i32>(slot == 0 ? 1 : 0)}).ok); // not that slot
    REQUIRE(h.act(a, net::ActionKind::UseItem, {slot}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return entry(a, "test_read_me") != nullptr; }));
    CHECK(a.questOffer()->source == static_cast<u8>(QuestSourceKind::Item));
    REQUIRE(h.act(a, net::ActionKind::QuestAccept, {}, {"test_read_me"}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return active(a, "test_read_me") != nullptr; }));
    CHECK(h.act(a, net::ActionKind::QuestAbandon, {}, {"test_read_me"}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return active(a, "test_read_me") == nullptr; }));
    CHECK_FALSE(h.act(a, net::ActionKind::QuestAbandon, {}, {"test_read_me"}).ok);

    // Read it again, take it to the guard: the letter is handed over.
    REQUIRE(h.act(a, net::ActionKind::UseItem, {slot}).ok);
    REQUIRE(h.act(a, net::ActionKind::QuestAccept, {}, {"test_read_me"}).ok);
    REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(guard)}).ok);
    REQUIRE(h.pumpUntil(2.0, [&] { return entry(a, "test_read_me") && entry(a, "test_read_me")->state == net::QuestOfferState::TurnIn; }));
    REQUIRE(h.act(a, net::ActionKind::QuestComplete, {}, {"test_read_me"}).ok);
    CHECK(h.pumpUntil(2.0, [&] { return done(a, "test_read_me"); }));
    CHECK(inv->count("weathered_letter") == 0);
}
