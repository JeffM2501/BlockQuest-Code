// Stage 5 over real ENet (docs/DUNGEONS.md, docs/AI_AND_NAVIGATION.md): portal groups share an
// instance, realms are isolated, leaving returns you to the portal, the Bone Warden's encounter
// (seal, phases and adds, reset on a wipe, rewards on the kill), and creature AI (ranged kiting,
// group aggro, leashing when it can't reach you).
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

    explicit Harness(u16 p, bool portal = true) : port(p)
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
        cfg.vfs = &assets.vfs;
        if (portal) cfg.dungeonPortal = "crypt";
        cfg.portalWindow = 1.5;
        cfg.exitWindow = 1.2;
        cfg.instanceLinger = 1.0;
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
        pumpUntil(s, []
        {
            return false;
        });
    }
};

// The dev portal (--dungeon-portal) stands at x = -8, z = 8; its trigger is the cell in the middle.
const glm::vec3 kPortal{-7.5f, 0.0f, 8.5f};

float flat(const glm::vec3& a, const glm::vec3& b) { return glm::length(glm::vec2(a.x - b.x, a.z - b.z)); }

bool sawMessage(const sim::BotClient& b, const std::string& part)
{
    for (const auto& m : b.messages())
        if (m.find(part) != std::string::npos) return true;
    return false;
}

} // namespace

TEST_CASE("Dungeon loopback: a portal group shares an instance; realms are isolated; leaving returns to the portal")
{
    Harness h(27231);
    auto& a = h.addBot("alpha", {-7.5f, 12.5f});
    auto& b = h.addBot("bravo", {-6.5f, 12.5f});
    auto& c = h.addBot("charlie", {-8.5f, 13.5f});
    REQUIRE(h.pumpUntil(10.0, [&]
    { return a.connected() && b.connected() && c.connected() && a.self().maxHealth > 0; }));
    h.settle(1.5); // the portal gets built once its column loads

    // Alpha and Bravo walk into the portal together; Charlie stays back.
    a.setGoal(kPortal);
    b.setGoal(kPortal);
    REQUIRE(h.pumpUntil(8.0, [&]
    { return a.portalGroup().has_value() && b.portalGroup().has_value(); }));
    CHECK(a.portalGroup()->dungeonId == "crypt");
    REQUIRE(h.pumpUntil(8.0, [&]
    { return a.realm() != 0 && b.realm() != 0; }));
    a.setGoal(std::nullopt);
    b.setGoal(std::nullopt);
    CHECK(a.realm() == b.realm());
    CHECK(a.dungeonId() == "crypt");
    CHECK(sawMessage(a, "Sunken Crypt"));
    const u32 inst = a.realm();
    const DungeonLayout* layout = h.server->layoutOf(inst);
    REQUIRE(layout);
    CHECK(glm::length(glm::vec2(a.position().x - layout->spawn.x, a.position().z - layout->spawn.z)) < 4.0f);
    // They see each other in there; Charlie (overworld) sees neither.
    REQUIRE(h.pumpUntil(5.0, [&]
    { return a.knows(b.entityId()) && b.knows(a.entityId()); }));
    REQUIRE(h.pumpUntil(5.0, [&]
    { return !c.knows(a.entityId()) && !c.knows(b.entityId()); }));
    CHECK_FALSE(a.knows(c.entityId()));

    // Charlie steps into the waiting room and immediately steps back out: his countdown cancels.
    c.setGoal(kPortal);
    REQUIRE(h.pumpUntil(8.0, [&]
    { return c.portalGroup().has_value(); }));
    c.setGoal(glm::vec3{-7.5f, 0.0f, 13.5f});
    REQUIRE(h.pumpUntil(5.0, [&]
    { return !c.portalGroup().has_value(); }));
    CHECK(c.realm() == 0);

    // Charlie steps back in and stays: after the window closes, he gets an instance of his own.
    c.setGoal(kPortal);
    REQUIRE(h.pumpUntil(8.0, [&]
    { return c.realm() != 0; }));
    c.setGoal(std::nullopt);
    CHECK(c.realm() != inst);
    h.settle(1.0);
    CHECK_FALSE(c.knows(a.entityId()));
    CHECK(h.server->realmCount() == 3);

    // Exiting via the entrance room's exit waiting zone: stepping in starts a per-player countdown,
    // stepping out cancels it, and staying inside returns Bravo to the overworld outside the waiting room.
    const WorldZone* entranceExit = nullptr;
    for (const auto& dz : layout->zones)
        if (dz.room == 0 && dz.zone.type == StampZoneType::DungeonExit) entranceExit = &dz.zone;
    REQUIRE(entranceExit);
    const glm::vec3 exitSpot{entranceExit->centre().x, static_cast<float>(entranceExit->min.y) + 0.05f, entranceExit->centre().z};
    h.server->debugTeleport(b.entityId(), exitSpot);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return b.portalGroup().has_value() && b.portalGroup()->exiting(); }));
    // Bravo steps back out to spawn: exit countdown cancels, and Alpha was never affected.
    h.server->debugTeleport(b.entityId(), layout->spawn + glm::vec3(0.0f, 0.05f, 0.0f));
    REQUIRE(h.pumpUntil(3.0, [&]
    { return !b.portalGroup().has_value(); }));
    CHECK(b.realm() == inst);
    CHECK_FALSE(a.portalGroup().has_value());
    // Bravo steps back into the exit waiting room and waits out the countdown.
    h.server->debugTeleport(b.entityId(), exitSpot);
    REQUIRE(h.pumpUntil(5.0, [&]
    { return b.realm() == 0; }));
    CHECK(glm::length(glm::vec2(b.position().x - kPortal.x, b.position().z - kPortal.z)) < 4.0f);

    // Charlie leaves first while Alpha is still inside inst; Charlie's empty instance closes after the linger time.
    c.sendAction(net::ActionKind::LeaveInstance);
    REQUIRE(h.pumpUntil(6.0, [&]
    { return h.server->realmCount() == 2; }));

    // Alpha leaves via the UI button: back in the overworld, outside the waiting room, and inst closes too.
    const u32 req = a.sendAction(net::ActionKind::LeaveInstance);
    REQUIRE(h.pumpUntil(5.0, [&]
    { return a.result(req).has_value() && a.realm() == 0; }));
    CHECK(a.result(req)->ok);
    CHECK(glm::length(glm::vec2(a.position().x - kPortal.x, a.position().z - kPortal.z)) < 4.0f);
    REQUIRE(h.pumpUntil(6.0, [&]
    { return h.server->realmCount() == 1; }));
}

