// Factions (Stage 11, milestone 1; docs/FACTIONS.md): the data, the hostility matrix and the
// shipped content's rules. Milestone 2: standing tiers, RepState, character_reputation (schema
// v7), and over real ENet standing from kills, quests and the dev action, kept over a restart.
#include <doctest.h>

#include "bq/combat/Factions.h"
#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/items/Crafting.h"
#include "bq/items/GearRoller.h"
#include "bq/net/FactionMessages.h"
#include "bq/net/QuestMessages.h"
#include "bq/net/SocialMessages.h"
#include "bq/persist/CharacterStore.h"
#include "bq/script/ScriptHost.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include "ServerTestUtil.h"

#include <sol/sol.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>

using namespace bq;

namespace
{

const GameContent& shipped()
{
    static vfs::AssetSystem assets;
    static std::optional<GameContent> c;
    if (!c)
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        c = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(c, err);
    }
    return *c;
}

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

    Harness(u16 p, std::filesystem::path dir) : port(p), dataDir(std::move(dir))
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
        cfg.devVendors = true; // milestone 3: the dev trader near world spawn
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
    net::ActionResult act(sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints = {}, std::vector<std::string> strs = {})
    {
        const u32 id = b.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        pumpUntil(0.15, []
        { return false; });
        return *b.result(id);
    }
};

} // namespace

TEST_CASE("Factions: parsing, the symmetric matrix and attitudes to players (milestone 1)")
{
    FactionDatabase db;
    std::string err;
    REQUIRE_MESSAGE(db.parse(R"({ "factions": [
        { "id": "town", "name": "Town", "enemies": ["wolves"] },
        { "id": "wolves", "players": "hostile" },
        { "id": "bandits", "players": "hostile", "enemies": ["town", "wolves"] } ] })",
                        &err),
        err);
    REQUIRE(db.factions().size() == 3);
    const auto town = db.index("town"), wolves = db.index("wolves"), bandits = db.index("bandits");
    CHECK(town == 1);
    CHECK(db.index("nobody") == FactionDatabase::kNone);
    CHECK(db.at(wolves)->name == "wolves"); // the name defaults to the id
    CHECK(db.at(FactionDatabase::kNone) == nullptr);
    // Listed one way, enemies both ways.
    CHECK(db.enemies(town, wolves));
    CHECK(db.enemies(wolves, town));
    CHECK(db.enemies(town, bandits));
    CHECK(db.enemies(wolves, bandits));
    CHECK_FALSE(db.enemies(town, town));
    CHECK_FALSE(db.enemies(town, FactionDatabase::kNone));
    CHECK_FALSE(db.hostileToPlayers(town)); // neutral by default
    CHECK(db.hostileToPlayers(wolves));
    CHECK_FALSE(db.hostileToPlayers(FactionDatabase::kNone));

    auto refused = [](const char* json, const char* what)
    {
        FactionDatabase d;
        std::string e;
        CHECK_FALSE(d.parse(json, &e));
        CHECK_MESSAGE(e.find(what) != std::string::npos, e);
    };
    refused(R"({ "factions": [ { "id": "a", "enemies": ["b"] } ] })", "is no faction");
    refused(R"({ "factions": [ { "id": "a", "enemies": ["a"] } ] })", "its own enemy");
    refused(R"({ "factions": [ { "id": "a" }, { "id": "a" } ] })", "listed twice");
    refused(R"({ "factions": [ { "id": "a", "players": "friendly" } ] })", "players must be");
    refused(R"({ "factions": [ { "name": "no id" } ] })", "id");
    refused(R"({ "nothing": [] })", "factions");
}

TEST_CASE("Factions: the shipped factions and every creature's (milestone 1)")
{
    const GameContent& c = shipped();
    const FactionDatabase& f = c.factions;
    for (const char* id : {"townsfolk", "wild_beasts", "bandits", "undead", "training", "artificers_guild", "bounty_hunters_guild", "mages_guild", "thieves_guild"})
        CHECK_MESSAGE(f.find(id), id);
    // The matrix is symmetric and nobody is its own enemy.
    for (size_t a = 1; a <= f.factions().size(); ++a)
        for (size_t b = 1; b <= f.factions().size(); ++b)
        {
            const auto ia = static_cast<FactionDatabase::Index>(a), ib = static_cast<FactionDatabase::Index>(b);
            CHECK(f.enemies(ia, ib) == f.enemies(ib, ia));
            if (a == b) CHECK_FALSE(f.enemies(ia, ib));
        }
    CHECK(f.enemies(f.index("townsfolk"), f.index("bandits")));
    CHECK(f.enemies(f.index("townsfolk"), f.index("wild_beasts")));
    CHECK(f.enemies(f.index("townsfolk"), f.index("undead")));
    // Every creature names a faction: npcs (and, milestone 11, passive escorts) a neutral one, the
    // rest (monsters, dummies) one that fights players, so the Stage 6A rule still holds.
    for (const auto& cr : c.combat.creatures())
    {
        CAPTURE(cr.id);
        REQUIRE_FALSE(cr.faction.empty());
        const auto i = f.index(cr.faction);
        REQUIRE(i != FactionDatabase::kNone);
        CHECK(f.hostileToPlayers(i) == !(cr.npc || cr.passive));
    }
    CHECK(c.combat.creature("wolf")->faction == "wild_beasts");
    CHECK(c.combat.creature("skeleton")->faction == "undead");
    CHECK(c.combat.creature("town_guard")->faction == "townsfolk");
}

TEST_CASE("Reputation: tiers, kill reputation, RepState and the save (milestone 2)")
{
    FactionDatabase db;
    std::string err;
    REQUIRE_MESSAGE(db.parse(R"({ "factions": [ { "id": "town" }, { "id": "beasts", "players": "hostile", "reputation": false, "kill_reputation": { "town": 4 } } ] })", &err), err);
    // The stage's default tiers.
    REQUIRE(db.tiers().size() == 5);
    CHECK(db.tierAt(-3000).id == "hostile");
    CHECK(db.tierAt(-1001).id == "hostile");
    CHECK(db.tierAt(-1000).id == "neutral");
    CHECK(db.tierAt(0).id == "neutral");
    CHECK(db.tierAt(499).id == "neutral");
    CHECK(db.tierAt(500).id == "friendly");
    CHECK(db.tierAt(1500).id == "honored");
    CHECK(db.tierAt(3000).id == "exalted");
    CHECK(db.tierIndex("friendly") == 2);
    CHECK(db.tierIndex("revered") == -1);
    CHECK(db.clampStanding(99999) == 3000);
    CHECK(db.clampStanding(-99999) == -3000);
    REQUIRE(db.tracked().size() == 1);
    CHECK(db.tracked().front()->id == "town");
    CHECK(db.find("beasts")->killReputation.at("town") == 4);
    // An empty database (no file) still reads standings.
    CHECK(FactionDatabase{}.tierAt(0).id == "neutral");

    // Custom tiers, and the refusals.
    REQUIRE_MESSAGE(db.parse(R"({ "standing": { "min": -10, "max": 10, "tiers": [ { "id": "low", "from": -10 }, { "id": "mid", "name": "Middling", "from": 0 } ] }, "factions": [] })", &err), err);
    CHECK(db.tierAt(5).name == "Middling");
    CHECK(db.tierAt(-1).name == "low");
    auto refused = [](const char* json, const char* what)
    {
        FactionDatabase d;
        std::string e;
        CHECK_FALSE(d.parse(json, &e));
        CHECK_MESSAGE(e.find(what) != std::string::npos, e);
    };
    refused(R"({ "standing": { "min": 5 }, "factions": [] })", "below 0");
    refused(R"({ "standing": { "tiers": [ { "id": "a", "from": 0 } ] }, "factions": [] })", "start at min");
    refused(R"({ "standing": { "tiers": [ { "id": "a", "from": -3000 }, { "id": "b", "from": -3000 } ] }, "factions": [] })", "higher than");
    refused(R"({ "standing": { "tiers": [ { "id": "a", "from": -3000 }, { "id": "a", "from": 0 } ] }, "factions": [] })", "twice");
    refused(R"({ "factions": [ { "id": "a", "kill_reputation": { "b": 1 } } ] })", "no faction");
    refused(R"({ "factions": [ { "id": "a", "reputation": false }, { "id": "b", "kill_reputation": { "a": 1 } } ] })", "no reputation");
    refused(R"({ "factions": [ { "id": "a" }, { "id": "b", "kill_reputation": { "a": 0 } } ] })", "not 0");

    // Shipped: monsters track no standing and pay townsfolk standing when killed.
    const GameContent& c = shipped();
    CHECK_FALSE(c.factions.find("bandits")->reputation);
    CHECK(c.factions.find("townsfolk")->reputation);
    CHECK(c.factions.find("bandits")->killReputation.at("townsfolk") > 0);
    CHECK(c.factions.find("wild_beasts")->killReputation.at("townsfolk") > 0);
    const QuestDef* wolves = c.quests.find("wolves_at_the_gate");
    REQUIRE(wolves);
    REQUIRE(wolves->reward.reputation.size() == 1);
    CHECK(rewardText(wolves->reward, c.items, ", ", &c.factions).find("+150 Townsfolk") != std::string::npos);

    // The message.
    net::RepState m;
    m.full = true;
    m.standings = {{"townsfolk", 820}, {"thieves_guild", -1400}};
    const auto d = net::decodeRepState(net::encode(m));
    REQUIRE(d);
    CHECK(d->full);
    REQUIRE(d->standings.size() == 2);
    CHECK(d->standings[1].faction == "thieves_guild");
    CHECK(d->standings[1].standing == -1400);
    auto cut = net::encode(m);
    cut.pop_back();
    CHECK_FALSE(net::decodeRepState(cut));
    auto badFull = net::encode(m);
    badFull[1] = 2;
    CHECK_FALSE(net::decodeRepState(badFull));

    // The save (character_reputation, schema v7).
    persist::Database pdb;
    REQUIRE(pdb.open(":memory:"));
    REQUIRE(persist::store::migrate(pdb));
    CHECK(pdb.userVersion() == persist::kGameSchemaVersion);
    REQUIRE(persist::store::upsertAccount(pdb, {"hero", "Hero", "", "", 0, 0}));
    persist::CharacterRecord rec;
    rec.reputation = {{"thieves_guild", -1400}, {"townsfolk", 820}};
    const persist::store::SaveRow row{"hero", rec, false};
    REQUIRE(persist::store::saveCharacters(pdb, std::span(&row, 1)));
    auto back = persist::store::loadCharacter(pdb, "hero");
    REQUIRE(back);
    CHECK(back->reputation == rec.reputation);
    rec.reputation = {{"townsfolk", 900}}; // a later save replaces them
    const persist::store::SaveRow row2{"hero", rec, false};
    REQUIRE(persist::store::saveCharacters(pdb, std::span(&row2, 1)));
    back = persist::store::loadCharacter(pdb, "hero");
    REQUIRE(back);
    CHECK(back->reputation == rec.reputation);
}

