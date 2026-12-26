// Stage 4 combat over real ENet (docs/COMBAT.md): creatures replicate as their own entity kind,
// brutes telegraph and hit players, blocking softens hits, players die and respawn.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include "ServerTestUtil.h"

#include <glm/geometric.hpp>

#include <algorithm>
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

    explicit Harness(u16 port, bool devCommands = true, std::filesystem::path dataDir = {}, double leaveSeconds = 10.0)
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
        cfg.devCommands = devCommands;
        cfg.dataDir = dataDir;
        cfg.leaveSeconds = leaveSeconds;
        cfg.vfs = &assets.vfs;
        server = std::make_unique<sim::GameServer>(*content, 1337, jobs, cfg);
        REQUIRE(server->start());
    }
    sim::BotClient& addBot(const char* name, u16 port, glm::vec2 spawn)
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
};

glm::vec3 eyeOf(const sim::BotClient& b) { return b.position() + glm::vec3(0.0f, 1.62f, 0.0f); }

size_t eventsWith(const sim::BotClient& bot, net::NetId target, const char* what)
{
    size_t n = 0;
    for (const auto& e : bot.combatEvents())
        if (e.target == target && e.what == ItemDatabase::hashId(what)) ++n;
    return n;
}

const net::CastEvent* castEvent(const sim::BotClient& bot, u32 seq, net::CastPhase phase)
{
    for (const auto& e : bot.castEvents())
        if (e.seq == seq && e.phase == phase) return &e;
    return nullptr;
}

size_t countHits(const sim::BotClient& bot, net::NetId target, HitKind kind)
{
    size_t n = 0;
    for (const auto& e : bot.combatEvents())
        if (e.target == target && e.kind == static_cast<u8>(kind)) ++n;
    return n;
}

} // namespace

TEST_CASE("Combat loopback: brutes replicate, telegraph and hit; block, death and respawn")
{
    Harness h(27221);
    auto& a = h.addBot("fighter", 27221, {0.5f, 0.5f});
    auto& watcher = h.addBot("watcher", 27221, {3.5f, 0.5f});
    REQUIRE(h.pumpUntil(10.0, [&]
    { return a.connected() && watcher.connected() && a.self().maxHealth > 0; }));
    REQUIRE(h.pumpUntil(20.0, [&]
    { return h.server->world().columnReadyAt(a.position().x, a.position().z); }));
    h.pumpUntil(0.5, []
    { return false; }); // settle onto the ground
    const net::NetId aid = a.entityId();
    a.setYaw(0.0f); // face -z, where the brute will stand
    CHECK(a.self().health == a.self().maxHealth);
    CHECK(a.self().stamina > 0);

    // A brute right in front of the fighter (bots face -z).
    const glm::vec3 pa = a.position();
    const net::NetId brute = h.server->spawnCreature("brute", pa + glm::vec3(0.0f, 0.5f, -2.0f));
    REQUIRE(brute != 0);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.knows(brute) && watcher.knows(brute); }));
    CHECK(a.kindOf(brute) == net::EntityKind::Creature);
    CHECK(a.archetypeOf(brute) == ItemDatabase::hashId("brute"));
    CHECK(a.kindOf(aid) == std::nullopt); // own entity isn't spawned on the owner

    // It winds up and hits: both the victim and the watcher see the hit, and health drops.
    REQUIRE(h.pumpUntil(6.0, [&]
    { return countHits(a, aid, HitKind::Hit) + countHits(a, aid, HitKind::Crit) > 0; }));
    CHECK(h.pumpUntil(1.0, [&]
    { return countHits(watcher, aid, HitKind::Hit) + countHits(watcher, aid, HitKind::Crit) > 0; }));
    REQUIRE(h.pumpUntil(1.0, [&]
    { return a.self().health < a.self().maxHealth; }));
    CHECK((a.self().state & net::kStateInCombat) != 0);

    // Blocking while facing it: hits come in as Blocked, for less, and cost stamina.
    a.setHeldButtons(net::kButtonBlock);
    const u16 staminaBefore = a.self().stamina;
    REQUIRE(h.pumpUntil(8.0, [&]
    { return countHits(a, aid, HitKind::Blocked) > 0; }));
    float hitAmount = 0.0f, blockedAmount = 0.0f;
    for (const auto& e : a.combatEvents())
    {
        if (e.target != aid) continue;
        if (e.kind == static_cast<u8>(HitKind::Hit)) hitAmount = e.amount;
        if (e.kind == static_cast<u8>(HitKind::Blocked)) blockedAmount = e.amount;
    }
    CHECK(blockedAmount > 0.0f);
    CHECK(blockedAmount < hitAmount);
    CHECK(h.server->combatantOf(aid)->vitals.stamina < static_cast<double>(staminaBefore) + 30.0);
    a.setHeldButtons(0);

    // Nearly dead: the next swing kills. Dead players can't move, and Respawn brings them back.
    h.server->combatantOf(aid)->vitals.health = 1.0;
    REQUIRE(h.pumpUntil(8.0, [&]
    { return (a.self().state & net::kStateDead) != 0; }));
    CHECK(a.self().health == 0);
    const u32 req = a.sendAction(net::ActionKind::Respawn);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.result(req).has_value(); }));
    CHECK_MESSAGE(a.result(req)->ok, a.result(req)->message);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return (a.self().state & net::kStateDead) == 0 && a.self().health == a.self().maxHealth; }));

    // Respawning when alive is refused; so is spawning creatures without dev commands (checked below).
    const u32 again = a.sendAction(net::ActionKind::Respawn);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.result(again).has_value(); }));
    CHECK_FALSE(a.result(again)->ok);

    // Dev command: spawn a dummy in front of you.
    const u32 spawnReq = a.sendAction(net::ActionKind::SpawnCreature, {}, {"training_dummy"});
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.result(spawnReq).has_value(); }));
    CHECK(a.result(spawnReq)->ok);
    CHECK(h.server->creatures().size() == 2);

    // Dev command: return to the world spawn point from far away.
    h.server->debugTeleport(aid, {300.5f, 80.0f, -300.5f});
    const u32 home = a.sendAction(net::ActionKind::ReturnToSpawn);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.result(home).has_value(); }));
    CHECK_MESSAGE(a.result(home)->ok, a.result(home)->message);
    const glm::vec3 back = h.server->combatantOf(aid)->position;
    CHECK(std::abs(back.x) < 16.0f);
    CHECK(std::abs(back.z) < 16.0f);
}