TEST_CASE("Dungeon loopback: the Bone Warden seals the room, calls adds, resets on a wipe and pays out on the kill")
{
    Harness h(27232);
    auto& a = h.addBot("hero", {-7.5f, 12.5f});
    REQUIRE(h.pumpUntil(10.0, [&]
    { return a.connected() && a.self().maxHealth > 0; }));
    int cleared = 0, pulled = 0;
    h.server->events().subscribe(sim::GameEvent::OnDungeonCleared, [&](const script::ScriptTable&)
    {
        ++cleared;
    });
    h.server->events().subscribe(sim::GameEvent::OnBossPulled, [&](const script::ScriptTable&)
    {
        ++pulled;
    });
    h.settle(1.5);
    a.setGoal(kPortal);
    REQUIRE(h.pumpUntil(10.0, [&]
    { return a.realm() != 0; }));
    a.setGoal(std::nullopt);
    const u32 inst = a.realm();
    const DungeonLayout* L = h.server->layoutOf(inst);
    REQUIRE(L);
    const DungeonRoom& bossRoom = L->rooms[static_cast<size_t>(L->bossRoom)];
    // Into the boss room, just inside its door (the Warden waits in the middle).
    const DungeonRoom::Door* entry = nullptr;
    for (const auto& d : bossRoom.doors)
        if (d.used) entry = &d;
    REQUIRE(entry);
    glm::ivec3 inward{0};
    switch (entry->dir)
    {
        case Orientation::North: inward = {0, 0, 1}; break;
        case Orientation::South: inward = {0, 0, -1}; break;
        case Orientation::East: inward = {-1, 0, 0}; break;
        case Orientation::West: inward = {1, 0, 0}; break;
    }
    const glm::vec3 inside = glm::vec3(entry->cell + inward * 3) + glm::vec3(0.5f, 0.05f, 0.5f);
    h.server->debugTeleport(a.entityId(), inside);

    // The Warden spawns, sees the hero and the room seals.
    REQUIRE(h.pumpUntil(15.0, [&]
    { return a.encounter() && a.encounter()->sealed && a.encounter()->phase >= 1; }));
    CHECK(pulled == 1);
    CHECK(a.encounter()->name == "The Bone Warden");
    const net::NetId boss = a.encounter()->boss;
    REQUIRE(boss != 0);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return !a.yells().empty(); }));

    // Below two thirds: phase 2, archers at the pillars.
    sim::Combatant* bc = h.server->combatantOf(boss);
    REQUIRE(bc);
    bc->vitals.health = bc->vitals.maxHealth * 0.6;
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.encounter()->phase == 2; }));
    const u32 archer = ItemDatabase::hashId("skeleton_archer");
    auto archers = [&]
    {
        size_t n = 0;
        for (net::NetId id : a.knownCreatures()) n += a.archetypeOf(id) == archer;
        return n;
    };
    REQUIRE(h.pumpUntil(3.0, [&]
    { return archers() >= 4; }));

    // A wipe: the hero leaves the room (here: is moved out). The encounter resets and the adds go.
    h.server->debugTeleport(a.entityId(), L->spawn + glm::vec3(0.0f, 0.05f, 0.0f));
    REQUIRE(h.pumpUntil(5.0, [&]
    { return !a.encounter()->sealed && a.encounter()->phase == 0; }));
    bc = h.server->combatantOf(boss);
    REQUIRE(bc);
    CHECK(bc->vitals.health == doctest::Approx(bc->vitals.maxHealth));

    // Second attempt: the kill clears the dungeon and everyone in it gets the Warden's rewards.
    h.server->debugTeleport(a.entityId(), inside);
    REQUIRE(h.pumpUntil(10.0, [&]
    { return a.encounter()->sealed; }));
    h.server->debugKill(boss, a.entityId());
    REQUIRE(h.pumpUntil(5.0, [&]
    { return a.encounter()->cleared && !a.encounter()->sealed; }));
    CHECK(cleared == 1);
    REQUIRE(h.pumpUntil(2.0, [&]
    { return sawMessage(a, "cleared!"); }));
    const Inventory* inv = h.server->inventoryOf(a.entityId());
    REQUIRE(inv);
    CHECK(inv->count("warden_core") == 1);

    // Once cleared, the boss room's exit waiting zone is active and returns the hero to the overworld.
    const WorldZone* bossExit = nullptr;
    for (const auto& dz : L->zones)
        if (dz.room == L->bossRoom && dz.zone.type == StampZoneType::DungeonExit && dz.zone.tag == "cleared") bossExit = &dz.zone;
    REQUIRE(bossExit);
    h.server->debugTeleport(a.entityId(), {bossExit->centre().x, static_cast<float>(bossExit->min.y) + 0.05f, bossExit->centre().z});
    REQUIRE(h.pumpUntil(3.0, [&]
    { return a.portalGroup().has_value() && a.portalGroup()->exiting(); }));
    REQUIRE(h.pumpUntil(5.0, [&]
    { return a.realm() == 0; }));
}