TEST_CASE("Reputation over the network: kills, the dev action, tier messages and a restart (milestone 2)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_reputation";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27304, dir);
        auto* a = &h.addBot("Hunter", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && a->haveReputation() && a->self().maxHealth > 0; }));
        CHECK(a->standing("townsfolk") == 0);

        // Killing a wolf pays the standings its faction names.
        REQUIRE(h.act(*a, net::ActionKind::SpawnCreature, {}, {"wolf"}).ok);
        net::NetId wolf = 0; // the dev vendors are creatures too
        for (net::NetId id : h.server->creatures())
            if (const sim::Combatant* cb = h.server->combatantOf(id); cb && !cb->npc) wolf = id;
        REQUIRE(wolf);
        h.server->debugKill(wolf, a->entityId());
        const auto& kill = h.content->factions.find("wild_beasts")->killReputation;
        REQUIRE(h.pumpUntil(5.0, [&]
        { return a->standing("townsfolk") == kill.at("townsfolk"); }));
        CHECK(a->standing("bounty_hunters_guild") == kill.at("bounty_hunters_guild"));

        // The dev action: refusals, one faction, then every faction; a new tier says so.
        CHECK_FALSE(h.act(*a, net::ActionKind::SetReputation, {100}, {"wild_beasts"}).ok); // tracks no standing
        CHECK_FALSE(h.act(*a, net::ActionKind::SetReputation, {100}, {"nobody"}).ok);
        auto r = h.act(*a, net::ActionKind::SetReputation, {600}, {"townsfolk"});
        REQUIRE(r.ok);
        CHECK(r.message.find("Friendly") != std::string::npos);
        REQUIRE(h.pumpUntil(5.0, [&]
        { return a->standing("townsfolk") == 600; }));
        CHECK(h.pumpUntil(2.0, [&]
        { return std::find(a->messages().begin(), a->messages().end(), "You are now Friendly with Townsfolk") != a->messages().end(); }));
        REQUIRE(h.act(*a, net::ActionKind::SetReputation, {-99999}, {"thieves_guild"}).ok);
        REQUIRE(h.pumpUntil(5.0, [&]
        { return a->standing("thieves_guild") == -3000; })); // clamped to min
        REQUIRE(h.act(*a, net::ActionKind::SetReputation, {0}, {"mages_guild"}).ok);
        CHECK(a->standing("mages_guild") == 0);

        h.restart();
        a = &h.addBot("Hunter", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && a->haveReputation(); }));
        CHECK(a->standing("townsfolk") == 600);
        CHECK(a->standing("thieves_guild") == -3000);
        CHECK(a->standing("bounty_hunters_guild") == kill.at("bounty_hunters_guild"));

        // Every faction at once.
        REQUIRE(h.act(*a, net::ActionKind::SetReputation, {2500}, {""}).ok);
        REQUIRE(h.pumpUntil(5.0, [&]
        { return a->standing("artificers_guild") == 2500 && a->standing("townsfolk") == 2500; }));
        h.bots.clear();
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Reputation unlocks: discounts, service, tier locks and their checks (milestone 3)")
{
    const GameContent& c = shipped();
    const FactionDatabase& f = c.factions;
    // Discounts and service by tier.
    CHECK_FALSE(f.tierAt(-2000).service);
    CHECK(f.tierAt(0).service);
    CHECK(f.tierAt(0).discount == 0.0);
    CHECK(f.tierAt(600).discount == doctest::Approx(0.05));
    CHECK(f.tierAt(1600).discount == doctest::Approx(0.10));
    CHECK(f.tierAt(3000).discount == doctest::Approx(0.15));
    CHECK(f.reaches(500, "friendly"));
    CHECK_FALSE(f.reaches(499, "friendly"));
    CHECK(f.reaches(-3000, "hostile"));
    CHECK_FALSE(f.reaches(3000, "nonsense"));

    // The shipped locks: the trainers' rarer recipe scrolls need Friendly with Townsfolk.
    const VendorDef* smith = c.items.vendor("smith_trainer");
    REQUIRE(smith);
    CHECK(vendorFaction(c, *smith) == "townsfolk");
    const auto it = std::find_if(smith->sells.begin(), smith->sells.end(), [](const VendorEntry& e)
    { return e.item == "recipe_gravesteel"; });
    REQUIRE(it != smith->sells.end());
    CHECK(it->needsTier == "friendly");
    // Stage 12 milestone 11: the guilds' own vendors price and lock by the guild.
    REQUIRE(c.items.vendor("shrine_keeper"));
    CHECK(vendorFaction(c, *c.items.vendor("shrine_keeper")) == "temple");
    const VendorDef* enchanter = c.items.vendor("enchanter_trainer");
    REQUIRE(enchanter);
    CHECK(vendorFaction(c, *enchanter) == "mages_guild");
    CHECK(std::any_of(enchanter->sells.begin(), enchanter->sells.end(), [](const VendorEntry& e)
    { return e.item == "recipe_woodsman" && e.needsTier == "friendly"; }));
    const QuestDef* trust = c.quests.find("the_guards_trust");
    REQUIRE(trust);
    CHECK(trust->requiresFaction == "townsfolk");
    CHECK(trust->requiresTier == "friendly");

    // Refusals.
    auto refused = [](const char* json)
    {
        FactionDatabase db;
        std::string err;
        return !db.parse(json, &err) && !err.empty();
    };
    CHECK(refused(R"({"standing":{"min":-10,"max":10,"tiers":[{"id":"a","from":-10,"discount":0.6}]},"factions":[]})"));
    CHECK(refused(R"({"standing":{"min":-10,"max":10,"tiers":[{"id":"a","from":-10,"discount":-0.1}]},"factions":[]})"));
    FactionDatabase ok;
    std::string err;
    REQUIRE_MESSAGE(ok.parse(R"({"standing":{"min":-10,"max":10,"tiers":[{"id":"a","from":-10,"service":false},{"id":"b","from":0,"discount":0.25}]},"factions":[]})", &err), err);
    CHECK_FALSE(ok.tierAt(-5).service);
    CHECK(ok.tierAt(5).discount == doctest::Approx(0.25));
}