TEST_CASE("Leaving during a fight: the character stays, can be hit and is picked up again (Stage 17 milestone 3, ENet)")
{
    constexpr u16 kPort = 27224;
    constexpr double kStay = 3.0;
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_leaving";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(kPort, true, dir, kStay);
        auto& watcher = h.addBot("watcher", kPort, {3.5f, 0.5f});
        const auto join = [&]() -> sim::BotClient&
        {
            auto& b = h.addBot("fighter", kPort, {0.5f, 0.5f});
            REQUIRE(h.pumpUntil(20.0, [&]
            { return b.connected() && b.haveInventory() && b.self().maxHealth > 0 && h.server->world().columnReadyAt(b.position().x, b.position().z) && watcher.knows(b.entityId()); }));
            h.pumpUntil(0.5, []
            { return false; });
            return b;
        };
        const auto leave = [&](sim::BotClient& b) // the connection ends; the server hears of it
        {
            b.stop();
            std::erase_if(h.bots, [&](const auto& p)
            { return p.get() == &b; });
            h.pumpUntil(0.5, []
            { return false; });
        };
        const auto hit = [&](net::NetId id, double power)
        {
            const net::NetId brute = h.server->spawnCreature("brute", h.server->combatantOf(id)->position + glm::vec3(0.0f, 0.5f, -2.0f));
            REQUIRE(brute != 0);
            h.server->debugHit(brute, id, power);
            return brute;
        };
        REQUIRE(h.pumpUntil(10.0, [&]
        { return watcher.connected(); }));

        // Not in a fight: gone at once.
        auto* f = &join();
        net::NetId id = f->entityId();
        leave(*f);
        CHECK(h.server->playerCount() == 1);
        CHECK(h.server->combatantOf(id) == nullptr);

        // In a fight: still there for everyone, not blocking any more, and hurt by what hits it.
        f = &join();
        id = f->entityId();
        f->setHeldButtons(net::kButtonBlock);
        const net::NetId brute = hit(id, 20.0);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return h.server->combatantOf(id)->blocking; }));
        leave(*f);
        REQUIRE(h.server->combatantOf(id) != nullptr);
        CHECK(h.server->playerCount() == 2);
        CHECK(watcher.knows(id));
        CHECK_FALSE(h.server->combatantOf(id)->blocking);
        const double before = h.server->combatantOf(id)->vitals.health;
        h.server->debugHit(brute, id, 15.0);
        CHECK(h.server->combatantOf(id)->vitals.health < before);
        const double hurt = h.server->combatantOf(id)->vitals.health;

        // Back in time: the same entity, where it stood, no healthier, and still hunted.
        const glm::vec3 stood = h.server->combatantOf(id)->position;
        f = &join();
        CHECK(f->entityId() == id);
        CHECK(h.server->playerCount() == 2);
        CHECK(h.server->combatantOf(id)->vitals.health <= hurt + 1.0);
        CHECK(static_cast<double>(f->self().health) <= hurt + 1.0);
        CHECK(glm::length(h.server->combatantOf(id)->position - stood) < 1.5f);
        CHECK(h.server->threatOn(brute, id) > 0.0);
        CHECK(watcher.knows(id));
        f->sendChat(net::ChatChannel::Say, "still here"); // the new client is heard
        CHECK(h.pumpUntil(3.0, [&]
        { return std::any_of(watcher.chat().begin(), watcher.chat().end(), [](const auto& m)
          { return m.text == "still here"; }); }));

        // Its first leaving is forgotten: it doesn't vanish when that time is up.
        h.pumpUntil(kStay + 0.5, []
        { return false; });
        CHECK(h.server->playerCount() == 2);
        CHECK(f->connected());

        // Not back in time: gone when it's over, for the watcher too.
        h.server->debugHit(brute, id, 1.0);
        leave(*f);
        CHECK(h.server->playerCount() == 2);
        REQUIRE(h.pumpUntil(kStay + 1.0, [&]
        { return h.server->playerCount() == 1; }));
        CHECK(h.pumpUntil(1.0, [&]
        { return !watcher.knows(id); }));

        // Killed after leaving: it comes back alive.
        f = &join();
        id = f->entityId();
        hit(id, 1.0);
        leave(*f);
        h.server->debugKill(id, 0);
        REQUIRE(h.pumpUntil(kStay + 1.0, [&]
        { return h.server->playerCount() == 1; }));
        f = &join();
        CHECK(f->self().health == f->self().maxHealth);
        id = f->entityId();

        // A moderator's kick doesn't wait, for one who is here or one who has left.
        hit(id, 1.0);
        leave(*f);
        CHECK(h.server->playerCount() == 2);
        CHECK(h.server->runServerCommand("kick fighter").ok);
        CHECK(h.server->playerCount() == 1);
        f = &join();
        hit(f->entityId(), 1.0);
        CHECK(h.server->runServerCommand("kick fighter").ok);
        CHECK(h.pumpUntil(1.5, [&]
        { return h.server->playerCount() == 1; }));
        std::erase_if(h.bots, [&](const auto& p)
        { return p.get() == f; });

        // The server stops meanwhile: saved with what it has.
        f = &join();
        id = f->entityId();
        hit(id, 1.0);
        leave(*f);
        REQUIRE(h.server->playerCount() == 2);
        h.server->debugGiveGold(id, 4321);
        h.server->shutdown();
        CHECK(h.server->combatantOf(id) == nullptr);
    }
    {
        Harness h(kPort, true, dir, kStay);
        auto& f = h.addBot("fighter", kPort, {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(10.0, [&]
        { return f.connected() && f.character().has_value(); }));
        CHECK(f.character()->gold >= 4321);
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Combat loopback: dev commands are off unless enabled")
{
    Harness h(27222, false);
    auto& a = h.addBot("plain", 27222, {0.5f, 0.5f});
    REQUIRE(h.pumpUntil(10.0, [&]
    { return a.connected() && a.self().maxHealth > 0; }));
    const u32 r = a.sendAction(net::ActionKind::SpawnCreature, {}, {"brute"});
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.result(r).has_value(); }));
    CHECK_FALSE(a.result(r)->ok);
    CHECK(h.server->creatures().empty());
    const u32 home = a.sendAction(net::ActionKind::ReturnToSpawn);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.result(home).has_value(); }));
    CHECK_FALSE(a.result(home)->ok);
}