TEST_CASE("Creature AI loopback: archers keep their distance and shoot; groups aggro together; out-of-reach targets get leashed")
{
    Harness h(27233, false);
    auto& a = h.addBot("target", {40.5f, 40.5f});
    REQUIRE(h.pumpUntil(10.0, [&]
    { return a.connected() && a.self().maxHealth > 0; }));
    REQUIRE(h.pumpUntil(20.0, [&]
    { return h.server->world().columnReadyAt(a.position().x, a.position().z); }));
    h.settle(0.5);
    const glm::vec3 pa = a.position();

    // An archer 6 m away backs off to its range and shoots.
    const net::NetId archer = h.server->spawnCreature("bandit_archer", pa + glm::vec3(0.0f, 0.5f, -3.0f));
    REQUIRE(archer);
    const u32 arrow = ItemDatabase::hashId("bandit_arrow");
    auto arrowsAtMe = [&]
    {
        size_t n = 0;
        for (const auto& e : a.combatEvents()) n += e.what == arrow && e.target == a.entityId();
        return n;
    };
    REQUIRE(h.pumpUntil(12.0, [&]
    { return arrowsAtMe() >= 2; }));
    const sim::Combatant* ac = h.server->combatantOf(archer);
    REQUIRE(ac);
    CHECK(flat(ac->position, pa) > 4.5f);
    h.server->debugKill(archer, a.entityId());

    // Group aggro: a bandit that sees us brings its friend, who is too far away to see us itself.
    const net::NetId b1 = h.server->spawnCreature("bandit", pa + glm::vec3(10.0f, 0.5f, 0.0f), 0.0f, sim::GameServer::kOverworld, 777);
    const net::NetId b2 = h.server->spawnCreature("bandit", pa + glm::vec3(28.0f, 0.5f, 0.0f), 0.0f, sim::GameServer::kOverworld, 777);
    const net::NetId loner = h.server->spawnCreature("bandit", pa + glm::vec3(0.0f, 0.5f, 28.0f)); // no group
    REQUIRE((b1 && b2 && loner));
    REQUIRE(h.pumpUntil(15.0, [&]
    { return flat(h.server->combatantOf(b2)->position, pa) < 4.0f; }));
    CHECK(flat(h.server->combatantOf(loner)->position, pa) > 20.0f);
    h.server->debugKill(b1, a.entityId());
    h.server->debugKill(b2, a.entityId());
    h.server->debugKill(loner, a.entityId());

    // Leash: the target stands on a 4 m pillar a skeleton can't climb. It gives up and goes home.
    const glm::ivec3 base{static_cast<int>(std::floor(pa.x)), static_cast<int>(std::floor(pa.y)), static_cast<int>(std::floor(pa.z))};
    const auto stone = *h.content->blockRegistry.find("cobblestone");
    for (int y = 0; y < 4; ++y) REQUIRE(h.server->world().setVoxel(base.x, base.y + y, base.z, Voxel::make(stone)));
    h.server->debugTeleport(a.entityId(), glm::vec3(base) + glm::vec3(0.5f, 4.05f, 0.5f));
    h.settle(0.5);
    const glm::vec3 home = pa + glm::vec3(-6.0f, 0.5f, 0.0f);
    const net::NetId sk = h.server->spawnCreature("skeleton", home);
    REQUIRE(sk);
    REQUIRE(h.pumpUntil(6.0, [&]
    { return flat(h.server->combatantOf(sk)->position, pa) < 2.5f; })); // runs to the pillar
    // ~8 s without getting closer: it walks home. While it waits at the pillar it stands still:
    // no hopping at a wall it can't clear, no walking straight into it.
    const float arrivedY = h.server->combatantOf(sk)->position.y;
    float maxRise = 0.0f;
    REQUIRE(h.pumpUntil(18.0, [&]
    {
        const glm::vec3 p = h.server->combatantOf(sk)->position;
        if (flat(p, pa) < 2.5f) maxRise = std::max(maxRise, p.y - arrivedY);
        return flat(p, home) < 1.6f;
    }));
    CHECK(maxRise < 0.3f);
}