TEST_CASE("Reputation unlocks over the network: prices, a Hostile npc and a quest that needs a tier (milestone 3)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_rep_unlocks";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27305, dir);
        auto& a = h.addBot("Patron", {-6.5f, 2.5f}); // the dev trader stands at (-6.5, 4.5)
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a.connected() && a.haveReputation() && a.self().maxHealth > 0 && h.server->vendors().size() == 3; }));
        net::NetId trader = 0;
        for (net::NetId v : h.server->vendors())
            if (const sim::Combatant* cb = h.server->combatantOf(v); cb && std::abs(cb->position.x + 6.5f) < 0.6f) trader = v;
        REQUIRE(trader);
        REQUIRE(h.act(a, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
        h.pumpUntil(1.2, []
        { return false; });

        // Neutral: list prices.
        REQUIRE(h.act(a, net::ActionKind::VendorOpen, {static_cast<i32>(trader)}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return a.vendor().has_value() && a.vendor()->vendor == trader; }));
        REQUIRE(!a.vendor()->items.empty());
        CHECK(a.vendor()->discount == 0);
        std::vector<u32> base;
        for (const auto& it : a.vendor()->items) base.push_back(it.price);

        // Honored: 10 % off, rounded up, never below 1.
        REQUIRE(h.act(a, net::ActionKind::SetReputation, {1500}, {"townsfolk"}).ok);
        REQUIRE(h.act(a, net::ActionKind::VendorOpen, {static_cast<i32>(trader)}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return a.vendor().has_value() && a.vendor()->discount == 10; }));
        for (size_t i = 0; i < base.size(); ++i)
        {
            const u32 want = std::max<u32>(1, static_cast<u32>(std::ceil(base[i] * 0.9 - 1e-9)));
            CHECK(a.vendor()->items[i].price == want);
            CHECK(a.vendor()->items[i].locked.empty());
        }

        // Hostile: no talk, no trade.
        REQUIRE(h.act(a, net::ActionKind::SetReputation, {-2000}, {"townsfolk"}).ok);
        auto r = h.act(a, net::ActionKind::VendorOpen, {static_cast<i32>(trader)});
        CHECK_FALSE(r.ok);
        CHECK(r.message.find("Hostile with Townsfolk") != std::string::npos);
        CHECK_FALSE(h.act(a, net::ActionKind::VendorBuy, {static_cast<i32>(trader), 0, 1}).ok);
        CHECK_FALSE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(trader)}).ok);

        // A quest that needs Friendly: not offered below it, refused, then offered.
        REQUIRE(h.act(a, net::ActionKind::SetReputation, {0}, {"townsfolk"}).ok);
        REQUIRE(h.act(a, net::ActionKind::SetLevel, {5}).ok);
        const net::NetId guard = h.server->spawnCreature("town_guard", a.position() + glm::vec3(2.0f, 0.0f, 0.0f));
        REQUIRE(guard);
        auto offers = [&]
        {
            const auto& o = a.questOffer();
            return o && std::any_of(o->entries.begin(), o->entries.end(), [](const net::QuestOffer::Entry& e)
            { return e.quest == "the_guards_trust"; });
        };
        REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(guard)}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return a.questOffer().has_value(); }));
        CHECK_FALSE(offers());
        r = h.act(a, net::ActionKind::QuestAccept, {}, {"the_guards_trust"});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "Requires Friendly with Townsfolk");
        REQUIRE(h.act(a, net::ActionKind::SetReputation, {500}, {"townsfolk"}).ok);
        REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(guard)}).ok);
        CHECK(h.pumpUntil(3.0, offers));
        CHECK(h.act(a, net::ActionKind::QuestAccept, {}, {"the_guards_trust"}).ok);
        h.bots.clear();
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Guards: they fight monsters, leave Neutral players alone, attack Hostile ones and go back to their post (milestone 4)")
{
    const GameContent& c = shipped();
    const CreatureDef* gd = c.combat.creature("town_guard");
    REQUIRE(gd);
    CHECK(gd->guard);
    CHECK(gd->npc);
    CHECK(gd->damage > 0.0); // patrol counts per town type: test_townsfolk.cpp

    const auto dir = std::filesystem::temp_directory_path() / "bq_test_guards";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27306, dir);
        auto& a = h.addBot("Watched", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a.connected() && a.haveReputation() && a.self().maxHealth > 0; }));
        REQUIRE(h.act(a, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
        h.pumpUntil(1.0, []
        { return false; });
        const glm::vec3 me = h.server->combatantOf(a.entityId())->position;

        // A wolf by a guard, away from the player: the guard kills it, and nobody earns its standing.
        const glm::vec3 post = me + glm::vec3(24.0f, 0.0f, 0.0f);
        const net::NetId guard = h.server->spawnCreature("town_guard", post);
        REQUIRE(guard);
        CHECK(h.server->combatantOf(guard)->guard);
        CHECK(h.server->combatantOf(guard)->npc);
        const net::NetId wolf = h.server->spawnCreature("wolf", post + glm::vec3(6.0f, 0.0f, 0.0f));
        REQUIRE(wolf);
        REQUIRE(h.pumpUntil(30.0, [&]
        {
            const sim::Combatant* w = h.server->combatantOf(wolf);
            return !w || !w->alive();
        }));
        CHECK(a.standing("townsfolk") == 0);
        CHECK(h.server->combatantOf(guard)->alive());

        // Neutral: the guard leaves the player alone, and the player can't hurt it.
        const sim::Combatant* pc = h.server->combatantOf(a.entityId());
        h.server->debugTeleport(a.entityId(), post + glm::vec3(0.0f, 0.0f, 3.0f));
        h.pumpUntil(3.0, []
        { return false; });
        pc = h.server->combatantOf(a.entityId());
        CHECK(pc->vitals.health == pc->vitals.maxHealth);

        // Hostile: it attacks.
        REQUIRE(h.act(a, net::ActionKind::SetReputation, {-2000}, {"townsfolk"}).ok);
        CHECK(h.pumpUntil(10.0, [&]
        {
            const sim::Combatant* p = h.server->combatantOf(a.entityId());
            return p->vitals.health < p->vitals.maxHealth;
        }));

        // Out of its reach: it gives up and walks back to its post.
        h.server->debugTeleport(a.entityId(), me - glm::vec3(30.0f, 0.0f, 0.0f));
        CHECK(h.pumpUntil(30.0, [&]
        {
            const sim::Combatant* g = h.server->combatantOf(guard);
            return g && std::hypot(g->position.x - post.x, g->position.z - post.z) < 1.6f;
        }));
        h.bots.clear();
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Priests: heal and cure from the dialog, once per cooldown (milestone 5)")
{
    // The dialog flag and its wait on the wire.
    net::QuestOffer o;
    o.entity = 7;
    o.name = "Temple Priest";
    o.bind = true;
    o.heals = true;
    o.healReadyIn = 42;
    const auto back = net::decodeQuestOffer(net::encode(o));
    REQUIRE(back);
    CHECK(back->heals);
    CHECK(back->healReadyIn == 42);
    CHECK(back->bind);
    o.heals = false;
    CHECK_FALSE(net::decodeQuestOffer(net::encode(o))->heals);
    const CreatureDef* priest = shipped().combat.creature("priest_npc");
    REQUIRE(priest);
    CHECK(priest->heals);
    CHECK(shipped().config.priests.cooldownSeconds == 60.0);

    const auto dir = std::filesystem::temp_directory_path() / "bq_test_priests";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27307, dir);
        h.content->config.priests.cooldownSeconds = 3.0; // the server reads its content live
        auto& a = h.addBot("Pilgrim", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a.connected() && a.haveReputation() && a.self().maxHealth > 0; }));
        REQUIRE(h.act(a, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
        h.pumpUntil(1.0, []
        { return false; });
        REQUIRE(h.pumpUntil(20.0, [&] // the wolf must reach us
        { return test::clearTrees(*h.server, h.content->blockRegistry, -8, -8, 8, 8).has_value(); }));
        const glm::vec3 me = h.server->combatantOf(a.entityId())->position;
        const net::NetId pr = h.server->spawnCreature("priest_npc", me + glm::vec3(2.0f, 0.0f, 0.0f));
        REQUIRE(pr);

        // Talking: the dialog offers Heal, ready now.
        REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(pr)}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return a.questOffer().has_value() && a.questOffer()->heals; }));
        CHECK(a.questOffer()->healReadyIn == 0);
        auto r = h.act(a, net::ActionKind::PriestHeal, {static_cast<i32>(pr)});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "You're in good health");

        // Bitten: the priest heals, then makes you wait.
        const net::NetId wolf = h.server->spawnCreature("wolf", me + glm::vec3(-2.0f, 0.0f, 0.0f));
        REQUIRE(h.pumpUntil(15.0, [&]
        {
            const sim::Combatant* c = h.server->combatantOf(a.entityId());
            return c->vitals.health < c->vitals.maxHealth;
        }));
        h.server->debugKill(wolf, a.entityId());
        h.pumpUntil(0.3, []
        { return false; });
        r = h.act(a, net::ActionKind::PriestHeal, {static_cast<i32>(pr)});
        REQUIRE_MESSAGE(r.ok, r.message);
        const sim::Combatant* c = h.server->combatantOf(a.entityId());
        CHECK(c->vitals.health == c->vitals.maxHealth);
        CHECK(h.pumpUntil(2.0, [&]
        { return a.questOffer().has_value() && a.questOffer()->healReadyIn > 0; })); // the dialog shows the wait
        r = h.act(a, net::ActionKind::PriestHeal, {static_cast<i32>(pr)});
        CHECK_FALSE(r.ok);
        CHECK(r.message.find("again in") != std::string::npos);

        // Too far, not a priest, and Hostile with Townsfolk: refused.
        CHECK_FALSE(h.act(a, net::ActionKind::PriestHeal, {static_cast<i32>(a.entityId())}).ok);
        REQUIRE(h.act(a, net::ActionKind::SetReputation, {-2000}, {"townsfolk"}).ok);
        h.pumpUntil(3.5, []
        { return false; }); // the cooldown is over
        r = h.act(a, net::ActionKind::PriestHeal, {static_cast<i32>(pr)});
        CHECK_FALSE(r.ok);
        CHECK(r.message.find("won't deal with you") != std::string::npos);
        h.bots.clear();
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Organization quests: an org gives and takes quests through any of its npcs (milestone 7)")
{
    // The file form and its checks.
    QuestDatabase db;
    std::vector<std::string> errors;
    db.parse(R"({"quests": [
        {"id": "alms", "giver": {"org": "temple"}, "turn_in": {"org": "temple"}, "text": "Alms for the poor."},
        {"id": "ghost", "giver": {"org": "nobody"}, "turn_in": {"npc": "priest_npc"}}]})",
        "test", errors);
    REQUIRE(errors.empty());
    const QuestDef* alms = db.find("alms");
    REQUIRE(alms);
    CHECK(alms->giver.kind == QuestSourceKind::Org);
    CHECK(alms->turnIn->is(QuestSourceKind::Org, "temple"));
    CHECK(alms->giver.reachedBy(QuestSourceKind::Npc, "keeper_npc", "temple"));
    CHECK_FALSE(alms->giver.reachedBy(QuestSourceKind::Npc, "smith_npc"));
    CHECK_FALSE(alms->giver.reachedBy(QuestSourceKind::Creature, "skeleton", "temple")); // only npcs speak for one
    CHECK(db.givenBy(QuestSourceKind::Npc, "priest_npc", "temple").size() == 1);
    CHECK(db.givenBy(QuestSourceKind::Npc, "priest_npc").empty());
    CHECK(db.turnedInAt(QuestSourceKind::Npc, "priest_npc", "temple").size() == 2); // its own and its org's
    db.validate(&shipped().items, &shipped().combat, &shipped().blockRegistry, errors);
    REQUIRE(errors.size() == 1);
    CHECK(errors[0] == "quest ghost: giver: no npc works for the org 'nobody'");

    // The shipped organizations and their quests.
    CHECK(shipped().combat.creature("priest_npc")->org == "temple");
    CHECK(shipped().combat.creature("keeper_npc")->org == "temple");
    CHECK(shipped().combat.creature("enchanter_npc")->org == "mages_guild");
    REQUIRE(shipped().quests.find("ashes_to_ashes"));
    CHECK(shipped().quests.find("ashes_to_ashes")->giver.is(QuestSourceKind::Org, "temple"));
    CHECK(shipped().quests.find("the_guilds_errand")->turnIn->is(QuestSourceKind::Org, "mages_guild"));

    // Over the network: a priest gives it, a shrine keeper takes it in, a smith does neither.
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_org_quests";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27308, dir);
        std::vector<std::string> errs;
        h.content->quests.parse(R"({"quests": [{"id": "temple_alms", "name": "Alms for the Temple",
            "giver": {"org": "temple"}, "turn_in": {"org": "temple"}, "text": "Carry these alms to any of the Temple.",
            "rewards": {"xp": 10, "reputation": {"temple": 100}}}]})",
            "test", errs);
        REQUIRE(errs.empty());
        auto& a = h.addBot("Pilgrim", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a.connected() && a.haveReputation() && a.self().maxHealth > 0; }));
        REQUIRE(h.act(a, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
        h.pumpUntil(1.0, []
        { return false; });
        const glm::vec3 me = h.server->combatantOf(a.entityId())->position;
        const net::NetId priest = h.server->spawnCreature("priest_npc", me + glm::vec3(2.0f, 0.0f, 0.0f));
        const net::NetId keeper = h.server->spawnCreature("keeper_npc", me + glm::vec3(-2.0f, 0.0f, 0.0f));
        const net::NetId smith = h.server->spawnCreature("smith_npc", me + glm::vec3(0.0f, 0.0f, 2.0f));
        REQUIRE((priest && keeper && smith));
        auto entry = [&](net::QuestOfferState s)
        {
            const auto& o = a.questOffer();
            return o && std::any_of(o->entries.begin(), o->entries.end(), [&](const net::QuestOffer::Entry& e)
            { return e.quest == "temple_alms" && e.state == s; });
        };

        REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(priest)}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return entry(net::QuestOfferState::Offer); }));
        REQUIRE(h.act(a, net::ActionKind::QuestAccept, {}, {"temple_alms"}).ok);

        // Not a member: nothing to hand in there.
        h.act(a, net::ActionKind::Talk, {static_cast<i32>(smith)});
        auto r = h.act(a, net::ActionKind::QuestComplete, {}, {"temple_alms"});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "Hand it in where you were told to");

        // Another member: hands in.
        REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(keeper)}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return entry(net::QuestOfferState::TurnIn); }));
        r = h.act(a, net::ActionKind::QuestComplete, {}, {"temple_alms"});
        CHECK_MESSAGE(r.ok, r.message);
        CHECK(h.pumpUntil(3.0, [&]
        { return a.standing("temple") == 100; }));
        h.bots.clear();
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Dialogue: the file, conditions, checks and the wire (milestone 8)")
{
    DialogueDatabase db;
    std::vector<std::string> errors;
    db.parse(R"({"dialogues": [{"id": "chat", "npcs": ["smith_npc"],
        "start": [{"if": {"hours": [22, 6]}, "node": "late"}, {"node": "hi"}],
        "nodes": {
          "hi": {"text": "Hello, {name}.", "choices": [
            {"text": "Veteran talk", "if": {"level": 5, "not": {"class": "mage"}}, "next": "hi"},
            {"text": "Wolves?", "if": {"quest": "wolves_at_the_gate", "state": "active"}, "next": "hi"},
            {"text": "Shop", "do": ["shop"]},
            {"text": "Bye", "do": [{"script": "bye"}]}]},
          "late": {"text": "Go to bed.", "choices": [{"text": "Fine."}]}}}]})",
        "test", errors);
    REQUIRE(errors.empty());
    db.validate(&shipped().combat, &shipped().quests, &shipped().factions, &shipped().items, errors);
    CHECK(errors.empty());
    const DialogueDef* d = db.forNpc("smith_npc");
    REQUIRE(d);
    CHECK(db.forNpc("merchant_npc") == nullptr);
    QuestLog log;
    DialogueContext ctx;
    ctx.level = 6;
    ctx.cls = "fighter";
    ctx.log = &log;
    ctx.quests = &shipped().quests;
    ctx.factions = &shipped().factions;
    ctx.hour = 12.0;
    CHECK(d->opening(ctx)->id == "hi");
    ctx.hour = 23.5;
    CHECK(d->opening(ctx)->id == "late"); // wraps past midnight
    ctx.hour = 3.0;
    CHECK(d->opening(ctx)->id == "late");
    const auto& hi = *d->node("hi");
    CHECK(hi.choices[0].when.holds(ctx));
    ctx.cls = "mage";
    CHECK_FALSE(hi.choices[0].when.holds(ctx)); // "not"
    ctx.level = 4;
    ctx.cls = "fighter";
    CHECK_FALSE(hi.choices[0].when.holds(ctx));
    CHECK_FALSE(hi.choices[1].when.holds(ctx));
    log.accept(*shipped().quests.find("wolves_at_the_gate"));
    CHECK(hi.choices[1].when.holds(ctx));
    CHECK(hi.choices[3].actions[0].kind == DialogueActionKind::Script);
    CHECK(dialogueText("Hi {name}, {name}!", "Ann") == "Hi Ann, Ann!");

    // Standing, items and the other quest states.
    DialogueCondition c;
    c.faction = "townsfolk";
    c.tier = "friendly";
    i32 rep = 0;
    ctx.standing = [&](std::string_view)
    { return rep; };
    CHECK_FALSE(c.holds(ctx));
    rep = 600;
    CHECK(c.holds(ctx));
    DialogueCondition q;
    q.quest = "the_bandits_orders";
    q.questState = DialogueQuestState::None;
    CHECK(q.holds(ctx));
    q.questState = DialogueQuestState::Available; // level 2 and no prerequisites
    CHECK(q.holds(ctx));
    q.questState = DialogueQuestState::Done;
    CHECK_FALSE(q.holds(ctx));

    // Refused, each with a reason.
    auto refused = [&](const char* text, const char* why)
    {
        DialogueDatabase bad;
        std::vector<std::string> errs;
        bad.parse(text, "bad", errs);
        if (errs.empty()) bad.validate(&shipped().combat, &shipped().quests, &shipped().factions, &shipped().items, errs);
        INFO(text);
        REQUIRE_FALSE(errs.empty());
        CHECK_MESSAGE(errs.front().find(why) != std::string::npos, errs.front());
    };
    refused(R"({"dialogues": [{"id": "a", "start": "x", "nodes": {"x": {"text": "t", "choices": [{"text": "c"}]}}}]})", "needs at least one npc");
    refused(R"({"dialogues": [{"id": "a", "npcs": ["wolf"], "start": "x", "nodes": {"x": {"text": "t", "choices": [{"text": "c"}]}}}]})", "isn't an npc");
    refused(R"({"dialogues": [{"id": "a", "npcs": ["smith_npc"], "start": "y", "nodes": {"x": {"text": "t", "choices": [{"text": "c"}]}}}]})", "unknown node 'y'");
    refused(R"({"dialogues": [{"id": "a", "npcs": ["smith_npc"], "start": "x", "nodes": {"x": {"text": "t", "choices": [{"text": "c", "next": "z"}]}}}]})", "unknown node 'z'");
    refused(R"({"dialogues": [{"id": "a", "npcs": ["smith_npc"], "start": "x", "nodes": {"x": {"text": "t", "choices": []}}}]})", "at least one choice");
    refused(R"({"dialogues": [{"id": "a", "npcs": ["smith_npc"], "start": "x", "nodes": {"x": {"text": "t", "choices": [{"text": "c", "if": {"mood": 1}}]}}}]})", "unknown condition 'mood'");
    refused(R"({"dialogues": [{"id": "a", "npcs": ["smith_npc"], "start": "x", "nodes": {"x": {"text": "t", "choices": [{"text": "c", "if": {"quest": "nope"}}]}}}]})", "unknown quest 'nope'");
    refused(R"({"dialogues": [{"id": "a", "npcs": ["smith_npc"], "start": "x", "nodes": {"x": {"text": "t", "choices": [{"text": "c", "if": {"quest": "nope", "state": "lost"}}]}}}]})", "quest state 'lost'");
    refused(R"({"dialogues": [{"id": "a", "npcs": ["smith_npc"], "start": "x", "nodes": {"x": {"text": "t", "choices": [{"text": "c", "if": {"hours": [3]}}]}}}]})", "hours must be");
    refused(R"({"dialogues": [{"id": "a", "npcs": ["smith_npc"], "start": "x", "nodes": {"x": {"text": "t", "choices": [{"text": "c", "do": ["dance"]}]}}}]})", "unknown action 'dance'");
    refused(R"({"dialogues": [{"id": "a", "npcs": ["smith_npc"], "start": "x", "nodes": {"x": {"text": "t", "choices": [{"text": "c", "do": ["services"], "next": "x"}]}}}]})", "must be the last action");
    refused(R"({"dialogues": [{"id": "a", "npcs": ["smith_npc"], "start": "x", "nodes": {"x": {"text": "t", "choices": [{"text": "c", "if": {"standing": {"faction": "wild_beasts", "tier": "friendly"}}}]}}}]})", "no faction with reputation");
    refused(R"({"dialogues": [{"id": "a", "npcs": ["smith_npc"], "start": "x", "nodes": {"x": {"text": "t", "choices": [{"text": "c"}]}}},
                              {"id": "b", "npcs": ["smith_npc"], "start": "x", "nodes": {"x": {"text": "t", "choices": [{"text": "c"}]}}}]})",
        "already talks through dialogue a");

    // The shipped dialogue loads with the game, and the wire round-trips and refuses junk.
    CHECK(shipped().dialogue.forNpc("villager"));
    CHECK(shipped().dialogue.forNpc("innkeeper_npc"));
    CHECK(shipped().dialogue.forNpc("guildmaster_npc"));
    net::DialogueState m;
    m.entity = 12;
    m.speaker = "Guildmaster";
    m.text = "Well met.";
    m.choices = {{0, "Hello"}, {3, "Bye"}};
    const auto back = net::decodeDialogueState(net::encode(m));
    REQUIRE(back);
    CHECK(back->entity == 12);
    CHECK(back->text == "Well met.");
    REQUIRE(back->choices.size() == 2);
    CHECK(back->choices[1].index == 3);
    CHECK(back->choices[1].text == "Bye");
    auto bytes = net::encode(m);
    bytes.push_back(0);
    CHECK_FALSE(net::decodeDialogueState(bytes));
    m.choices = {{12, "Bad index"}};
    CHECK_FALSE(net::decodeDialogueState(net::encode(m)));
    CHECK(net::decodeDialogueState(net::encode(net::DialogueState{}))->entity == 0); // closes
}