TEST_CASE("Combat loopback: classes, abilities, cooldowns, XP, specialization and saving")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_characters";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Harness h(27223, true, dir);
    auto& f = h.addBot("Fighter1", 27223, {0.5f, 0.5f});
    auto& m = h.addBot("Mage1", 27223, {2.5f, 0.5f});
    auto& hl = h.addBot("Healer1", 27223, {-1.5f, 0.5f});
    REQUIRE(h.pumpUntil(10.0, [&]
    { return f.character() && m.character() && hl.character(); }));
    REQUIRE(h.pumpUntil(20.0, [&]
    { return h.server->world().columnReadyAt(f.position().x, f.position().z); }));
    REQUIRE(h.pumpUntil(20.0, [&] // nothing between the three
    { return test::clearTrees(*h.server, h.content->blockRegistry, -8, -8, 8, 8).has_value(); }));
    h.pumpUntil(0.6, []
    {
        return false;
    });
    for (auto* b : {&f, &m, &hl}) b->setYaw(0.0f);
    CHECK((f.character()->flags & net::kCharNeedsClass) != 0);

    auto act = [&](sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints, std::vector<std::string> strs)
    {
        const u32 id = b.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(h.pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        h.pumpUntil(0.15, []
        {
            return false;
        });
        return *b.result(id);
    };
    auto cast = [&](sim::BotClient& b, const char* ability, glm::vec3 dir = {0, 0, -1}, net::NetId hint = 0)
    {
        return b.sendCast(ability, eyeOf(b), glm::normalize(dir), hint);
    };

    // Classes: each picks a starter; the abilities arrive (and go on the bar).
    CHECK(act(f, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
    CHECK(act(m, net::ActionKind::ChooseClass, {}, {"mage"}).ok);
    CHECK(act(hl, net::ActionKind::ChooseClass, {}, {"healer"}).ok);
    CHECK_FALSE(act(f, net::ActionKind::ChooseSpec, {}, {"fighter_might"}).ok); // level 1: too early
    CHECK_FALSE(act(f, net::ActionKind::ChooseClass, {}, {"knight"}).ok);       // not a starter
    REQUIRE(h.pumpUntil(2.0, [&]
    { return f.character()->cls == ItemDatabase::hashId("fighter"); }));
    const auto& known = f.character()->abilities;
    CHECK(std::find(known.begin(), known.end(), ItemDatabase::hashId("cleave")) != known.end());
    CHECK(std::find(known.begin(), known.end(), ItemDatabase::hashId("strike")) != known.end());
    // Auto Attack first (it does the basic attacks, which get no button of their own), then skills.
    CHECK((*f.actionBar())[0] == BarSlot{BarKind::Action, "attack"});
    CHECK((*f.actionBar())[1] == BarSlot{BarKind::Ability, "cleave"});
    CHECK(std::find(f.actionBar()->begin(), f.actionBar()->end(), BarSlot{BarKind::Ability, "strike"}) == f.actionBar()->end());

    // A training dummy in front of the fighter.
    const net::NetId dummy = h.server->spawnCreature("training_dummy", f.position() + glm::vec3(0.0f, 0.3f, -2.0f), 3.14159f);
    REQUIRE(dummy != 0);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return f.knows(dummy) && m.knows(dummy) && hl.knows(dummy); }));
    h.pumpUntil(0.5, []
    { return false; }); // let it settle and its position history fill

    // Strike hits; an immediate second strike is still on cooldown.
    const u32 s1 = cast(f, "strike");
    REQUIRE(h.pumpUntil(2.0, [&]
    { return castEvent(f, s1, net::CastPhase::Complete) || castEvent(f, s1, net::CastPhase::Rejected); }));
    if (const auto* rej = castEvent(f, s1, net::CastPhase::Rejected)) FAIL("strike rejected: " << rej->reason);
    REQUIRE(h.pumpUntil(2.0, [&]
    { return eventsWith(f, dummy, "strike") > 0; }));
    CHECK(castEvent(f, s1, net::CastPhase::Complete) != nullptr);
    CHECK(eventsWith(m, dummy, "strike") > 0); // observers see it too
    const u32 s2 = cast(f, "strike");
    REQUIRE(h.pumpUntil(2.0, [&]
    { return castEvent(f, s2, net::CastPhase::Rejected) != nullptr; }));

    // Cleave costs stamina; abilities you don't know, or lack the weapon for, are refused.
    const u16 staminaBefore = f.self().stamina;
    h.pumpUntil(1.1, []
    { return false; }); // global cooldown
    const u32 c1 = cast(f, "cleave");
    REQUIRE(h.pumpUntil(2.0, [&]
    { return castEvent(f, c1, net::CastPhase::Complete) || castEvent(f, c1, net::CastPhase::Rejected); }));
    REQUIRE(castEvent(f, c1, net::CastPhase::Complete) != nullptr);
    CHECK(h.pumpUntil(1.0, [&]
    { return eventsWith(f, dummy, "cleave") > 0; }));
    CHECK(f.self().stamina < staminaBefore);
    const u32 bad = cast(f, "meteor");
    REQUIRE(h.pumpUntil(2.0, [&]
    { return castEvent(f, bad, net::CastPhase::Rejected) != nullptr; }));
    CHECK(castEvent(f, bad, net::CastPhase::Rejected)->reason.find("know") != std::string::npos);
    const u32 noBow = cast(f, "shoot");
    REQUIRE(h.pumpUntil(2.0, [&]
    { return castEvent(f, noBow, net::CastPhase::Rejected) != nullptr; }));
    CHECK(castEvent(f, noBow, net::CastPhase::Rejected)->reason.find("bow") != std::string::npos);

    // The mage's Arcane Bolt has a cast time, then flies to the soft-locked dummy.
    const u32 bolt = cast(m, "arcane_bolt", glm::vec3(-2.5f, 0.0f, -2.0f), dummy);
    REQUIRE(h.pumpUntil(2.0, [&]
    { return castEvent(m, bolt, net::CastPhase::Start) != nullptr; }));
    CHECK(castEvent(m, bolt, net::CastPhase::Start)->duration == doctest::Approx(1.0f));
    REQUIRE(h.pumpUntil(4.0, [&]
    { return eventsWith(m, dummy, "arcane_bolt") > 0; }));

    // The healer heals the fighter after the dummy... the fighter is unhurt: hurt it first.
    h.server->combatantOf(f.entityId())->vitals.health = 40.0;
    const u32 heal = cast(hl, "heal", f.position() + glm::vec3(0.0f, 0.9f, 0.0f) - eyeOf(hl), f.entityId());
    REQUIRE(h.pumpUntil(4.0, [&]
    { return countHits(hl, f.entityId(), HitKind::Heal) + countHits(hl, f.entityId(), HitKind::HealCrit) > 0; }));
    CHECK(castEvent(hl, heal, net::CastPhase::Complete) != nullptr);
    CHECK(h.server->combatantOf(f.entityId())->vitals.health > 40.0);

    // Renew with nobody under the cursor falls back to yourself: the status shows up on the healer.
    const u32 early = cast(hl, "renew", {0, 0, -1}); // unlocks at level 2
    REQUIRE(h.pumpUntil(2.0, [&]
    { return castEvent(hl, early, net::CastPhase::Rejected) != nullptr; }));
    CHECK(act(hl, net::ActionKind::SetLevel, {2}, {}).ok);
    h.pumpUntil(1.1, []
    { return false; }); // global cooldown
    const u32 renew = cast(hl, "renew", {0, 0, -1});
    REQUIRE(h.pumpUntil(2.0, [&]
    { return castEvent(hl, renew, net::CastPhase::Complete) || castEvent(hl, renew, net::CastPhase::Rejected); }));
    if (const auto* rej = castEvent(hl, renew, net::CastPhase::Rejected)) FAIL("renew rejected: " << rej->reason);
    REQUIRE(h.pumpUntil(2.0, [&]
    { const auto* st = hl.statusesOf(hl.entityId()); return st && !st->statuses.empty(); }));

    // XP: a nearly dead brute in front of the fighter; killing it gives its XP.
    const net::NetId brute = h.server->spawnCreature("brute", f.position() + glm::vec3(1.0f, 0.3f, -2.0f), 0.0f);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return f.knows(brute); }));
    h.pumpUntil(1.1, []
    {
        return false;
    });
    h.server->combatantOf(brute)->vitals.health = 1.0; // (out of combat it regenerates, so right before the swing)
    cast(f, "strike", glm::vec3(0.5f, 0.0f, -1.0f));
    REQUIRE(h.pumpUntil(4.0, [&]
    { return f.character()->xp >= 60; }));

    // Dev: level to 10 and choose a path (tier 2), then to 20 and a specialization under it (tier 3,
    // Stage 14), and channel Whirlwind (several ticks on the dummy).
    CHECK(act(f, net::ActionKind::SetLevel, {10}, {}).ok);
    REQUIRE(h.pumpUntil(2.0, [&]
    { return f.character()->level == 10 && (f.character()->flags & net::kCharCanSpecialize); }));
    CHECK_FALSE(act(f, net::ActionKind::ChooseSpec, {}, {"mercenary"}).ok); // tier 3: its path first
    CHECK(act(f, net::ActionKind::ChooseSpec, {}, {"fighter_might"}).ok);
    REQUIRE(h.pumpUntil(2.0, [&]
    { return f.character()->spec == ItemDatabase::hashId("fighter_might") && !(f.character()->flags & net::kCharCanSpecialize); }));
    CHECK_FALSE(act(f, net::ActionKind::ChooseSpec, {}, {"mercenary"}).ok); // level 10: too early
    CHECK(act(f, net::ActionKind::SetLevel, {20}, {}).ok);
    REQUIRE(h.pumpUntil(2.0, [&]
    { return f.character()->level == 20 && (f.character()->flags & net::kCharCanSpecialize); }));
    CHECK_FALSE(act(f, net::ActionKind::ChooseSpec, {}, {"monk"}).ok); // under another path
    CHECK(act(f, net::ActionKind::ChooseSpec, {}, {"mercenary"}).ok);
    REQUIRE(h.pumpUntil(2.0, [&]
    { return f.character()->spec == ItemDatabase::hashId("mercenary") && !(f.character()->flags & net::kCharCanSpecialize); }));
    h.pumpUntil(1.1, []
    {
        return false;
    });
    const u32 ww = cast(f, "whirlwind");
    REQUIRE(h.pumpUntil(2.0, [&]
    { return castEvent(f, ww, net::CastPhase::Start) != nullptr; }));
    REQUIRE(h.pumpUntil(3.5, [&]
    { return castEvent(f, ww, net::CastPhase::Complete) != nullptr; }));
    CHECK(eventsWith(f, dummy, "whirlwind") >= 3);
    CHECK(h.server->combatantOf(dummy)->alive()); // dummies never die

    // Saved: reconnecting brings back class, specialization and level. It was fighting the dummy, so
    // it stays a while first (Stage 17).
    f.stop();
    REQUIRE(h.pumpUntil(sim::kLeaveFightSeconds + 5.0, [&]
    { return h.server->playerCount() == 2; }));
    auto& f2 = h.addBot("Fighter1", 27223, {0.5f, 0.5f});
    REQUIRE(h.pumpUntil(10.0, [&]
    { return f2.character().has_value(); }));
    CHECK(f2.character()->cls == ItemDatabase::hashId("fighter"));
    CHECK(f2.character()->spec == ItemDatabase::hashId("mercenary"));
    CHECK(f2.character()->level == 20);
    CHECK(std::filesystem::exists(dir / "game.db"));
    for (auto& b : h.bots) b->stop();
    h.pumpUntil(0.3, []
    {
        return false;
    });
    h.server->shutdown();
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Debug no-aggro prevents hostile mobs from attacking the player")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_no_aggro_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    {
        Harness h(27239, true, dir);
        h.server->setNoAggro(true);
        auto& p = h.addBot("Tester", 27239, {0.5f, 0.5f});
        REQUIRE(h.pumpUntil(10.0, [&]
        { return p.character().has_value(); }));
        REQUIRE(h.pumpUntil(20.0, [&]
        { return h.server->world().columnReadyAt(p.position().x, p.position().z); }));
        REQUIRE((p.character()->flags & net::kCharNoAggro) != 0);

        const net::NetId brute = h.server->spawnCreature("brute", p.position() + glm::vec3(1.5f, 0.0f, 0.0f));
        REQUIRE(brute);
        const double hpBefore = h.server->combatantOf(p.entityId())->vitals.health;
        h.pumpUntil(2.5, []
        { return false; });
        CHECK(h.server->combatantOf(p.entityId())->vitals.health == doctest::Approx(hpBefore));

        // Toggling no-aggro off via dev action lets the brute aggro and attack.
        const u32 aid = p.sendAction(net::ActionKind::SetNoAggro, {0});
        REQUIRE(h.pumpUntil(3.0, [&]
        { return p.result(aid).has_value(); }));
        CHECK(p.result(aid)->ok);
        REQUIRE(h.pumpUntil(2.0, [&]
        { return (p.character()->flags & net::kCharNoAggro) == 0; }));
        REQUIRE(h.pumpUntil(5.0, [&]
        { return h.server->combatantOf(p.entityId())->vitals.health < hpBefore; }));

        for (auto& b : h.bots) b->stop();
        h.pumpUntil(0.2, []
        { return false; });
        h.server->shutdown();
    }
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Rogue over the network: Hide, what notices it, who sees it, Smoke Bomb and Backstab (Stage 14 milestone 3, ENet)")
{
    Harness h(27349, true);
    auto& v = h.addBot("Vex", 27349, {0.5f, 0.5f});
    auto& o = h.addBot("Ori", 27349, {2.5f, 0.5f});
    auto& s = h.addBot("Sly", 27349, {-1.5f, 0.5f});
    REQUIRE(h.pumpUntil(10.0, [&]
    { return v.character() && o.character() && s.character() && v.entityId() && o.entityId() && s.entityId(); }));
    REQUIRE(h.pumpUntil(20.0, [&]
    { return h.server->world().columnReadyAt(v.position().x, v.position().z); }));
    h.pumpUntil(0.6, []
    { return false; });
    auto act = [&](sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints, std::vector<std::string> strs = {})
    {
        const u32 id = b.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(h.pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        return *b.result(id);
    };
    auto castOk = [&](sim::BotClient& b, const char* ability, glm::vec3 dir = {0, 0, -1})
    {
        const u32 seq = b.sendCast(ability, eyeOf(b), glm::normalize(dir));
        REQUIRE(h.pumpUntil(3.0, [&]
        { return castEvent(b, seq, net::CastPhase::Complete) || castEvent(b, seq, net::CastPhase::Rejected); }));
        if (const auto* rej = castEvent(b, seq, net::CastPhase::Rejected)) FAIL(ability << " rejected: " << rej->reason);
    };
    auto settle = [&](double seconds)
    { h.pumpUntil(seconds, []
      { return false; }); };

    CHECK(act(v, net::ActionKind::ChooseClass, {}, {"rogue"}).ok);
    CHECK(act(v, net::ActionKind::SetLevel, {8}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    {
        const auto& k = v.character()->abilities;
        return v.character()->level == 8 && std::find(k.begin(), k.end(), ItemDatabase::hashId("smoke_bomb")) != k.end();
    }));
    CHECK(act(v, net::ActionKind::PartyInvite, {}, {"ori"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return o.partyInvite().has_value(); }));
    CHECK(act(o, net::ActionKind::PartyRespond, {1}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return v.party() && v.party()->members.size() == 2; }));

    const net::NetId vid = v.entityId();
    const glm::vec3 home = v.position();
    const sim::Combatant* vc = h.server->combatantOf(vid);
    REQUIRE(vc);
    auto moveSpeed = [&]
    {
        const auto it = vc->stats.find("move_speed");
        return it == vc->stats.end() ? 0.0 : it->second;
    };
    const double speed = moveSpeed();
    auto hidden = [&]
    { return vc->statuses.hidden(); };

    // Hide: hidden, at 70% speed.
    castOk(v, "hide");
    REQUIRE(h.pumpUntil(1.0, hidden));
    settle(0.2);
    CHECK(moveSpeed() == doctest::Approx(speed * 0.7));

    // A stranger 20 m away loses sight of you; your party doesn't. Within 8 m the stranger sees
    // you again, with the status that draws you faint.
    h.server->debugTeleport(s.entityId(), home + glm::vec3(20.0f, 1.0f, 0.0f));
    h.server->debugTeleport(o.entityId(), home + glm::vec3(-20.0f, 1.0f, 0.0f));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return !s.knows(vid); }));
    settle(0.3);
    CHECK(o.knows(vid));
    h.server->debugTeleport(s.entityId(), home + glm::vec3(6.0f, 1.0f, 0.0f));
    REQUIRE(h.pumpUntil(3.0, [&]
    {
        const net::StatusUpdate* st = s.statusesOf(vid);
        return s.knows(vid) && st && std::any_of(st->statuses.begin(), st->statuses.end(), [](const net::StatusEntry& e)
        { return e.status == ItemDatabase::hashId("hidden"); });
    }));
    CHECK(hidden()); // seeing isn't noticing: it's still on
    h.server->debugTeleport(s.entityId(), home + glm::vec3(0.0f, 1.0f, 30.0f));

    // A brute 8 m away doesn't notice you (it would at 12); 2 m away it does, and its blow ends Hide.
    const glm::vec3 brutePos = home + glm::vec3(0.0f, 0.3f, -8.0f);
    const net::NetId brute = h.server->spawnCreature("brute", brutePos, 0.0f);
    REQUIRE(brute != 0);
    settle(2.5);
    auto bruteHits = [&]
    {
        size_t n = 0;
        for (const auto& e : v.combatEvents())
            if (e.source == brute && e.target == vid) ++n;
        return n;
    };
    CHECK(bruteHits() == 0);
    CHECK(hidden());
    h.server->debugTeleport(vid, h.server->combatantOf(brute)->position + glm::vec3(0.0f, 0.7f, 2.0f));
    REQUIRE(h.pumpUntil(12.0, [&]
    { return !hidden(); }));
    CHECK(bruteHits() > 0);
    // Hide is ready again 10 s after it ended, not after it was cast.
    REQUIRE(h.pumpUntil(2.0, [&]
    {
        for (const auto& c : v.character()->cooldowns)
            if (c.ability == ItemDatabase::hashId("hide") && c.remaining > 8.0f) return true;
        return false;
    }));

    // Smoke Bomb dazes it.
    settle(1.1);
    castOk(v, "smoke_bomb");
    REQUIRE(h.pumpUntil(1.0, [&]
    { return h.server->combatantOf(brute)->statuses.has("dazed"); }));
    h.server->debugKill(brute, vid);

    // Backstab: two and a half times as hard from behind as in front (crits taken out). Creatures
    // face what they're fighting (a dummy, whoever is nearest), so from behind means while
    // someone else holds its attention: Ori, on the far side of the second dummy. Poison Blade poisons.
    h.server->debugTeleport(vid, home + glm::vec3(0.0f, 0.5f, 0.0f));
    settle(0.5);
    const glm::vec3 at = v.position();
    const net::NetId facing = h.server->spawnCreature("training_dummy", at + glm::vec3(0.0f, 0.3f, -2.0f), 3.14159f); // looks at you
    REQUIRE(facing != 0);
    v.setYaw(0.0f);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return v.knows(facing); }));
    settle(1.0);
    auto backstabOn = [&](net::NetId target)
    {
        for (const auto& e : v.combatEvents())
            if (e.source == vid && e.target == target && e.what == ItemDatabase::hashId("backstab"))
                return static_cast<double>(e.amount) / (e.kind == static_cast<u8>(HitKind::Crit) ? kCritMultiplier : 1.0);
        return 0.0;
    };
    castOk(v, "backstab", {0, 0, -1});
    REQUIRE(h.pumpUntil(2.0, [&]
    { return backstabOn(facing) > 0.0; }));
    const double front = backstabOn(facing);
    h.server->debugTeleport(o.entityId(), at + glm::vec3(0.0f, 0.5f, 3.2f));
    settle(0.5);
    const net::NetId away = h.server->spawnCreature("training_dummy", at + glm::vec3(0.0f, 0.3f, 2.0f), 0.0f); // turns to Ori: its back to you
    REQUIRE(away != 0);
    v.setYaw(3.14159f);
    settle(8.2); // Backstab's cooldown
    castOk(v, "backstab", {0, 0, 1});
    REQUIRE(h.pumpUntil(2.0, [&]
    { return backstabOn(away) > 0.0; }));
    INFO("front " << front << ", behind " << backstabOn(away));
    CHECK(backstabOn(away) / front == doctest::Approx(2.5).epsilon(0.02));
    settle(1.1);
    castOk(v, "poison_blade", {0, 0, 1});
    CHECK(h.pumpUntil(1.0, [&]
    { return h.server->combatantOf(away)->statuses.has("poisoned"); }));

    for (auto& b : h.bots) b->stop();
    h.pumpUntil(0.3, []
    { return false; });
}