TEST_CASE("Dungeon loopback: mobs never spawn or settle above the dungeon roof")
{
    Harness h(27234);
    auto& a = h.addBot("scout", {-7.5f, 12.5f});
    REQUIRE(h.pumpUntil(10.0, [&]
    { return a.connected() && a.self().maxHealth > 0; }));
    h.settle(1.5);
    a.setGoal(kPortal);
    REQUIRE(h.pumpUntil(10.0, [&]
    { return a.realm() != 0; }));
    a.setGoal(std::nullopt);
    const u32 inst = a.realm();
    const DungeonLayout* L = h.server->layoutOf(inst);
    REQUIRE(L);

    for (const auto& room : L->rooms)
    {
        const glm::vec3 center{
            static_cast<float>(room.min.x + room.max.x) * 0.5f,
            static_cast<float>(room.placed.groundY) + 0.05f,
            static_cast<float>(room.min.z + room.max.z) * 0.5f};
        h.server->debugTeleport(a.entityId(), center);
        h.settle(0.8);
        for (const auto& [id, pos] : a.entityPositions())
        {
            if (id == a.entityId()) continue;
            CAPTURE(id);
            CAPTURE(pos.x);
            CAPTURE(pos.y);
            CAPTURE(pos.z);
            CHECK(pos.y < static_cast<float>(kDungeonRockMax));
            CHECK(L->roomAt(pos) >= 0);
        }
    }

    // Spawning a creature directly inside a room's solid wall must not push it onto the roof.
    const glm::vec3 wallPos = glm::vec3(L->rooms[0].min) + glm::vec3(0.5f, static_cast<float>(L->rooms[0].placed.groundY - L->rooms[0].min.y), 0.5f);
    const net::NetId mage = h.server->spawnCreature("bone_mage", wallPos, 0.0f, inst);
    REQUIRE(mage);
    h.settle(0.5);
    const sim::Combatant* mc = h.server->combatantOf(mage);
    REQUIRE(mc);
    CHECK(mc->position.y < static_cast<float>(kDungeonRockMax));
    CHECK(L->roomAt(mc->position) >= 0);
}