TEST_CASE("Dialogue over the network: talk, answers, conditions, actions and walking off (milestone 8)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_dialogue";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27309, dir);
        std::vector<std::string> errs;
        h.content->dialogue.parse(R"({"dialogues": [{"id": "test_smith", "npcs": ["smith_npc"], "start": "hi",
            "nodes": {"hi": {"text": "Hot work, {name}.", "choices": [
              {"text": "Ring the bell", "do": [{"script": "bell"}], "next": "hi"},
              {"text": "Show me your work", "do": ["shop"]}]}}}]})",
            "test", errs);
        REQUIRE(errs.empty());
        std::vector<std::string> keys;
        h.server->events().subscribe(sim::GameEvent::OnDialogueAction, [&](const script::ScriptTable& t)
        { keys.push_back(std::get<std::string>(t.at("key"))); });
        auto& a = h.addBot("Wanderer", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a.connected() && a.haveReputation() && a.self().maxHealth > 0; }));
        REQUIRE(h.act(a, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
        h.pumpUntil(1.0, []
        { return false; });
        const glm::vec3 me = h.server->combatantOf(a.entityId())->position;
        const net::NetId gm = h.server->spawnCreature("guildmaster_npc", me + glm::vec3(2.0f, 0.0f, 0.0f));
        const net::NetId smith = h.server->spawnCreature("smith_npc", me + glm::vec3(-2.0f, 0.0f, 0.0f));
        REQUIRE((gm && smith));
        auto says = [&](const char* text)
        { return a.dialogue().has_value() && a.dialogue()->text.find(text) != std::string::npos; };

        // A newcomer: the guildmaster's first words, with the player's name, and four answers
        // (work, a company charter and the world guilds (Stage 12), goodbye).
        REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(gm)}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return says("Prove yourself"); }));
        CHECK(a.dialogue()->entity == gm);
        CHECK(a.dialogue()->speaker == "Guildmaster");
        CHECK(a.dialogue()->text.find("Wanderer") != std::string::npos);
        CHECK(a.dialogue()->choices.size() == 5); // Stage 14 added "I'd like to rethink my training."
        auto r = h.act(a, net::ActionKind::DialogueChoose, {static_cast<i32>(gm), 7});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "You can't say that");
        CHECK_FALSE(h.act(a, net::ActionKind::DialogueChoose, {static_cast<i32>(smith), 0}).ok); // not talking to them
        // Stage 12 milestone 11: the world guilds, the Temple, back to the list, and done: the window closes.
        REQUIRE(h.act(a, net::ActionKind::DialogueChoose, {static_cast<i32>(gm), 3}).ok); // "Tell me about the world guilds."
        REQUIRE(h.pumpUntil(2.0, [&]
        { return says("Four guilds"); }));
        CHECK(a.dialogue()->choices.size() == 5);
        REQUIRE(h.act(a, net::ActionKind::DialogueChoose, {static_cast<i32>(gm), 0}).ok);
        REQUIRE(h.pumpUntil(2.0, [&]
        { return says("The priests heal"); }));
        REQUIRE(h.act(a, net::ActionKind::DialogueChoose, {static_cast<i32>(gm), 0}).ok);
        REQUIRE(h.pumpUntil(2.0, [&]
        { return says("Four guilds"); }));
        REQUIRE(h.act(a, net::ActionKind::DialogueChoose, {static_cast<i32>(gm), 4}).ok);
        CHECK(h.pumpUntil(2.0, [&]
        { return !a.dialogue().has_value(); }));

        // Level 7: the Guild's errand, taken from the dialogue; then it isn't offered again.
        REQUIRE(h.act(a, net::ActionKind::SetLevel, {7}).ok);
        REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(gm)}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return says("made a name"); }));
        REQUIRE(a.dialogue()->choices.size() == 6); // with Stage 14's "rethink my training"
        r = h.act(a, net::ActionKind::DialogueChoose, {static_cast<i32>(gm), 0});
        CHECK_MESSAGE(r.ok, r.message);
        CHECK(r.message == "Quest accepted: The Guild's Errand");
        CHECK(h.pumpUntil(2.0, [&]
        { return says("Mind their spells"); }));
        REQUIRE(h.act(a, net::ActionKind::DialogueChoose, {static_cast<i32>(gm), 0}).ok); // "I will."
        REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(gm)}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return says("made a name"); }));
        CHECK(a.dialogue()->choices.size() == 5);
        CHECK(a.dialogue()->choices[0].index == 1);
        CHECK_FALSE(h.act(a, net::ActionKind::DialogueChoose, {static_cast<i32>(gm), 0}).ok); // hidden now: refused

        // "services": the usual window (the quest dialog) replaces the conversation.
        r = h.act(a, net::ActionKind::DialogueChoose, {static_cast<i32>(gm), 1});
        CHECK_MESSAGE(r.ok, r.message);
        CHECK(h.pumpUntil(2.0, [&]
        { return !a.dialogue().has_value(); }));

        // A script action reaches the event bus; a node can lead back to itself.
        REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(smith)}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return says("Hot work"); }));
        REQUIRE(h.act(a, net::ActionKind::DialogueChoose, {static_cast<i32>(smith), 0}).ok);
        CHECK(h.pumpUntil(1.0, [&]
        { return keys.size() == 1; }));
        CHECK(keys == std::vector<std::string>{"bell"});
        CHECK(a.dialogue().has_value());
        // "shop" on an npc that sells nothing here: refused, and the conversation is over.
        r = h.act(a, net::ActionKind::DialogueChoose, {static_cast<i32>(smith), 1});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "They have nothing to sell");

        // Walking off ends it.
        REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(smith)}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return a.dialogue().has_value(); }));
        h.server->debugTeleport(a.entityId(), me + glm::vec3(20.0f, 0.0f, 0.0f));
        CHECK(h.pumpUntil(3.0, [&]
        { return !a.dialogue().has_value(); }));
        h.bots.clear();
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Rumors: the file, what can be heard, leads and the log (milestone 9)")
{
    RumorDatabase db;
    std::vector<std::string> errors;
    db.parse(R"({"rumors": [
        {"id": "wolves", "where": ["townsfolk", "tavern"], "text": "Wolves again.",
         "if": {"quest": "wolves_at_the_gate", "state": "available"},
         "lead": {"quest": "wolves_at_the_gate", "text": "Ask a guard about the wolves."}},
        {"id": "snow", "where": ["market"], "text": "Snow, {name}."},
        {"id": "veteran", "text": "Old soldiers' talk.", "if": {"level": 10}}]})",
        "test", errors);
    REQUIRE(errors.empty());
    db.validate(&shipped().combat, &shipped().quests, &shipped().factions, &shipped().items, errors);
    CHECK(errors.empty());
    CHECK(db.find("snow")->where == kRumorMarket);
    CHECK(db.find("veteran")->where == kRumorAnywhere);
    QuestLog log;
    DialogueContext ctx;
    ctx.level = 3;
    ctx.log = &log;
    ctx.quests = &shipped().quests;
    auto ids = [&](u8 places)
    {
        std::vector<std::string> out;
        for (const RumorDef* r : db.hearable(ctx, places, log.heard)) out.push_back(r->id);
        return out;
    };
    CHECK(ids(kRumorTavern) == std::vector<std::string>{"wolves"});
    CHECK(ids(kRumorMarket) == std::vector<std::string>{"snow"});
    CHECK(ids(kRumorAnywhere) == std::vector<std::string>{"wolves", "snow"});
    CHECK(ids(0).empty());
    ctx.level = 10;
    CHECK(ids(kRumorAnywhere).size() == 3);
    // Heard once: never again; the lead stays open until the quest is taken.
    log.hear("wolves");
    log.hear("wolves");
    CHECK(log.heard == std::vector<std::string>{"wolves"});
    CHECK(ids(kRumorAnywhere) == std::vector<std::string>{"snow", "veteran"});
    CHECK(RumorDatabase::leadOpen(*db.find("wolves"), log));
    CHECK_FALSE(RumorDatabase::leadOpen(*db.find("snow"), log)); // no lead
    log.accept(*shipped().quests.find("wolves_at_the_gate"));
    CHECK_FALSE(RumorDatabase::leadOpen(*db.find("wolves"), log));
    // A rumor whose lead quest is already taken is old news.
    QuestLog other;
    other.accept(*shipped().quests.find("wolves_at_the_gate"));
    ctx.log = &other;
    const auto fresh = db.hearable(ctx, kRumorTavern, {}); // never heard anything: only the veteran's talk
    REQUIRE(fresh.size() == 1);
    CHECK(fresh[0]->id == "veteran");
    // Saved with the log, and sent with it.
    log.hear("snow");
    const QuestLog back = QuestLog::fromJson(log.toJson(), shipped().quests);
    CHECK(back.heard == std::vector<std::string>{"snow", "wolves"});
    CHECK(QuestLog::fromJson(QuestLog{}.toJson(), shipped().quests).heard.empty());
    net::QuestLogState m;
    m.heard = {"snow", "wolves"};
    const auto d = net::decodeQuestLogState(net::encode(m));
    REQUIRE(d);
    CHECK(d->heard == m.heard);
    m.heard = {""};
    CHECK_FALSE(net::decodeQuestLogState(net::encode(m)));

    auto refused = [&](const char* text, const char* why)
    {
        RumorDatabase bad;
        std::vector<std::string> errs;
        bad.parse(text, "bad", errs);
        if (errs.empty()) bad.validate(&shipped().combat, &shipped().quests, &shipped().factions, &shipped().items, errs);
        INFO(text);
        REQUIRE_FALSE(errs.empty());
        CHECK_MESSAGE(errs.front().find(why) != std::string::npos, errs.front());
    };
    refused(R"({"rumors": [{"id": "a"}]})", "text must be");
    refused(R"({"rumors": [{"id": "a", "text": "t", "where": ["church"]}]})", "'church' is not townsfolk");
    refused(R"({"rumors": [{"id": "a", "text": "t", "where": []}]})", "where names no place");
    refused(R"({"rumors": [{"id": "a", "text": "t", "lead": {"quest": "wolves_at_the_gate"}}]})", "lead needs a text");
    refused(R"({"rumors": [{"id": "a", "text": "t", "lead": {"quest": "nope", "text": "x"}}]})", "unknown quest 'nope'");
    refused(R"({"rumors": [{"id": "a", "text": "t", "if": {"quest": "nope"}}]})", "unknown quest 'nope'");
    refused(R"({"rumors": [{"id": "a", "text": "t"}, {"id": "a", "text": "u"}]})", "defined twice");

    // The shipped rumors and settings.
    CHECK(shipped().rumors.rumors().size() >= 6);
    CHECK(shipped().rumors.find("crypt_lights"));
    CHECK(shipped().config.rumors.cooldownSeconds == 180.0);
    CHECK(shipped().config.rumors.range == 8.0);
}