TEST_CASE("Fighter over the network: Sunder, Execute, Hunter's Mark, Lay on Hands, Judgement and Flurry (Stage 14 milestone 4, ENet)")
{
    Harness h(27350, true);
    auto& f = h.addBot("Tor", 27350, {0.5f, 0.5f});
    REQUIRE(h.pumpUntil(10.0, [&]
    { return f.character() && f.entityId(); }));
    REQUIRE(h.pumpUntil(20.0, [&]
    { return h.server->world().columnReadyAt(f.position().x, f.position().z); }));
    h.pumpUntil(0.6, []
    { return false; });
    auto act = [&](net::ActionKind kind, std::vector<i32> ints, std::vector<std::string> strs = {})
    {
        const u32 id = f.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(h.pumpUntil(5.0, [&]
        { return f.result(id).has_value(); }));
        return *f.result(id);
    };
    auto knowsNow = [&](const char* ability)
    {
        const auto& k = f.character()->abilities;
        return std::find(k.begin(), k.end(), ItemDatabase::hashId(ability)) != k.end();
    };
    auto become = [&](int level, std::vector<const char*> choices, const char* expect)
    {
        CHECK(act(net::ActionKind::SetLevel, {level}).ok);
        for (const char* c : choices)
        {
            const auto r = act(net::ActionKind::ChooseSpec, {}, {c});
            CHECK_MESSAGE(r.ok, c << ": " << r.message);
        }
        REQUIRE(h.pumpUntil(3.0, [&]
        { return f.character()->level == level && knowsNow(expect); }));
    };
    auto castOk = [&](const char* ability, net::NetId hint = 0)
    {
        const u32 seq = f.sendCast(ability, eyeOf(f), glm::normalize(glm::vec3(0.0f, -0.2f, -1.0f)), hint);
        REQUIRE(h.pumpUntil(4.0, [&]
        { return castEvent(f, seq, net::CastPhase::Complete) || castEvent(f, seq, net::CastPhase::Rejected); }));
        if (const auto* rej = castEvent(f, seq, net::CastPhase::Rejected)) FAIL(ability << " rejected: " << rej->reason);
    };
    auto settle = [&](double seconds)
    { h.pumpUntil(seconds, []
      { return false; }); };
    const net::NetId fid = f.entityId();
    // The last blow of `what` on `target`, with crits taken out (0 = none since `after`).
    auto lastHit = [&](net::NetId target, const char* what, size_t after)
    {
        double amount = 0.0;
        const auto& ev = f.combatEvents();
        for (size_t i = after; i < ev.size(); ++i)
            if (ev[i].source == fid && ev[i].target == target && ev[i].what == ItemDatabase::hashId(what))
                amount = static_cast<double>(ev[i].amount) / (ev[i].kind == static_cast<u8>(HitKind::Crit) ? kCritMultiplier : 1.0);
        return amount;
    };

    CHECK(act(net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
    become(14, {"fighter_might"}, "execute");
    CHECK(knowsNow("hamstring"));
    const net::NetId dummy = h.server->spawnCreature("training_dummy", f.position() + glm::vec3(0.0f, 0.3f, -2.0f), 3.14159f);
    REQUIRE(dummy != 0);
    f.setYaw(0.0f);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return f.knows(dummy); }));
    settle(1.0);
    sim::Combatant* dc = h.server->combatantOf(dummy);
    REQUIRE(dc);

    // Sunder splits its armour.
    castOk("sunder");
    REQUIRE(h.pumpUntil(1.0, [&]
    { return dc->statuses.has("sundered"); }));

    // Execute: three times as hard below 30% health.
    settle(1.1);
    size_t mark = f.combatEvents().size();
    castOk("execute");
    REQUIRE(h.pumpUntil(2.0, [&]
    { return lastHit(dummy, "execute", mark) > 0.0; }));
    const double full = lastHit(dummy, "execute", mark);
    settle(10.1);
    dc->vitals.health = dc->vitals.maxHealth * 0.2;
    mark = f.combatEvents().size();
    castOk("execute");
    REQUIRE(h.pumpUntil(2.0, [&]
    { return lastHit(dummy, "execute", mark) > 0.0; }));
    INFO("full " << full << ", low " << lastHit(dummy, "execute", mark));
    CHECK(lastHit(dummy, "execute", mark) / full == doctest::Approx(3.0).epsilon(0.02));

    // A Ranger's Hunter's Mark: everyone's blows land 15% harder.
    become(24, {"fighter_nature", "ranger"}, "hunters_mark");
    CHECK(knowsNow("aimed_shot"));
    CHECK(knowsNow("barkskin"));
    CHECK_FALSE(knowsNow("execute"));
    settle(1.1);
    mark = f.combatEvents().size();
    castOk("strike");
    REQUIRE(h.pumpUntil(2.0, [&]
    { return lastHit(dummy, "strike", mark) > 0.0; }));
    const double plain = lastHit(dummy, "strike", mark);
    settle(1.1);
    castOk("hunters_mark", dummy);
    REQUIRE(h.pumpUntil(1.0, [&]
    { return dc->statuses.has("marked"); }));
    settle(1.1);
    mark = f.combatEvents().size();
    castOk("strike");
    REQUIRE(h.pumpUntil(2.0, [&]
    { return lastHit(dummy, "strike", mark) > 0.0; }));
    INFO("plain " << plain << ", marked " << lastHit(dummy, "strike", mark));
    CHECK(lastHit(dummy, "strike", mark) / plain == doctest::Approx(1.15).epsilon(0.02));

    // A Paladin lays on hands (on itself, with nobody pointed at) and passes Judgement at 28.
    become(28, {"fighter_discipline", "paladin"}, "judgement");
    sim::Combatant* fc = h.server->combatantOf(fid);
    REQUIRE(fc);
    settle(1.1);
    fc->vitals.health = fc->vitals.maxHealth * 0.3;
    const double low = fc->vitals.health;
    const u32 seq = f.sendCast("lay_on_hands", eyeOf(f), {0, 1, 0}); // at the sky: nobody
    REQUIRE(h.pumpUntil(3.0, [&]
    { return castEvent(f, seq, net::CastPhase::Complete) || castEvent(f, seq, net::CastPhase::Rejected); }));
    CHECK(fc->vitals.health > low + 50.0);
    settle(1.1);
    castOk("judgement");
    CHECK(h.pumpUntil(1.0, [&]
    { return dc->statuses.has("stunned"); }));

    // A Monk's Flurry lands three blows.
    become(28, {"fighter_discipline", "monk"}, "flurry");
    settle(1.6);
    mark = f.combatEvents().size();
    castOk("flurry");
    CHECK(h.pumpUntil(2.5, [&]
    {
        size_t n = 0;
        const auto& ev = f.combatEvents();
        for (size_t i = mark; i < ev.size(); ++i)
            if (ev[i].source == fid && ev[i].target == dummy && ev[i].what == ItemDatabase::hashId("flurry")) ++n;
        return n >= 3;
    }));

    for (auto& b : h.bots) b->stop();
    h.pumpUntil(0.3, []
    { return false; });
}