TEST_CASE("Trigger zones: fire OnTriggerEnter and OnTriggerExit for players and mobs")
{
    Harness h(27235, false);
    struct Seen
    {
        std::string event, tag, kind, stamp;
        double entity = 0.0;
    };
    std::vector<Seen> seen;
    auto record = [&](const char* name, const script::ScriptTable& e)
    {
        auto str = [&](const char* k) { return std::get<std::string>(e.at(k)); };
        seen.push_back({name, str("tag"), str("kind"), str("stamp"), std::get<double>(e.at("entity"))});
    };
    h.server->events().subscribe(sim::GameEvent::OnTriggerEnter, [&](const script::ScriptTable& e) { record("enter", e); });
    h.server->events().subscribe(sim::GameEvent::OnTriggerExit, [&](const script::ScriptTable& e) { record("exit", e); });

    auto& a = h.addBot("walker", {-20.5f, 12.5f});
    REQUIRE(h.pumpUntil(10.0, [&]
    { return a.connected() && a.self().maxHealth > 0; }));
    h.settle(0.4);
    h.server->setNoAggro(true);

    const glm::vec3 pPos = h.server->combatantOf(a.entityId())->position;
    const glm::ivec3 zMin{floorToInt(pPos.x) + 10, floorToInt(pPos.y) - 2, floorToInt(pPos.z) - 2};
    const glm::ivec3 zMax{zMin.x + 4, zMin.y + 6, zMin.z + 4};
    const WorldZone wz{StampZoneType::Trigger, zMin, zMax, "test_gate"};
    h.server->debugAddTriggerZone(sim::GameServer::kOverworld, wz, "test_stamp");

    // 1. Player enters and stays for several ticks -> exactly one enter event with kind == "player".
    const glm::vec3 inside = wz.centre();
    const glm::vec3 outside = pPos;
    h.server->debugTeleport(a.entityId(), {inside.x, pPos.y + 0.5f, inside.z});
    REQUIRE(h.pumpUntil(2.0, [&]
    { return seen.size() >= 1; }));
    h.settle(0.3);
    REQUIRE(seen.size() == 1);
    CHECK(seen[0].event == "enter");
    CHECK(seen[0].tag == "test_gate");
    CHECK(seen[0].kind == "player");
    CHECK(seen[0].stamp == "test_stamp");
    CHECK(seen[0].entity == static_cast<double>(a.entityId()));

    // 2. Player leaves -> exactly one exit event with kind == "player".
    h.server->debugTeleport(a.entityId(), outside);
    REQUIRE(h.pumpUntil(2.0, [&]
    { return seen.size() >= 2; }));
    REQUIRE(seen.size() == 2);
    CHECK(seen[1].event == "exit");
    CHECK(seen[1].tag == "test_gate");
    CHECK(seen[1].kind == "player");
    CHECK(seen[1].entity == static_cast<double>(a.entityId()));

    // 3. Mob enters -> enter event with kind == "mob"; mob dies inside -> exit event with kind == "mob".
    const net::NetId mob = h.server->spawnCreature("wolf", {inside.x, pPos.y + 0.5f, inside.z}, 0.0f, sim::GameServer::kOverworld);
    REQUIRE(mob);
    REQUIRE(h.pumpUntil(2.0, [&]
    { return seen.size() >= 3; }));
    CHECK(seen[2].event == "enter");
    CHECK(seen[2].tag == "test_gate");
    CHECK(seen[2].kind == "mob");
    CHECK(seen[2].entity == static_cast<double>(mob));

    h.server->debugKill(mob, a.entityId());
    REQUIRE(h.pumpUntil(2.0, [&]
    { return seen.size() >= 4; }));
    CHECK(seen[3].event == "exit");
    CHECK(seen[3].tag == "test_gate");
    CHECK(seen[3].kind == "mob");
    CHECK(seen[3].entity == static_cast<double>(mob));
}