TEST_CASE("Rumors over the network: overheard at a market, once each, on a cooldown, kept over a restart (milestone 9)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_rumors";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27310, dir);
        h.content->rumors = RumorDatabase{};
        std::vector<std::string> errs;
        h.content->rumors.parse(R"({"rumors": [
            {"id": "price_of_iron", "where": ["market"], "text": "Iron's gone up again, {name}."},
            {"id": "wolf_trouble", "where": ["market"], "text": "Wolves took the Marrow sheep.",
             "lead": {"quest": "wolves_at_the_gate", "text": "Ask a guard about the wolves."}},
            {"id": "tavern_only", "where": ["tavern"], "text": "Only at the tavern."},
            {"id": "veterans_only", "text": "Old soldiers' talk.", "if": {"level": 20}}]})",
            "test", errs);
        REQUIRE(errs.empty());
        h.content->config.rumors.cooldownSeconds = 1.5;
        auto& a = h.addBot("Listener", {-6.5f, 2.5f}); // the dev trader stands at (-6.5, 4.5)
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a.connected() && a.haveReputation() && a.self().maxHealth > 0 && h.server->vendors().size() == 3; }));
        const glm::vec3 me = h.server->combatantOf(a.entityId())->position;
        std::string who;
        CHECK((h.server->rumorPlacesAt(0, me, &who) & kRumorMarket) != 0);
        CHECK(who == "an outpost trader");
        auto heard = [&]
        { return a.questLog() ? a.questLog()->heard.size() : 0u; };
        auto said = [&](const char* text)
        { return std::any_of(a.messages().begin(), a.messages().end(), [&](const std::string& m)
          { return m.find(text) != std::string::npos; }); };

        // Both market rumors, one at a time, then nothing more (the tavern and level 20 ones never).
        REQUIRE(h.pumpUntil(5.0, [&]
        { return heard() == 1; }));
        CHECK_FALSE(h.pumpUntil(1.0, [&]
        { return heard() == 2; })); // the cooldown
        REQUIRE(h.pumpUntil(4.0, [&]
        { return heard() == 2; }));
        CHECK(a.questLog()->heard == std::vector<std::string>{"price_of_iron", "wolf_trouble"});
        CHECK(said("You overhear an outpost trader: \"Iron's gone up again, Listener.\""));
        CHECK(said("New lead: Ask a guard about the wolves."));
        CHECK_FALSE(h.pumpUntil(3.5, [&]
        { return heard() > 2; }));

        // Kept over a restart, and not heard again.
        h.restart();
        auto& b = h.addBot("Listener", {-6.5f, 2.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return b.connected() && b.questLog().has_value() && b.self().maxHealth > 0; }));
        CHECK(b.questLog()->heard.size() == 2);
        CHECK_FALSE(h.pumpUntil(3.0, [&]
        { return std::any_of(b.messages().begin(), b.messages().end(), [](const std::string& m)
          { return m.starts_with("You overhear"); }); }));
        h.bots.clear();
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Quest extensions over the network: a reward to choose and a quest that runs out of time (milestone 10)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_quest_extensions";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27311, dir);
        std::vector<std::string> errs;
        h.content->quests.parse(R"({"quests": [
            {"id": "pick_a_prize", "name": "Pick a Prize", "giver": {"npc": "smith_npc"}, "turn_in": {"npc": "smith_npc"},
             "rewards": {"xp": 10, "choose_one": [{"item": "apple", "count": 2}, {"item": "raw_meat", "count": 1}]}},
            {"id": "in_a_hurry", "name": "In a Hurry", "giver": {"npc": "smith_npc"}, "turn_in": {"npc": "smith_npc"},
             "time_limit_seconds": 2, "objectives": [{"script": "never_happens"}]}]})",
            "test", errs);
        REQUIRE(errs.empty());
        auto& a = h.addBot("Chooser", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a.connected() && a.haveReputation() && a.self().maxHealth > 0; }));
        const glm::vec3 me = h.server->combatantOf(a.entityId())->position;
        const net::NetId smith = h.server->spawnCreature("smith_npc", me + glm::vec3(2.0f, 0.0f, 0.0f));
        REQUIRE(smith);
        auto said = [&](const char* text)
        { return std::any_of(a.messages().begin(), a.messages().end(), [&](const std::string& m)
          { return m.find(text) != std::string::npos; }); };
        auto active = [&](const char* id) -> const net::QuestLogState::Active*
        {
            if (!a.questLog()) return nullptr;
            for (const auto& q : a.questLog()->active)
                if (q.id == id) return &q;
            return nullptr;
        };

        REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(smith)}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return a.questOffer().has_value(); }));
        REQUIRE(h.act(a, net::ActionKind::QuestAccept, {}, {"pick_a_prize"}).ok);
        REQUIRE(h.act(a, net::ActionKind::QuestAccept, {}, {"in_a_hurry"}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return active("in_a_hurry") != nullptr; }));
        CHECK(active("in_a_hurry")->timeLeft == 2);
        CHECK(active("pick_a_prize")->timeLeft == 0);

        // Handing in needs a pick, from the options there are.
        REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(smith)}).ok);
        auto r = h.act(a, net::ActionKind::QuestComplete, {}, {"pick_a_prize"});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "Choose a reward first");
        CHECK_FALSE(h.act(a, net::ActionKind::QuestComplete, {2}, {"pick_a_prize"}).ok);
        r = h.act(a, net::ActionKind::QuestComplete, {1}, {"pick_a_prize"});
        CHECK_MESSAGE(r.ok, r.message);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return said("Quest complete: Pick a Prize"); }));
        CHECK(said("Quest complete: Pick a Prize (10 XP, 1 x Raw Meat)"));
        CHECK(h.server->inventoryOf(a.entityId())->count("raw_meat") == 1);
        CHECK(h.server->inventoryOf(a.entityId())->count("apple") == 0);

        // The other runs out of time: out of the log, not done, and on offer again.
        REQUIRE(h.pumpUntil(5.0, [&]
        { return a.questLog() && !active("in_a_hurry"); }));
        CHECK(said("Quest failed: In a Hurry (out of time)"));
        CHECK(std::find(a.questLog()->done.begin(), a.questLog()->done.end(), "in_a_hurry") == a.questLog()->done.end());
        CHECK(h.act(a, net::ActionKind::Talk, {static_cast<i32>(smith)}).ok);
        CHECK(h.act(a, net::ActionKind::QuestAccept, {}, {"in_a_hurry"}).ok);
        h.bots.clear();
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Escort and defend over the network: the Lua functions, an escort with an ambush, a failed escort, a defence (milestone 11)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_escort_defend";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27312, dir);
        std::vector<std::string> errs;
        h.content->quests.parse(R"({"quests": [
            {"id": "test_escort", "name": "Test Escort", "giver": {"npc": "smith_npc"}, "turn_in": {"npc": "smith_npc"},
             "objectives": [{"script": "test_escort"}]},
            {"id": "test_escort2", "name": "Test Escort Two", "giver": {"npc": "smith_npc"}, "turn_in": {"npc": "smith_npc"},
             "objectives": [{"script": "test_escort2"}]},
            {"id": "test_fail", "name": "Test Fail", "giver": {"npc": "smith_npc"}, "objectives": [{"script": "never"}]},
            {"id": "test_defend", "name": "Test Defend", "giver": {"npc": "smith_npc"}, "turn_in": {"npc": "smith_npc"},
             "objectives": [{"script": "test_defend"}]}]})",
            "test", errs);
        REQUIRE(errs.empty());
        auto& a = h.addBot("Escort", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a.connected() && a.questLog() && a.self().maxHealth > 0; }));
        h.pumpUntil(0.5, []
        { return false; });
        script::ScriptHost& lua = *h.server->scripts();
        lua.lua()["me"] = static_cast<double>(a.entityId());
        sol::table out = lua.lua().create_table();
        lua.lua()["out"] = out;
        auto run = [&](const std::string& src)
        {
            // Its globals land in `out`, and it reads them back from there first.
            const auto err = lua.runString("local G, O = _ENV, out\nlocal _ENV = setmetatable({}, {__index = function(_, k) local v = O[k] "
                                           "if v ~= nil then return v end return G[k] end, __newindex = O})\n" +
                    src,
                "test");
            CHECK_MESSAGE(!err, src << ": " << err.value_or(""));
        };
        auto said = [&](const char* text)
        { return std::any_of(a.messages().begin(), a.messages().end(), [&](const std::string& m)
          { return m.find(text) != std::string::npos; }); };
        auto active = [&](const char* id) -> const net::QuestLogState::Active*
        {
            if (!a.questLog()) return nullptr;
            for (const auto& q : a.questLog()->active)
                if (q.id == id) return &q;
            return nullptr;
        };
        auto alive = [&](double id)
        {
            const sim::Combatant* c = h.server->combatantOf(static_cast<net::NetId>(id));
            return c && c->alive();
        };

        // ---- the functions ----
        // A pilgrim without its hooks here: with them, one no escort owns removes itself.
        auto* pilgrim = const_cast<CreatureDef*>(h.content->combat.creature("pilgrim"));
        REQUIRE(pilgrim);
        const std::string hooks = pilgrim->script;
        pilgrim->script.clear();
        const net::NetId smith = h.server->spawnCreature("smith_npc", h.server->combatantOf(a.entityId())->position + glm::vec3(-3.0f, 0.0f, 0.0f));
        REQUIRE(smith);
        lua.lua()["smith"] = static_cast<double>(smith);
        run(R"(
            local p = bq.entity(me)
            gy, wet = bq.groundY(p.x, p.z)
            px, pz = p.x, p.z
            w = bq.spawnCreature('pilgrim', p.x + 3, gy, p.z, me)
            local e = bq.entity(w)
            kind, summoner, target = e.creature, e.summoner, e.target
            near = bq.moveTo(w, p.x + 9, gy, p.z)
            far = bq.moveTo(w, p.x + 200, gy, p.z)
            npcMove = bq.moveTo(smith, p.x, gy, p.z)
            wolf = bq.spawnCreature('wolf', p.x + 3, gy, p.z + 6, w)
            wolf2 = bq.spawnCreature('wolf', p.x - 6, gy, p.z + 6)
            hits = bq.attack(wolf, w)
            sameSide = bq.attack(wolf2, wolf)
            bq.despawn(wolf2)
            fightsBack = bq.attack(w, wolf)
            follower = bq.spawnCreature('pilgrim', p.x + 2, gy, p.z - 4, w)
            enemies = #bq.entitiesInRadius(me, 30, 'enemy')
            local seen = false
            for _, id in ipairs(bq.entitiesInRadius(me, 30, 'enemy')) do if id == w then seen = true end end
            pilgrimIsEnemy = seen
            local list = bq.places(p.x, p.z, 1000)
            places = #list
            sorted = true
            for i = 2, #list do if list[i].distance < list[i - 1].distance then sorted = false end end
            local shrines = bq.places(p.x, p.z, 1000, 'shrine')
            onlyShrines = true
            for _, s in ipairs(shrines) do if s.kind ~= 'shrine' or s.town then onlyShrines = false end end
            none = #bq.places(p.x, p.z, -5)
        )");
        const double ward = out["w"].get<double>();
        REQUIRE(ward > 0);
        CHECK(std::abs(out["gy"].get<double>() - h.server->combatantOf(a.entityId())->position.y) < 3.0);
        CHECK(out["kind"].get<std::string>() == "pilgrim");
        CHECK(out["summoner"].get<double>() == static_cast<double>(a.entityId()));
        CHECK(out["target"].get<double>() == 0);
        CHECK(out["near"].get<bool>());
        CHECK_FALSE(out["far"].get<bool>());    // more than 60 m in one leg
        CHECK_FALSE(out["npcMove"].get<bool>()); // npcs keep their routines
        CHECK(out["hits"].get<bool>());
        CHECK_FALSE(out["sameSide"].get<bool>()); // wolves aren't each other's enemies
        CHECK_FALSE(out["fightsBack"].get<bool>()); // a passive creature never fights
        CHECK_FALSE(out["pilgrimIsEnemy"].get<bool>()); // nor can players hurt it
        CHECK(out["sorted"].get<bool>());
        CHECK(out["onlyShrines"].get<bool>());
        CHECK(out["none"].get<double>() == 0);
        MESSAGE("places within 1 km of spawn: " << out["places"].get<double>());

        // The wolf goes for the pilgrim, which walks on to where it was sent and never fights.
        const double maxHealth = h.server->combatantOf(static_cast<net::NetId>(ward))->vitals.maxHealth;
        CHECK(h.pumpUntil(10.0, [&]
        { return h.server->combatantOf(static_cast<net::NetId>(ward))->vitals.health < maxHealth; }));
        const float sentX = static_cast<float>(out["px"].get<double>()) + 9.0f;
        CHECK(h.pumpUntil(10.0, [&]
        { return std::abs(h.server->combatantOf(static_cast<net::NetId>(ward))->position.x - sentX) < 1.5f; }));
        run("local e = bq.entity(w); stillPassive = e.target == 0");
        CHECK(out["stillPassive"].get<bool>());

        // Despawned: gone at the end of the tick, and what it summoned leaves once out of a fight.
        run("bq.despawn(wolf); gone = bq.despawn(w); notPlayer = bq.despawn(me)");
        CHECK(out["gone"].get<bool>());
        CHECK(h.pumpUntil(2.0, [&]
        { return !h.server->combatantOf(static_cast<net::NetId>(ward)); }));
        CHECK(h.server->combatantOf(a.entityId()) != nullptr); // players stay
        CHECK(!h.server->combatantOf(static_cast<net::NetId>(out["wolf2"].get<double>())));
        const double follower = out["follower"].get<double>();
        CHECK(follower > 0);
        CHECK(h.pumpUntil(3.0, [&]
        { return !h.server->combatantOf(static_cast<net::NetId>(follower)); }));

        // bq.quests.fail: out of the log with the reason, and OnQuestFailed.
        run(R"(
            bq.events.on('OnQuestFailed', function(e) if e.quest == 'test_fail' then out.failedWhy = e.why end end)
            given = bq.quests.give(me, 'test_fail')
            failed = bq.quests.fail(me, 'test_fail', 'the test said so')
            again = bq.quests.fail(me, 'test_fail')
        )");
        CHECK(out["given"].get<bool>());
        CHECK(out["failed"].get<bool>());
        CHECK_FALSE(out["again"].get<bool>());
        CHECK(h.pumpUntil(3.0, [&]
        { return said("Quest failed: Test Fail (the test said so)"); }));
        CHECK(out["failedWhy"].get<std::string>() == "the test said so");
        CHECK_FALSE(active("test_fail"));

        // ---- an escort: an ambush on the way, then the step advances on arrival ----
        pilgrim->script = hooks;
        // One that no escort owns (as after a script reload) removes itself.
        run("local p = bq.entity(me); orphan = bq.spawnCreature('pilgrim', p.x + 2, p.y, p.z + 2, me)");
        const double orphan = out["orphan"].get<double>();
        CHECK(orphan > 0);
        CHECK(h.pumpUntil(3.0, [&]
        { return !h.server->combatantOf(static_cast<net::NetId>(orphan)); }));
        run(R"(
            local ev = bq.require('scripts/lib/quest_events')
            bq.quests.give(me, 'test_escort')
            local p = bq.entity(me)
            local to = { x = p.x + 10, y = bq.groundY(p.x + 10, p.z), z = p.z }
            okE, whyE = ev.escort{ player = me, quest = 'test_escort', key = 'test_escort', creature = 'pilgrim', to = to,
              ambushes = { { at = 0.2, creatures = { 'wolf' } } }, lines = { start = 'Off we go.' } }
            twice = ev.escort{ player = me, quest = 'test_escort', key = 'test_escort', creature = 'pilgrim', to = to }
            escortWard = ev.ward(me, 'test_escort')
        )");
        CHECK_MESSAGE(out["okE"].get<bool>(), out["whyE"].get<sol::optional<std::string>>().value_or(""));
        CHECK_FALSE(out["twice"].get<bool>());
        const double escortWard = out["escortWard"].get<double>();
        lua.lua()["escortWard"] = escortWard;
        // The ambush comes; the pilgrim stops while it lives. Kill it and the walk goes on.
        REQUIRE(h.pumpUntil(15.0, [&]
        {
            run("adds = #bq.summons(escortWard)");
            return out["adds"].get<double>() > 0;
        }));
        run("for _, add in ipairs(bq.summons(escortWard)) do bq.damage(0, add, 5000) end");
        CHECK(h.pumpUntil(20.0, [&]
        { return active("test_escort") && active("test_escort")->progress == std::vector<u16>{1}; }));
        CHECK(alive(escortWard)); // it stays a few seconds to say goodbye

        // ---- a failed escort: the ward dies, the quest leaves the log with the reason ----
        run(R"(
            local ev = bq.require('scripts/lib/quest_events')
            bq.quests.give(me, 'test_escort2')
            local p = bq.entity(me)
            local to = { x = p.x - 10, y = bq.groundY(p.x - 10, p.z), z = p.z }
            ev.escort{ player = me, quest = 'test_escort2', key = 'test_escort2', creature = 'pilgrim', to = to,
              lines = { killed = 'killed in the test' } }
            ward2 = ev.ward(me, 'test_escort2')
        )");
        const double ward2 = out["ward2"].get<double>();
        lua.lua()["ward2"] = ward2;
        h.pumpUntil(1.0, []
        { return false; });
        run("bq.damage(0, ward2, 100000)");
        CHECK(h.pumpUntil(5.0, [&]
        { return said("Quest failed: Test Escort Two (killed in the test)"); }));
        CHECK(h.pumpUntil(3.0, [&]
        { return a.questLog() && !active("test_escort2"); }));
        // Abandoned while under way: the ward leaves.
        run(R"(
            local ev = bq.require('scripts/lib/quest_events')
            bq.quests.give(me, 'test_escort2')
            local p = bq.entity(me)
            ev.escort{ player = me, quest = 'test_escort2', key = 'test_escort2', creature = 'pilgrim',
              to = { x = p.x - 10, y = bq.groundY(p.x - 10, p.z), z = p.z } }
            ward3 = ev.ward(me, 'test_escort2')
            bq.quests.abandon(me, 'test_escort2')
        )");
        const double ward3 = out["ward3"].get<double>();
        CHECK(h.pumpUntil(3.0, [&]
        { return !h.server->combatantOf(static_cast<net::NetId>(ward3)); }));

        // ---- a defence: one wave, beaten ----
        run(R"(
            local ev = bq.require('scripts/lib/quest_events')
            bq.quests.give(me, 'test_defend')
            okD = ev.defend{ player = me, quest = 'test_defend', key = 'test_defend', creature = 'pilgrim', radius = 10,
              waves = { { after = 0.5, creatures = { 'wolf', 'wolf' } } } }
            defendWard = ev.ward(me, 'test_defend')
        )");
        CHECK(out["okD"].get<bool>());
        lua.lua()["defendWard"] = out["defendWard"].get<double>();
        REQUIRE(h.pumpUntil(10.0, [&]
        {
            run("adds = #bq.summons(defendWard)");
            return out["adds"].get<double>() == 2;
        }));
        h.pumpUntil(1.0, []
        { return false; });
        CHECK(active("test_defend")->progress == std::vector<u16>{0}); // not while the wave lives
        run("for _, add in ipairs(bq.summons(defendWard)) do bq.damage(0, add, 5000) end");
        CHECK(h.pumpUntil(5.0, [&]
        { return active("test_defend") && active("test_defend")->progress == std::vector<u16>{1}; }));
        h.bots.clear();
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Bounty boards over the network: posted contracts, once a rotation, kept over a restart, new ones next rotation (milestone 12)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_bounty_boards";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27313, dir);
        // Six contracts on a test board (a hay bale), all level 1, handed in to any Bounty Hunter.
        std::string file = R"({"quests": [)";
        for (int i = 0; i < 6; ++i)
            file += std::string(i ? "," : "") + R"({"id": "t_contract_)" + std::to_string(i) + R"(", "name": "Contract )" + std::to_string(i) +
                R"(", "bounty": true, "giver": {"block": "hay_bale"}, "turn_in": {"org": "bounty_hunters_guild"},
                    "rewards": {"gold": 5, "items": [{"item": "artificer_voucher", "count": 1}]}})";
        file += "]}";
        std::vector<std::string> errs;
        h.content->quests.parse(file, "test", errs);
        REQUIRE(errs.empty());
        const auto bale = h.content->blockRegistry.find("hay_bale");
        REQUIRE(bale);

        sim::BotClient* a = &h.addBot("Contractor", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && a->questLog() && a->self().maxHealth > 0; }));
        h.pumpUntil(1.0, []
        { return false; });
        const glm::vec3 me = h.server->combatantOf(a->entityId())->position;
        const glm::ivec3 board{static_cast<i32>(std::floor(me.x)) + 2, static_cast<i32>(std::floor(me.y + 0.5f)), static_cast<i32>(std::floor(me.z))};
        const bool placed = h.server->debugSetVoxel(sim::GameServer::kOverworld, board, Voxel::make(*bale));
        REQUIRE_MESSAGE(placed, "at " << board.x << " " << board.y << " " << board.z << " (player at " << me.x << " " << me.y << " " << me.z << ")");
        const net::NetId hunter = h.server->spawnCreature("bounty_hunter", me + glm::vec3(-2.0f, 0.0f, 0.0f));
        REQUIRE(hunter);

        auto posted = [&]
        {
            std::vector<std::string> ids;
            const auto used = h.act(*a, net::ActionKind::UseBlock, {board.x, board.y, board.z});
            REQUIRE_MESSAGE(used.ok, used.message);
            h.pumpUntil(2.0, [&]
            { return a->questOffer().has_value(); });
            if (a->questOffer())
                for (const auto& e : a->questOffer()->entries)
                    if (e.state == net::QuestOfferState::Offer) ids.push_back(e.quest);
            std::sort(ids.begin(), ids.end());
            return ids;
        };
        auto said = [&](const char* text)
        { return std::any_of(a->messages().begin(), a->messages().end(), [&](const std::string& m)
          { return m.find(text) != std::string::npos; }); };

        // The board posts 3..5 of its six, the same ones each time this rotation.
        const auto first = posted();
        CHECK(first.size() >= 3);
        CHECK(first.size() <= 5);
        CHECK(std::adjacent_find(first.begin(), first.end()) == first.end());
        CHECK(posted() == first);
        std::string notPosted;
        for (int i = 0; i < 6; ++i)
            if (std::find(first.begin(), first.end(), "t_contract_" + std::to_string(i)) == first.end()) notPosted = "t_contract_" + std::to_string(i);
        REQUIRE(!notPosted.empty());
        auto r = h.act(*a, net::ActionKind::QuestAccept, {}, {notPosted});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "That contract isn't posted here now");

        // Take one and hand it in to a Bounty Hunter: paid in gold and a voucher.
        const std::string taken = first.front();
        r = h.act(*a, net::ActionKind::QuestAccept, {}, {taken});
        REQUIRE_MESSAGE(r.ok, r.message);
        REQUIRE(h.act(*a, net::ActionKind::Talk, {static_cast<i32>(hunter)}).ok);
        r = h.act(*a, net::ActionKind::QuestComplete, {}, {taken});
        REQUIRE_MESSAGE(r.ok, r.message);
        CHECK(h.server->inventoryOf(a->entityId())->count("artificer_voucher") == 1);

        // Done this rotation: off the board for this player, and refused.
        auto now = posted();
        CHECK(std::find(now.begin(), now.end(), taken) == now.end());
        CHECK(now.size() == first.size() - 1);
        r = h.act(*a, net::ActionKind::QuestAccept, {}, {taken});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "You've done that contract. New ones are posted every day");

        // Kept over a restart (same rotation, same board).
        h.restart();
        a = &h.addBot("Contractor", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a->connected() && a->questLog() && a->self().maxHealth > 0; }));
        // The board: saved with the world, or placed again once the ground there is loaded.
        h.pumpUntil(3.0, [&]
        { return h.server->debugSetVoxel(sim::GameServer::kOverworld, board, Voxel::make(*bale)); });
        now = posted();
        CHECK(std::find(now.begin(), now.end(), taken) == now.end());
        CHECK(now.size() == first.size() - 1);

        // Later rotations post other picks, and the contract can be done again when it's up.
        bool changed = false, again = false;
        for (int i = 0; i < 40 && !(changed && again); ++i)
        {
            h.server->debugNextBountyRotation();
            now = posted();
            changed |= now != first;
            if (!again && std::find(now.begin(), now.end(), taken) != now.end())
            {
                r = h.act(*a, net::ActionKind::QuestAccept, {}, {taken});
                CHECK_MESSAGE(r.ok, r.message);
                again = r.ok;
            }
        }
        CHECK(changed);
        CHECK(again);
        CHECK_FALSE(said("Nothing on the board"));
        h.bots.clear();
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Artificers over the network: a voucher for rolled gear of the slot and focus picked (milestone 13)")
{
    // The dialog flag on the wire.
    net::QuestOffer o;
    o.entity = 9;
    o.name = "Artificer";
    o.artificer = true;
    o.heals = true;
    o.healReadyIn = 7;
    const auto back = net::decodeQuestOffer(net::encode(o));
    REQUIRE(back);
    CHECK(back->artificer);
    CHECK(back->healReadyIn == 7);
    o.artificer = false;
    CHECK_FALSE(net::decodeQuestOffer(net::encode(o))->artificer);
    const CreatureDef* art = shipped().combat.creature("artificer");
    REQUIRE(art);
    CHECK(art->npc);
    CHECK(art->artificer);
    CHECK(art->org == "artificers_guild");
    CHECK(shipped().config.artificer.voucher == "artificer_voucher");
    for (const char* hall : {"guild_adventurers", "hold_guildhall"})
    {
        CAPTURE(hall);
        const CookedStamp* s = shipped().stamps.find(hall);
        REQUIRE(s);
        CHECK(std::any_of(s->meta.markers.begin(), s->meta.markers.end(), [](const auto& m)
        { return m.tag == "artificer"; }));
    }

    const auto dir = std::filesystem::temp_directory_path() / "bq_test_artificers";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27314, dir);
        auto& a = h.addBot("Patron", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a.connected() && a.haveReputation() && a.self().maxHealth > 0; }));
        REQUIRE(h.act(a, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
        const auto lv = h.act(a, net::ActionKind::SetLevel, {12});
        REQUIRE_MESSAGE(lv.ok, lv.message);
        h.pumpUntil(1.0, []
        { return false; });
        const glm::vec3 me = h.server->combatantOf(a.entityId())->position;
        const net::NetId ar = h.server->spawnCreature("artificer", me + glm::vec3(2.0f, 0.0f, 0.0f));
        const net::NetId guard = h.server->spawnCreature("town_guard", me + glm::vec3(-2.0f, 0.0f, 0.0f));
        REQUIRE(ar);
        REQUIRE(guard);
        const i32 weapon = static_cast<i32>(EquipSlot::Weapon), arcane = static_cast<i32>(GearFocus::Arcane), guardF = static_cast<i32>(GearFocus::Guard);
        auto gearCount = [&]
        {
            int n = 0;
            for (int i = 0; i < kInventorySlots; ++i) n += std::holds_alternative<GearInstance>(a.inventory().at(i)) ? 1 : 0;
            return n;
        };

        // Talking: the dialog offers Commission.
        REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(ar)}).ok);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return a.questOffer().has_value() && a.questOffer()->artificer; }));

        // No voucher, not an Artificer, no focus, no such slot.
        auto r = h.act(a, net::ActionKind::Commission, {static_cast<i32>(ar), weapon, arcane, -1});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "You need Artificer's Voucher");
        h.server->inventoryOf(a.entityId())->add(ItemStack{"artificer_voucher", {}, 2}, shipped().items);
        r = h.act(a, net::ActionKind::Commission, {static_cast<i32>(guard), weapon, arcane, -1});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "They don't make gear");
        r = h.act(a, net::ActionKind::Commission, {static_cast<i32>(ar), weapon, -1, -1});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "Pick one or two focuses");
        r = h.act(a, net::ActionKind::Commission, {static_cast<i32>(ar), 0, arcane, -1});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "Pick what to make");
        r = h.act(a, net::ActionKind::Commission, {static_cast<i32>(ar), weapon, 9, -1});
        CHECK_FALSE(r.ok);
        CHECK(h.server->inventoryOf(a.entityId())->count("artificer_voucher") == 2);

        // An Arcane weapon: a staff, made for level 12 (two affixes), for one voucher.
        const int before = gearCount();
        r = h.act(a, net::ActionKind::Commission, {static_cast<i32>(ar), weapon, arcane, guardF});
        REQUIRE_MESSAGE(r.ok, r.message);
        CHECK(r.message.starts_with("Artificer makes you "));
        CHECK(h.server->inventoryOf(a.entityId())->count("artificer_voucher") == 1);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return gearCount() == before + 1; }));
        const GearInstance* made = nullptr;
        for (int i = 0; i < kInventorySlots; ++i)
            if (const auto* g = std::get_if<GearInstance>(&a.inventory().at(i)); g && g->gear == "staff") made = g;
        REQUIRE(made);
        CHECK(made->uid != 0);
        CHECK(made->affixes.size() == 2);
        CHECK(r.message.find(gearName(*made, shipped().items)) != std::string::npos);

        // A full bag keeps the voucher (two in the stack, so taking one frees no slot).
        Inventory* inv = h.server->inventoryOf(a.entityId());
        inv->add(ItemStack{"artificer_voucher", {}, 1}, shipped().items);
        for (int i = 0; i < kInventorySlots; ++i)
            if (std::holds_alternative<std::monostate>(inv->at(i))) inv->addGear(GearInstance{0, "helm", {{"shell", "helm_shell", "iron"}}});
        r = h.act(a, net::ActionKind::Commission, {static_cast<i32>(ar), weapon, arcane, -1});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "Make room in your bag first");
        CHECK(inv->count("artificer_voucher") == 2);

        // Too far away.
        h.server->combatantOf(ar)->position += glm::vec3(30.0f, 0.0f, 0.0f);
        r = h.act(a, net::ActionKind::Commission, {static_cast<i32>(ar), weapon, arcane, -1});
        CHECK_FALSE(r.ok);
        h.bots.clear();
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Gear sets over the network: a seal buys a set piece from the Artificer, and two worn give the bonus (Stage 14 milestone 9, ENet)")
{
    const ItemDatabase& db = shipped().items;
    i32 vigilant = -1;
    for (size_t i = 0; i < db.sets().size(); ++i)
        if (db.sets()[i].id == "vigilant") vigilant = static_cast<i32>(i);
    REQUIRE(vigilant >= 0);
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_gear_sets";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27355, dir);
        auto& a = h.addBot("Setter", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a.connected() && a.haveReputation() && a.self().maxHealth > 0; }));
        REQUIRE(h.act(a, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
        REQUIRE(h.act(a, net::ActionKind::SetLevel, {19}).ok);
        h.pumpUntil(1.0, []
        { return false; });
        const glm::vec3 me = h.server->combatantOf(a.entityId())->position;
        const net::NetId ar = h.server->spawnCreature("artificer", me + glm::vec3(2.0f, 0.0f, 0.0f));
        REQUIRE(ar);
        const i32 artificer = static_cast<i32>(ar), guardF = static_cast<i32>(GearFocus::Guard);
        const i32 helm = static_cast<i32>(EquipSlot::Helm), boots = static_cast<i32>(EquipSlot::Boots), ring = static_cast<i32>(EquipSlot::Ring);
        Inventory* inv = h.server->inventoryOf(a.entityId());
        auto setSlots = [&]
        {
            std::vector<int> out;
            for (int i = 0; i < kInventorySlots; ++i)
                if (const auto* g = std::get_if<GearInstance>(&a.inventory().at(i)); g && !g->affixes.empty() && g->affixes.front() == "vigilant") out.push_back(i);
            return out;
        };

        // Below the set's level; then without a seal; then a slot the set has no piece for.
        auto r = h.act(a, net::ActionKind::Commission, {artificer, helm, guardF, -1, vigilant});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "The Vigilant set needs level 20");
        REQUIRE(h.act(a, net::ActionKind::SetLevel, {20}).ok);
        r = h.act(a, net::ActionKind::Commission, {artificer, helm, guardF, -1, vigilant});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "You need Seal of the Vigilant");
        inv->add(ItemStack{"vigilant_seal", {}, 2}, db);
        inv->add(ItemStack{"artificer_voucher", {}, 1}, db);
        r = h.act(a, net::ActionKind::Commission, {artificer, ring, guardF, -1, vigilant});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "The Vigilant set has no piece for that slot");
        r = h.act(a, net::ActionKind::Commission, {artificer, helm, guardF, -1, 99});
        CHECK_FALSE(r.ok);
        CHECK(r.message == "Unknown set");
        CHECK(inv->count("vigilant_seal") == 2);

        // A helm and boots of the Vigilant, each for a seal; the voucher stays.
        r = h.act(a, net::ActionKind::Commission, {artificer, helm, guardF, -1, vigilant});
        REQUIRE_MESSAGE(r.ok, r.message);
        CHECK(r.message.find(" of the Vigilant") != std::string::npos);
        r = h.act(a, net::ActionKind::Commission, {artificer, boots, guardF, -1, vigilant});
        REQUIRE_MESSAGE(r.ok, r.message);
        CHECK(inv->count("vigilant_seal") == 0);
        CHECK(inv->count("artificer_voucher") == 1);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return setSlots().size() == 2; }));
        // Without a set it still takes the voucher.
        r = h.act(a, net::ActionKind::Commission, {artificer, ring, guardF, -1, -1});
        REQUIRE_MESSAGE(r.ok, r.message);
        CHECK(inv->count("artificer_voucher") == 0);

        // Wearing both: the 2-piece bonus (6 armour), on the server and in the client's stats.
        const sim::Combatant* c = h.server->combatantOf(a.entityId());
        REQUIRE(c);
        const double bare = c->stats.at("armor");
        StatMap own;
        for (int slot : setSlots())
        {
            const auto& g = std::get<GearInstance>(a.inventory().at(slot));
            for (const auto& [k, v] : gearStats(g, db)) own[k] += v;
        }
        // Equipping moves things, so look again each time.
        for (int i = 0; i < 2; ++i)
        {
            const auto slots = setSlots();
            REQUIRE(!slots.empty());
            const auto e = h.act(a, net::ActionKind::Equip, {slots.front()});
            REQUIRE_MESSAGE(e.ok, e.message);
            REQUIRE(h.pumpUntil(3.0, [&]
            { return setSlots().size() == slots.size() - 1; }));
        }
        CHECK(setPieces(*inv, db).at("vigilant") == 2);
        const double want = bare + own["armor"] + 6.0;
        REQUIRE(h.pumpUntil(3.0, [&]
        { return std::abs(c->stats.at("armor") - want) < 1e-6; }));
        REQUIRE(h.pumpUntil(3.0, [&]
        {
            const auto it = a.playerStats().find("armor");
            return it != a.playerStats().end() && std::abs(it->second - want) < 1e-3;
        }));
        h.bots.clear();
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Biome chain lairs over the network: the foe and its followers at the nearest place, again from the giver, and the kill (milestone 15)")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_lairs";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27315, dir);
        auto& a = h.addBot("Lair", {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(20.0, [&]
        { return a.connected() && a.questLog() && a.self().maxHealth > 0; }));
        h.pumpUntil(0.5, []
        { return false; });
        script::ScriptHost& lua = *h.server->scripts();
        lua.lua()["me"] = static_cast<double>(a.entityId());
        sol::table out = lua.lua().create_table();
        lua.lua()["out"] = out;
        auto run = [&](const std::string& src)
        {
            const auto err = lua.runString("local G, O = _ENV, out\nlocal _ENV = setmetatable({}, {__index = function(_, k) local v = O[k] "
                                           "if v ~= nil then return v end return G[k] end, __newindex = O})\n" +
                    src,
                "test");
            CHECK_MESSAGE(!err, src << ": " << err.value_or(""));
        };
        auto said = [&](const char* text)
        { return std::any_of(a.messages().begin(), a.messages().end(), [&](const std::string& m)
          { return m.find(text) != std::string::npos; }); };
        // How many living creatures of this id there are, and the first one (bq.entity tells the id).
        auto findFoes = [&](const char* creature)
        {
            sol::table ids = lua.lua().create_table();
            int i = 1;
            for (net::NetId id : h.server->creatures()) ids[i++] = static_cast<double>(id);
            lua.lua()["ids"] = ids;
            lua.lua()["want"] = std::string(creature);
            run("found, many = 0, 0 for _, id in ipairs(ids) do local e = bq.entity(id) if e and e.alive and e.creature == want then "
                "many = many + 1 if found == 0 then found = id end end end");
            return std::pair{static_cast<net::NetId>(out["found"].get<double>()), static_cast<size_t>(out["many"].get<double>())};
        };
        auto foeOf = [&](const char* creature)
        { return findFoes(creature).first; };

        // The first lair with a place of its kind near spawn (the world is the tests' fixed seed).
        struct Lair
        {
            const char* quest;
            const char* foe;
            const char* giver;
            std::vector<const char*> kinds;
            size_t adds;
        };
        const std::vector<Lair> lairs = {{"the_ringleader", "bandit_ringleader", "village_reeve", {"camp_small"}, 2},
            {"the_grey_mother", "grey_mother", "forester", {"wolf_den"}, 2}, {"the_hill_warlord", "hill_warlord", "hill_warden", {"outpost", "ruined_tower"}, 3},
            {"the_sun_king", "sun_king", "desert_scout", {"shrine", "outpost"}, 3}, {"heart_of_winter", "winter_ogre", "snow_trapper", {"ruined_tower", "outpost"}, 3},
            {"the_barrow_king", "barrow_king", "hold_thane", {"ruined_tower"}, 2}};
        const Lair* lair = nullptr;
        for (const auto& l : lairs)
        {
            for (const char* kind : l.kinds)
            {
                lua.lua()["kind"] = std::string(kind);
                run("local p = bq.entity(me) n = 0 for _, pl in ipairs(bq.places(p.x, p.z, 1000, kind)) do if pl.distance >= 40 then n = n + 1 end end");
                if (out["n"].get<double>() > 0) lair = &l;
            }
            if (lair) break;
        }
        REQUIRE_MESSAGE(lair, "no lair place within 1 km of spawn");
        MESSAGE("lair quest near spawn: " << std::string(lair->quest));

        // Taking the quest summons the foe, owned by the player, with its followers.
        lua.lua()["Q"] = std::string(lair->quest);
        run("given = bq.quests.give(me, Q)");
        CHECK(out["given"].get<bool>());
        REQUIRE(h.pumpUntil(5.0, [&]
        { return foeOf(lair->foe) != 0; }));
        CHECK(h.pumpUntil(3.0, [&]
        { return said("the foe waits at"); }));
        net::NetId foe = foeOf(lair->foe);
        lua.lua()["foe"] = static_cast<double>(foe);
        run("local e = bq.entity(foe) owner = e.summoner adds = #bq.summons(foe)");
        CHECK(out["owner"].get<double>() == static_cast<double>(a.entityId()));
        CHECK(out["adds"].get<double>() == static_cast<double>(lair->adds));
        const glm::vec3 me = h.server->combatantOf(a.entityId())->position;
        const glm::vec3 at = h.server->combatantOf(foe)->position;
        CHECK(std::hypot(at.x - me.x, at.z - me.z) >= 30.0f);

        // Talking to the giver while it lives summons no second one.
        const net::NetId giver = h.server->spawnCreature(lair->giver, me + glm::vec3(2.0f, 0.0f, 0.0f));
        REQUIRE(giver);
        REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(giver)}).ok);
        h.pumpUntil(0.5, []
        { return false; });
        CHECK(findFoes(lair->foe).second == 1);

        // Gone without the player: the giver brings it back.
        run("bq.despawn(foe)");
        REQUIRE(h.pumpUntil(3.0, [&]
        { return foeOf(lair->foe) == 0; }));
        REQUIRE(h.act(a, net::ActionKind::Talk, {static_cast<i32>(giver)}).ok);
        REQUIRE(h.pumpUntil(5.0, [&]
        { return foeOf(lair->foe) != 0; }));
        foe = foeOf(lair->foe);

        // The player's kill completes the objective (credit goes to those who fought it); the quest is then ready to hand in.
        lua.lua()["foe"] = static_cast<double>(foe);
        h.server->debugTeleport(a.entityId(), h.server->combatantOf(foe)->position + glm::vec3(3.0f, 1.0f, 0.0f));
        h.pumpUntil(1.0, []
        { return false; });
        run("dealt = bq.damage(me, foe, 100000)");
        CHECK(out["dealt"].get<double>() > 0);
        CHECK(h.pumpUntil(5.0, [&]
        {
            run("status = bq.quests.status(me, Q)");
            return out["status"].get<std::string>() == "ready";
        }));
        h.bots.clear();
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}