TEST_CASE("Mage over the network: a second school's spell, Combustion, Fire Storm and Ice Block (Stage 14 milestone 5, ENet)")
{
    Harness h(27351, true);
    auto& m = h.addBot("Ilse", 27351, {0.5f, 0.5f});
    REQUIRE(h.pumpUntil(10.0, [&]
    { return m.character() && m.entityId(); }));
    REQUIRE(h.pumpUntil(20.0, [&]
    { return h.server->world().columnReadyAt(m.position().x, m.position().z); }));
    h.pumpUntil(0.6, []
    { return false; });
    auto act = [&](net::ActionKind kind, std::vector<i32> ints, std::vector<std::string> strs = {})
    {
        const u32 id = m.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(h.pumpUntil(5.0, [&]
        { return m.result(id).has_value(); }));
        return *m.result(id);
    };
    auto knowsNow = [&](const char* ability)
    {
        const auto& k = m.character()->abilities;
        return std::find(k.begin(), k.end(), ItemDatabase::hashId(ability)) != k.end();
    };
    auto castOk = [&](const char* ability, glm::vec3 dir, net::NetId hint = 0)
    {
        const u32 seq = m.sendCast(ability, eyeOf(m), glm::normalize(dir), hint);
        REQUIRE(h.pumpUntil(6.0, [&]
        { return castEvent(m, seq, net::CastPhase::Complete) || castEvent(m, seq, net::CastPhase::Rejected); }));
        if (const auto* rej = castEvent(m, seq, net::CastPhase::Rejected)) FAIL(ability << " rejected: " << rej->reason);
    };
    auto settle = [&](double seconds)
    { h.pumpUntil(seconds, []
      { return false; }); };
    const net::NetId mid = m.entityId();
    sim::Combatant* mc = h.server->combatantOf(mid);
    REQUIRE(mc);

    CHECK(act(net::ActionKind::ChooseClass, {}, {"mage"}).ok);
    CHECK(act(net::ActionKind::SetLevel, {24}).ok);
    CHECK(act(net::ActionKind::ChooseSpec, {}, {"mage_fire"}).ok);
    CHECK(act(net::ActionKind::ChooseSpec, {}, {"pyromancer"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return knowsNow("combustion"); }));

    // A second school: a point in Fire's Frost branch teaches Frost Snap and locks Arcana's.
    CHECK_FALSE(knowsNow("frost_snap"));
    CHECK(act(net::ActionKind::TalentLearn, {}, {"fire_frost_lesser1"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return knowsNow("frost_snap"); }));
    CHECK(act(net::ActionKind::TalentLearn, {}, {"fire_arcana_lesser1"}).message == "You chose Frost (second school): only one of these");
    CHECK_FALSE(knowsNow("arcane_spark"));

    const net::NetId dummy = h.server->spawnCreature("training_dummy", m.position() + glm::vec3(0.0f, 0.3f, -3.0f), 3.14159f);
    REQUIRE(dummy != 0);
    m.setYaw(0.0f);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return m.knows(dummy); }));
    settle(1.0);
    const sim::Combatant* dc = h.server->combatantOf(dummy);
    REQUIRE(dc);
    castOk("frost_snap", {0.0f, -0.15f, -1.0f}, dummy);
    REQUIRE(h.pumpUntil(1.0, [&]
    { return dc->statuses.has("chilled"); }));

    // Combustion: 40% more spell power.
    auto spellPower = [&]
    { return mc->stats.at("spell_power"); };
    settle(1.1);
    const double sp = spellPower();
    castOk("combustion", {0, 0, -1});
    REQUIRE(h.pumpUntil(1.0, [&]
    { return mc->statuses.has("combustion"); }));
    settle(0.2);
    CHECK(spellPower() == doctest::Approx(sp * 1.4));

    // Fire Storm: three ticks where it's aimed (at the dummy's feet), each burning.
    settle(1.1);
    const size_t before = eventsWith(m, dummy, "fire_storm");
    castOk("fire_storm", {0.0f, -1.6f, -3.0f});
    CHECK(h.pumpUntil(2.0, [&]
    { return eventsWith(m, dummy, "fire_storm") >= before + 3; }));
    CHECK(dc->statuses.has("burning"));

    // A Frostweaver's Ice Block: nothing hurts, nothing moves.
    CHECK(act(net::ActionKind::ChooseSpec, {}, {"mage_frost"}).ok);
    CHECK(act(net::ActionKind::ChooseSpec, {}, {"frostweaver"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return knowsNow("ice_block") && !knowsNow("frost_snap"); })); // the Fire tree's talents went with it
    castOk("ice_block", {0, 0, -1});
    REQUIRE(h.pumpUntil(1.0, [&]
    { return mc->statuses.invulnerable(); }));
    CHECK(mc->statuses.rooted());

    for (auto& b : h.bots) b->stop();
    h.pumpUntil(0.3, []
    { return false; });
}

