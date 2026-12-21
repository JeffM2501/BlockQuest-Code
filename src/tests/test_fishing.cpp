// Stage 15 milestone 10: fishing (docs/SKILLS.md#fishing): the skill, the rod, the catch tables and
// the fish dishes load and are checked; protocol v27 carries the line; and over real ENet a player
// with a rod casts at water, hooks a bite and reels it in for Fishing XP. Too soon scares it off, a
// missed bite gets away, pulling too hard snaps the line, and moving brings the line in.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/net/ItemMessages.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

struct FishHarness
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

    explicit FishHarness(u16 p)
        : port(p)
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        content = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(content, err);
        FishingConfig fast = content->fishing.config(); // bites in under a second, a 1 s reel
        fast.biteMin = 0.6;
        fast.biteMax = 0.8;
        fast.pullSeconds = 1.0;
        fast.reelTimeout = 6.0;
        content->fishing.setConfig(fast);
        sim::GameServerConfig cfg;
        cfg.host.port = port;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content->contentHash;
        cfg.host.tickRate = 20;
        cfg.allowDebugSpawn = true;
        cfg.devCommands = true;
        cfg.noAggro = true;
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
    net::ActionResult act(sim::BotClient& b, net::ActionKind kind, std::vector<i32> ints = {}, std::vector<std::string> strs = {})
    {
        const u32 id = b.sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(pumpUntil(5.0, [&]
        { return b.result(id).has_value(); }));
        return *b.result(id);
    }
};

bool heard(const sim::BotClient& b, std::string_view text)
{
    return std::any_of(b.messages().begin(), b.messages().end(), [&](const std::string& m)
    { return m.find(text) != std::string::npos; });
}

} // namespace

TEST_CASE("fishing: the skill, the rod, a table for every biome, fish dishes with buffs; v27 carries the line")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    const auto c = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(c, err);
    REQUIRE(c->skills.find("fishing"));
    CHECK(c->skills.find("fishing")->kind == "gathering");
    const GearDef* rod = c->items.gear("fishing_rod");
    REQUIRE(rod);
    CHECK(rod->tool == "rod");
    CHECK(rod->slot == EquipSlot::Weapon);

    // Every biome has water to fish, shallow and deep, with something a beginner can catch.
    const FishingDatabase& fish = c->fishing;
    for (const BiomeDef& b : c->worldgen.biomes)
        for (int depth : {1, 2, 3, 10})
        {
            const FishTable* t = fish.table(b.name, depth);
            REQUIRE_MESSAGE(t, b.name << " depth " << depth);
            CHECK(std::any_of(t->catches.begin(), t->catches.end(), [](const FishCatch& f)
            { return f.skill == 1 && !f.item.empty(); }));
            CHECK(std::any_of(t->catches.begin(), t->catches.end(), [](const FishCatch& f)
            { return f.rumor; })); // a message in a bottle
        }
    // Rare finds: a seal at Fishing 25 in the deep lakes and cold waters.
    const FishTable* deep = fish.table("plains", 5);
    REQUIRE(deep);
    CHECK(deep->id == "deep_lakes");
    CHECK(std::any_of(deep->catches.begin(), deep->catches.end(), [](const FishCatch& f)
    { return f.item.ends_with("_seal") && f.skill == 25 && f.rare; }));

    // Fish cook into dishes whose buffs last the meal.
    int dishes = 0;
    for (const RecipeDef& r : c->items.recipes())
    {
        if (r.skill != "cooking") continue;
        const bool fishy = std::any_of(r.inputs.begin(), r.inputs.end(), [&](const ItemAmount& in)
        {
            const StackItemDef* d = c->items.item(in.item);
            return d && std::find(d->tags.begin(), d->tags.end(), "fish") != d->tags.end();
        });
        if (!fishy) continue;
        ++dishes;
        CHECK(r.station == "campfire");
        const StackItemDef* out = c->items.item(r.outputs.at(0).item);
        REQUIRE(out);
        REQUIRE(out->consumable);
        REQUIRE_FALSE(out->consumable->applyStatus.empty());
        const StatusDef* s = c->combat.status(out->consumable->applyStatus[0]);
        REQUIRE(s);
        CHECK_FALSE(s->harmful);
    }
    CHECK(dishes >= 8);

    // Bad tables are refused.
    FishingDatabase bad;
    CHECK_FALSE(bad.parse(R"({"tables":[{"id":"t","biomes":["plains"],"catches":[{"item":"pike","skill":10}]}]})", "t.json", &err));
    CHECK(err.find("level 1") != std::string::npos);
    CHECK_FALSE(bad.parse(R"({"tables":[{"id":"t","biomes":["plains"],"catches":[{"item":"pike","strength":9}]}]})", "t.json", &err));
    CHECK_FALSE(bad.parse(R"({"config":{"bite_min":9,"bite_max":2}})", "t.json", &err));

    net::FishingState s;
    s.phase = net::FishPhase::Reeling;
    s.bobber = {1.5f, 20.875f, -3.5f};
    s.tension = 0.4f;
    s.progress = 0.7f;
    s.timeLeft = 5.0f;
    s.pulling = true;
    const auto d = net::decodeFishingState(net::encode(s));
    REQUIRE(d);
    CHECK(*d == s);
    CHECK(net::kProtocolVersion >= 27);
}