TEST_CASE("Healer over the network: Greater Heal, Divine Hymn, Wild Growth, Healing Rain, Earth Shield and Thunderstorm (Stage 14 milestone 6, ENet)")
{
    Harness h(27352, true);
    auto& m = h.addBot("Mira", 27352, {0.5f, 0.5f});
    REQUIRE(h.pumpUntil(10.0, [&]
    { return m.character() && m.entityId(); }));
    REQUIRE(h.pumpUntil(20.0, [&]
    { return h.server->world().columnReadyAt(m.position().x, m.position().z); }));
    h.pumpUntil(0.6, []
    { return false; });
    auto act = [&](net::ActionKind kind, std::vector<i32> ints, std::vector<std::string> strs = {})
    {
        const u32 id = m.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(h.pumpUntil(5.0, [&]
        { return m.result(id).has_value(); }));
        return *m.result(id);
    };
    auto knowsNow = [&](const char* ability)
    {
        const auto& k = m.character()->abilities;
        return std::find(k.begin(), k.end(), ItemDatabase::hashId(ability)) != k.end();
    };
    auto castOk = [&](const char* ability, glm::vec3 dir)
    {
        const u32 seq = m.sendCast(ability, eyeOf(m), glm::normalize(dir));
        REQUIRE(h.pumpUntil(6.0, [&]
        { return castEvent(m, seq, net::CastPhase::Complete) || castEvent(m, seq, net::CastPhase::Rejected); }));
        if (const auto* rej = castEvent(m, seq, net::CastPhase::Rejected)) FAIL(ability << " rejected: " << rej->reason);
    };
    auto settle = [&](double seconds)
    { h.pumpUntil(seconds, []
      { return false; }); };
    auto become = [&](std::vector<const char*> choices, const char* expect)
    {
        for (const char* c : choices) CHECK_MESSAGE(act(net::ActionKind::ChooseSpec, {}, {c}).ok, c);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return knowsNow(expect); }));
        settle(1.1);
    };
    const net::NetId mid = m.entityId();
    sim::Combatant* mc = h.server->combatantOf(mid);
    REQUIRE(mc);
    const glm::vec3 sky{0.0f, 1.0f, 0.0f}; // nobody pointed at: heals land on yourself
    auto healsOnMe = [&](const char* what)
    { return eventsWith(m, mid, what); };

    CHECK(act(net::ActionKind::ChooseClass, {}, {"healer"}).ok);
    CHECK(act(net::ActionKind::SetLevel, {24}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return m.character()->level == 24 && knowsNow("sanctuary") && knowsNow("flash_heal"); }));

    // A Cleric's Greater Heal, then Divine Hymn's three ticks.
    become({"healer_light", "cleric"}, "divine_hymn");
    mc->vitals.health = mc->vitals.maxHealth * 0.2;
    double low = mc->vitals.health;
    castOk("greater_heal", sky);
    CHECK(mc->vitals.health > low + 60.0);
    settle(1.1);
    mc->vitals.health = mc->vitals.maxHealth * 0.2;
    castOk("divine_hymn", sky);
    CHECK(h.pumpUntil(2.0, [&]
    { return healsOnMe("divine_hymn") >= 3; }));

    // A Druid's Wild Growth.
    become({"healer_nature", "druid"}, "wild_growth");
    castOk("wild_growth", sky);
    CHECK(h.pumpUntil(1.0, [&]
    { return mc->statuses.has("wild_growth"); }));

    // An Elementalist's Healing Rain at its own feet; a Shaman's Earth Shield and Thunderstorm.
    become({"healer_elements", "shaman"}, "thunderstorm");
    mc->vitals.health = mc->vitals.maxHealth * 0.2;
    low = mc->vitals.health;
    castOk("healing_rain", {0.0f, -1.0f, -0.05f});
    CHECK(h.pumpUntil(2.0, [&]
    { return healsOnMe("healing_rain") >= 3; }));
    CHECK(mc->vitals.health > low);
    settle(1.1);
    castOk("earth_shield", sky);
    CHECK(h.pumpUntil(1.0, [&]
    { return mc->statuses.has("earth_shield"); }));
    const net::NetId dummy = h.server->spawnCreature("training_dummy", m.position() + glm::vec3(0.0f, 0.3f, -3.0f), 3.14159f);
    REQUIRE(dummy != 0);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return m.knows(dummy); }));
    settle(1.1);
    castOk("thunderstorm", {0, 0, -1});
    CHECK(h.pumpUntil(1.0, [&]
    { return h.server->combatantOf(dummy)->statuses.has("dazed"); }));

    for (auto& b : h.bots) b->stop();
    h.pumpUntil(0.3, []
    { return false; });
}