TEST_CASE("fishing: cast with a rod, hook the bite, reel it in for Fishing XP; too soon, too late, too hard, and moving")
{
    FishHarness h(27370);
    auto& a = h.addBot("Angler", {30.5f, 2.5f});
    REQUIRE(h.pumpUntil(15.0, [&]
    { return a.connected() && a.self().maxHealth > 0 && a.haveSkills(); }));
    const glm::vec3 feet = h.server->combatantOf(a.entityId())->position;
    const i32 ground = static_cast<i32>(std::floor(feet.y));
    // A pond 3 m ahead: water on stone.
    const auto& reg = h.content->blockRegistry;
    const glm::ivec3 pond{33, ground, 2};
    REQUIRE(h.pumpUntil(10.0, [&] // the columns load as the bot streams them
    { return h.server->debugSetVoxel(sim::GameServer::kOverworld, pond + glm::ivec3(1, 0, 1), Voxel::make(*h.content->blockRegistry.find("water"))); }));
    for (int dx = -1; dx <= 1; ++dx)
        for (int dz = -1; dz <= 1; ++dz)
        {
            h.server->debugSetVoxel(sim::GameServer::kOverworld, pond + glm::ivec3(dx, -1, dz), Voxel::make(*reg.find("stone"))); // false if already stone
            h.server->debugSetVoxel(sim::GameServer::kOverworld, pond + glm::ivec3(dx, 0, dz), Voxel::make(*reg.find("water")));
            h.server->debugSetVoxel(sim::GameServer::kOverworld, pond + glm::ivec3(dx, 1, dz), Voxel{});
        }
    h.pumpUntil(0.3, []
    { return false; });
    REQUIRE(reg.liquid(h.server->world().voxelAt(pond.x, pond.y, pond.z)));

    // No rod, no fishing.
    auto r = h.act(a, net::ActionKind::FishCast, {pond.x, pond.y, pond.z});
    CHECK_FALSE(r.ok);
    CHECK(r.message.find("rod") != std::string::npos);
    {
        GearInstance rod;
        rod.uid = 901;
        rod.gear = "fishing_rod";
        rod.parts = {{"pole", "fishing_pole", "oak"}, {"line", "bowstring", "linen"}};
        h.server->inventoryOf(a.entityId())->set(35, rod);
        h.pumpUntil(0.2, []
        { return false; });
        REQUIRE(h.act(a, net::ActionKind::Equip, {35}).ok);
    }
    // Only at water, and within reach.
    r = h.act(a, net::ActionKind::FishCast, {pond.x, pond.y - 1, pond.z});
    CHECK_FALSE(r.ok);
    CHECK(r.message.find("water") != std::string::npos);

    auto cast = [&]
    {
        const auto c = h.act(a, net::ActionKind::FishCast, {pond.x, pond.y, pond.z});
        REQUIRE_MESSAGE(c.ok, c.message);
        CHECK(h.server->fishingPhaseOf(a.entityId()) == net::FishPhase::Waiting);
    };
    auto waitBite = [&]
    {
        REQUIRE(h.pumpUntil(3.0, [&]
        { return h.server->fishingPhaseOf(a.entityId()) == net::FishPhase::Bite; }));
    };

    // Too soon scares it off.
    cast();
    r = h.act(a, net::ActionKind::FishHook);
    CHECK_FALSE(r.ok);
    CHECK(h.server->fishingPhaseOf(a.entityId()) == net::FishPhase::None);
    CHECK(heard(a, "scared it off"));

    // A missed bite gets away.
    cast();
    waitBite();
    REQUIRE(h.pumpUntil(3.0, [&]
    { return h.server->fishingPhaseOf(a.entityId()) == net::FishPhase::None; }));
    REQUIRE(h.pumpUntil(1.0, [&]
    { return heard(a, "got away"); }));

    // Hooked and reeled: something lands and Fishing goes up.
    const u64 xpBefore = a.skills().xp("fishing");
    cast();
    waitBite();
    r = h.act(a, net::ActionKind::FishHook);
    REQUIRE_MESSAGE(r.ok, r.message);
    CHECK(h.server->fishingPhaseOf(a.entityId()) == net::FishPhase::Reeling);
    REQUIRE(h.act(a, net::ActionKind::FishReel, {1}).ok);
    REQUIRE(h.pumpUntil(4.0, [&]
    { return h.server->fishingPhaseOf(a.entityId()) != net::FishPhase::Reeling; }));
    // The weakest catch pulls at 0.4: holding for 1 s strains the line 0.18, nowhere near snapping.
    REQUIRE(h.pumpUntil(2.0, [&]
    { return heard(a, "You caught") || heard(a, "bottle"); }));
    REQUIRE(h.pumpUntil(2.0, [&]
    { return a.skills().xp("fishing") > xpBefore; }));

    // Pulling too hard snaps the line.
    FishingConfig harsh = h.content->fishing.config();
    harsh.strainRate = 6.0;
    h.content->fishing.setConfig(harsh);
    cast();
    waitBite();
    REQUIRE(h.act(a, net::ActionKind::FishHook).ok);
    REQUIRE(h.act(a, net::ActionKind::FishReel, {1}).ok);
    REQUIRE(h.pumpUntil(3.0, [&]
    { return h.server->fishingPhaseOf(a.entityId()) == net::FishPhase::None; }));
    REQUIRE(h.pumpUntil(1.0, [&]
    { return heard(a, "snapped"); }));

    // Moving brings the line in; FishStop does too.
    cast();
    h.server->debugTeleport(a.entityId(), feet + glm::vec3(-3.0f, 0.0f, 0.0f));
    REQUIRE(h.pumpUntil(2.0, [&]
    { return h.server->fishingPhaseOf(a.entityId()) == net::FishPhase::None; }));
    h.server->debugTeleport(a.entityId(), feet);
    h.pumpUntil(0.3, []
    { return false; });
    cast();
    CHECK(h.act(a, net::ActionKind::FishStop).ok);
    CHECK(h.server->fishingPhaseOf(a.entityId()) == net::FishPhase::None);
}