TEST_CASE("Rogue's Paths over the network: Garrote, Cheap Shot, Fan of Knives, Vanish, bows, Rain of Arrows, Snare Trap and Venom Arrow (Stage 14 milestone 7, ENet)")
{
    Harness h(27353, true);
    auto& r = h.addBot("Rook", 27353, {0.5f, 0.5f});
    REQUIRE(h.pumpUntil(10.0, [&]
    { return r.character() && r.entityId(); }));
    REQUIRE(h.pumpUntil(20.0, [&]
    { return h.server->world().columnReadyAt(r.position().x, r.position().z); }));
    h.pumpUntil(0.6, []
    { return false; });
    auto act = [&](net::ActionKind kind, std::vector<i32> ints, std::vector<std::string> strs = {})
    {
        const u32 id = r.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(h.pumpUntil(5.0, [&]
        { return r.result(id).has_value(); }));
        return *r.result(id);
    };
    auto knowsNow = [&](const char* ability)
    {
        const auto& k = r.character()->abilities;
        return std::find(k.begin(), k.end(), ItemDatabase::hashId(ability)) != k.end();
    };
    const net::NetId rid = r.entityId();
    sim::Combatant* rc = h.server->combatantOf(rid);
    REQUIRE(rc);
    auto castOk = [&](const char* ability, glm::vec3 dir = {0, 0, -1})
    {
        rc->vitals.stamina = rc->vitals.maxStamina;
        const u32 seq = r.sendCast(ability, eyeOf(r), glm::normalize(dir));
        REQUIRE(h.pumpUntil(6.0, [&]
        { return castEvent(r, seq, net::CastPhase::Complete) || castEvent(r, seq, net::CastPhase::Rejected); }));
        if (const auto* rej = castEvent(r, seq, net::CastPhase::Rejected)) FAIL(ability << " rejected: " << rej->reason);
    };
    auto settle = [&](double seconds)
    { h.pumpUntil(seconds, []
      { return false; }); };
    auto become = [&](std::vector<const char*> choices, const char* expect)
    {
        for (const char* c : choices) CHECK_MESSAGE(act(net::ActionKind::ChooseSpec, {}, {c}).ok, c);
        REQUIRE(h.pumpUntil(3.0, [&]
        { return knowsNow(expect); }));
        settle(1.1);
    };

    CHECK(act(net::ActionKind::ChooseClass, {}, {"rogue"}).ok);
    CHECK(act(net::ActionKind::SetLevel, {28}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return r.character()->level == 28 && knowsNow("smoke_bomb"); }));

    const glm::vec3 at = r.position() + glm::vec3(0.0f, 0.3f, -2.0f);
    const net::NetId dummy = h.server->spawnCreature("training_dummy", at, 3.14159f);
    REQUIRE(dummy != 0);
    r.setYaw(0.0f);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return r.knows(dummy); }));
    settle(1.0);
    sim::Combatant* dc = h.server->combatantOf(dummy);
    REQUIRE(dc);
    auto dummyHas = [&](const char* status)
    { return h.pumpUntil(1.5, [&]
      { return dc->statuses.has(status); }); };
    const glm::vec3 toDummy = at + glm::vec3(0.0f, 0.9f, 0.0f) - eyeOf(r);
    const glm::vec3 toGround = at - glm::vec3(0.0f, 0.3f, 0.0f) - eyeOf(r);

    // A Thief: Garrote bleeds, Cheap Shot stuns, Fan of Knives hits all around.
    become({"rogue_thieves", "thief"}, "shadowstep");
    castOk("garrote");
    CHECK(dummyHas("bleeding"));
    settle(1.1);
    castOk("cheap_shot");
    CHECK(dummyHas("stunned"));
    settle(1.1);
    castOk("fan_of_knives");
    CHECK(h.pumpUntil(1.5, [&]
    { return eventsWith(r, dummy, "fan_of_knives") > 0; }));

    // An Assassin: Eviscerate lands, and Vanish hides it and makes it untouchable.
    become({"rogue_thieves", "assassin"}, "vanish");
    CHECK_FALSE(knowsNow("fan_of_knives"));
    castOk("eviscerate");
    CHECK(h.pumpUntil(1.5, [&]
    { return eventsWith(r, dummy, "eviscerate") > 0; }));
    settle(1.1);
    castOk("vanish");
    CHECK(h.pumpUntil(1.0, [&]
    { return rc->statuses.hidden() && rc->statuses.has("evading"); }));

    // The bow abilities need a bow: refused empty-handed, then given one.
    become({"rogue_discipline", "archer"}, "steady_aim");
    {
        const u32 seq = r.sendCast("crippling_shot", eyeOf(r), glm::normalize(toDummy));
        REQUIRE(h.pumpUntil(3.0, [&]
        { return castEvent(r, seq, net::CastPhase::Rejected) != nullptr; }));
        CHECK(castEvent(r, seq, net::CastPhase::Rejected)->reason.find("bow") != std::string::npos);
    }
    Inventory* inv = h.server->inventoryOf(rid);
    REQUIRE(inv);
    inv->set(kEquipBase + 0, GearInstance{9001, "bow", {{"limbs", "bow_limbs", "oak"}, {"string", "bowstring", "linen"}}});
    settle(1.1);
    castOk("crippling_shot", toDummy);
    CHECK(dummyHas("hamstrung"));
    settle(1.1);
    castOk("steady_aim", {0.0f, 1.0f, 0.0f});
    CHECK(h.pumpUntil(1.0, [&]
    { return rc->statuses.has("steady_aim"); }));
    settle(1.1);
    castOk("rain_of_arrows", toGround);
    CHECK(h.pumpUntil(4.0, [&]
    { return eventsWith(r, dummy, "rain_of_arrows") >= 3; }));

    // The Rogue's Ranger: the shared core, Snare Trap pins, Venom Arrow poisons.
    become({"rogue_wilds", "rogue_ranger"}, "venom_arrow");
    CHECK(knowsNow("aimed_shot"));
    CHECK(knowsNow("hunters_mark"));
    CHECK_FALSE(knowsNow("pinning_shot"));
    castOk("snare_trap", toGround);
    CHECK(dummyHas("pinned"));
    settle(1.1);
    castOk("venom_arrow", toDummy);
    CHECK(dummyHas("poisoned"));

    for (auto& b : h.bots) b->stop();
    h.pumpUntil(0.3, []
    { return false; });
}

TEST_CASE("Damage over time over the network: a Paladin's poison runs out a quarter sooner (Stage 14 milestone 8, ENet)")
{
    Harness h(27354, true);
    auto& r = h.addBot("Rook", 27354, {0.5f, 0.5f});
    auto& p = h.addBot("Pell", 27354, {2.5f, 0.5f});
    REQUIRE(h.pumpUntil(10.0, [&]
    { return r.character() && r.entityId() && p.character() && p.entityId(); }));
    REQUIRE(h.pumpUntil(20.0, [&]
    { return h.server->world().columnReadyAt(r.position().x, r.position().z); }));
    h.pumpUntil(0.6, []
    { return false; });
    auto act = [&](sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints, std::vector<std::string> strs = {})
    {
        const u32 id = b.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(h.pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        return *b.result(id);
    };
    auto settle = [&](double seconds)
    { h.pumpUntil(seconds, []
      { return false; }); };
    auto knows = [&](sim::BotClient& b, const char* ability)
    {
        const auto& k = b.character()->abilities;
        return std::find(k.begin(), k.end(), ItemDatabase::hashId(ability)) != k.end();
    };
    const net::NetId pid = p.entityId();
    sim::Combatant* pc = h.server->combatantOf(pid);
    REQUIRE(pc);
    auto dotResist = [&]
    {
        const auto it = pc->stats.find("dot_resist");
        return it == pc->stats.end() ? 0.0 : it->second;
    };

    // A plain Fighter has none; a Paladin has the core's 0.25, and its own client is told.
    CHECK(act(r, net::ActionKind::ChooseClass, {}, {"rogue"}).ok);
    CHECK(act(r, net::ActionKind::SetLevel, {8}).ok);
    CHECK(act(p, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
    CHECK(act(p, net::ActionKind::SetLevel, {24}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return knows(r, "poison_blade") && p.character()->level == 24; }));
    settle(0.3);
    CHECK(dotResist() == doctest::Approx(0.0));
    CHECK(act(p, net::ActionKind::ChooseSpec, {}, {"fighter_discipline"}).ok);
    CHECK(act(p, net::ActionKind::ChooseSpec, {}, {"paladin"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return knows(p, "lay_on_hands"); }));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return dotResist() == doctest::Approx(0.25); }));
    REQUIRE(h.pumpUntil(3.0, [&]
    {
        const auto& s = p.playerStats();
        const auto it = s.find("dot_resist");
        return it != s.end() && it->second == doctest::Approx(0.25f);
    }));

    // A duel, then Poison Blade: 8 seconds of poison last 6 on the Paladin.
    CHECK(act(r, net::ActionKind::DuelRequest, {}, {"Pell"}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return p.duel().phase == net::DuelPhase::Incoming; }));
    CHECK(act(p, net::ActionKind::DuelRespond, {1}).ok);
    REQUIRE(h.pumpUntil(6.0, [&]
    { return r.duel().phase == net::DuelPhase::Active && p.duel().phase == net::DuelPhase::Active; }));
    h.server->debugTeleport(pid, r.position() + glm::vec3(0.0f, 0.5f, -1.5f));
    settle(0.5);
    const glm::vec3 dir = glm::normalize(p.position() + glm::vec3(0.0f, 1.0f, 0.0f) - eyeOf(r));
    const u32 seq = r.sendCast("poison_blade", eyeOf(r), dir, pid);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return castEvent(r, seq, net::CastPhase::Complete) || castEvent(r, seq, net::CastPhase::Rejected); }));
    if (const auto* rej = castEvent(r, seq, net::CastPhase::Rejected)) FAIL("poison_blade rejected: " << rej->reason);
    const ActiveStatus* poison = nullptr;
    REQUIRE(h.pumpUntil(1.5, [&]
    {
        for (const ActiveStatus& a : pc->statuses.active())
            if (a.def->id == "poisoned") poison = &a;
        return poison != nullptr;
    }));
    CHECK(poison->remaining <= 6.0 + 1e-6);
    CHECK(poison->remaining > 5.0);

    for (auto& b : h.bots) b->stop();
    h.pumpUntil(0.3, []
    { return false; });
}
