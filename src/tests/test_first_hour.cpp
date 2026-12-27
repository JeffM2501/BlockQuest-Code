// The first hour (Stage 17 milestone 6; docs/QUESTS.md#first-steps, docs/HINTS.md). The data: the
// First Steps chain runs from the innkeeper to the wolves, adds up to level 4, and every town a new
// character can start in has everyone and everything it needs. Over real ENet, a bot plays all of it
// from creation to level 4 with the actions a player has. Hints: the shipped file and bad ones, one
// at a time, gone for good once followed, dismissed or read.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/game/KeyBinds.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/worldgen/TownPlanner.h"
#include "bq/worldgen/TownStart.h"
#include "bq/worldgen/WorldGenerator.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <thread>

using namespace bq;

namespace
{

vfs::AssetSystem& assets()
{
    static vfs::AssetSystem a;
    static bool init = false;
    if (!init)
    {
        REQUIRE(vfs::initAssetSystem(a, CommandLine{}));
        init = true;
    }
    return a;
}

const GameContent& content()
{
    static std::optional<GameContent> c;
    if (!c)
    {
        std::string err;
        c = loadGameContent(assets().vfs, &err);
        REQUIRE_MESSAGE(c, err);
    }
    return *c;
}

const QuestChain& firstSteps()
{
    const auto& chains = content().quests.chains();
    const auto it = std::find_if(chains.begin(), chains.end(), [](const QuestChain& c)
    { return c.id == "first_steps"; });
    REQUIRE(it != chains.end());
    return *it;
}

// Where an npc stands in a building, as its marker or its merchant's.
std::optional<glm::vec3> postOf(const PlacedStamp& b, const std::string& who)
{
    for (const auto& m : b.markers())
    {
        if (m.type != StampMarkerType::NpcAnchor) continue;
        const VendorDef* v = content().items.vendor(m.tag);
        if (m.tag == who || (v && v->creature == who)) return glm::vec3(m.pos) + glm::vec3(0.5f, 0.0f, 0.5f);
    }
    return std::nullopt;
}

const PlacedStamp* building(const TownPlan& plan, const std::string& id)
{
    for (const auto& p : plan.parts)
        if (p.stamp->meta.id == id) return &p;
    return nullptr;
}

std::optional<glm::vec3> postIn(const TownPlan& plan, const std::string& who)
{
    for (const auto& p : plan.parts)
        if (auto at = postOf(p, who)) return at;
    return std::nullopt;
}

bool hasBlock(const PlacedStamp& b, const char* block, glm::ivec3* where = nullptr)
{
    const auto id = content().blockRegistry.find(block);
    REQUIRE(id);
    for (i32 y = b.baseY(); y < b.baseY() + b.stamp->body.size.y; ++y)
        for (i32 z = b.minZ; z < b.minZ + b.sizeZ; ++z)
            for (i32 x = b.minX; x < b.minX + b.sizeX; ++x)
                if (const Voxel v = b.voxelAt(x, y, z); v.bits != kStampKeepVoxel.bits && v.material() == *id)
                {
                    if (where) *where = {x, y, z};
                    return true;
                }
    return false;
}

struct Harness
{
    JobSystem jobs;
    std::unique_ptr<sim::GameServer> server;
    std::unique_ptr<sim::BotClient> bot;
    Clock::time_point start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;

    explicit Harness(u16 port)
    {
        sim::GameServerConfig cfg;
        cfg.host.port = port;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content().contentHash;
        cfg.host.tickRate = 20;
        cfg.startInTown = true;
        cfg.vfs = &assets().vfs;
        server = std::make_unique<sim::GameServer>(content(), 1337, jobs, cfg);
        REQUIRE(server->start());
        sim::BotConfig b;
        b.port = port;
        b.name = "Newcomer";
        b.contentHash = content().contentHash;
        b.streamRadius = 2;
        b.stationary = true;
        bot = std::make_unique<sim::BotClient>(b);
        REQUIRE(bot->start());
        REQUIRE(pumpUntil(30.0, [&]
        { return bot->connected() && bot->character() && bot->haveInventory() && bot->questLog(); }));
        wait(2.0);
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
    void wait(double seconds)
    {
        pumpUntil(seconds, []
        { return false; });
    }
    net::ActionResult act(net::ActionKind kind, std::vector<i32> ints = {}, std::vector<std::string> strs = {})
    {
        const u32 id = bot->sendAction(kind, std::move(ints), std::move(strs));
        REQUIRE(pumpUntil(5.0, [&]
        { return bot->result(id).has_value(); }));
        wait(0.2);
        return *bot->result(id);
    }
    glm::vec3 me() const { return server->combatantOf(bot->entityId())->position; }
    void go(const glm::vec3& at)
    {
        server->debugTeleport(bot->entityId(), at);
        wait(1.5); // the land there loads
    }
    net::NetId nearest(const std::string& creature, const glm::vec3& at, float within) const
    {
        net::NetId best = 0;
        float bestD = within;
        const u32 kind = ItemDatabase::hashId(creature);
        for (const net::NetId id : server->creatures())
            if (const sim::Combatant* c = server->combatantOf(id); c && c->alive() && bot->archetypeOf(id) == kind)
                if (const float d = glm::length(c->position - at); d < bestD) best = id, bestD = d;
        return best;
    }
    // Walks up to whoever does this job here and talks, through the innkeeper's small talk if there is any.
    void talk(const std::string& npc, const glm::vec3& post)
    {
        CAPTURE(npc);
        go(post + glm::vec3(1.0f, 0.1f, 0.0f));
        REQUIRE(pumpUntil(10.0, [&]
        { return nearest(npc, post, 4.0f) != 0; }));
        const auto r = act(net::ActionKind::Talk, {static_cast<i32>(nearest(npc, post, 4.0f))});
        REQUIRE_MESSAGE(r.ok, r.message);
        if (bot->dialogue() && !bot->dialogue()->choices.empty() && bot->dialogue()->entity == static_cast<net::NetId>(nearest(npc, post, 4.0f)))
        { // the first answer is the one that leads on
            const auto d = *bot->dialogue();
            const auto c = act(net::ActionKind::DialogueChoose, {static_cast<i32>(d.entity), static_cast<i32>(d.choices.front().index)});
            REQUIRE_MESSAGE(c.ok, c.message);
        }
    }
    bool on(const std::string& quest) const
    {
        const auto& a = bot->questLog()->active;
        return std::any_of(a.begin(), a.end(), [&](const auto& q)
        { return q.id == quest; });
    }
    bool did(const std::string& quest) const
    {
        const auto& d = bot->questLog()->done;
        return std::find(d.begin(), d.end(), quest) != d.end();
    }
    void take(const std::string& quest)
    {
        CAPTURE(quest);
        const auto r = act(net::ActionKind::QuestAccept, {}, {quest});
        REQUIRE_MESSAGE(r.ok, r.message);
        REQUIRE(pumpUntil(2.0, [&]
        { return on(quest); }));
    }
    void handIn(const std::string& quest, std::vector<i32> choice = {})
    {
        CAPTURE(quest);
        const auto r = act(net::ActionKind::QuestComplete, std::move(choice), {quest});
        REQUIRE_MESSAGE(r.ok, r.message);
        REQUIRE(pumpUntil(2.0, [&]
        { return did(quest); }));
    }
    int slotOfGear(const std::string& gear) const
    {
        const Inventory* inv = server->inventoryOf(bot->entityId());
        for (int i = 0; i < kInventorySlots; ++i)
            if (const auto* g = std::get_if<GearInstance>(&inv->at(i)); g && g->gear == gear) return i;
        return -1;
    }
    // Strikes it from beside it until `done`.
    bool fight(net::NetId target, double timeout, const std::function<bool()>& done)
    {
        double next = 0.0;
        return pumpUntil(timeout, [&]
        {
            const double now = secondsSince(start);
            const sim::Combatant* t = server->combatantOf(target);
            if (now >= next && t && t->alive())
            {
                next = now + 1.2;
                const glm::vec3 eye = me() + glm::vec3(0.0f, 1.6f, 0.0f), to = t->position + glm::vec3(0.0f, 0.6f, 0.0f) - eye;
                bot->setYaw(std::atan2(to.x, -to.z));
                bot->sendCast("strike", eye, glm::normalize(to), target);
            }
            return done();
        });
    }
};

} // namespace

TEST_CASE("first hour: the chain runs from the innkeeper to the wolves and adds up to level 4")
{
    const auto& c = content();
    const QuestChain& chain = firstSteps();
    REQUIRE(chain.quests.size() == 8);
    u32 xp = 0;
    for (size_t i = 0; i < chain.quests.size(); ++i)
    {
        const QuestDef& q = *c.quests.find(chain.quests[i]);
        CAPTURE(q.id);
        CHECK(q.level == 1); // nothing to wait for
        CHECK(!q.text.empty());
        CHECK(!q.completeText.empty());
        REQUIRE(q.turnIn);
        // Whoever takes one gives the next, so nobody is left wondering where to go.
        if (i + 1 < chain.quests.size()) CHECK(q.turnIn->id == c.quests.find(chain.quests[i + 1])->giver.id);
        CHECK_MESSAGE(c.hints.forQuest(q.id), "each step has its hint");
        xp += q.reward.xp;
        for (const auto& o : q.objectives)
            if (o.kind == ObjectiveKind::Kill) xp += o.count * c.combat.creature(o.target)->xp;
    }
    CHECK(c.quests.find(chain.quests.front())->giver.id == "innkeeper_npc");
    CHECK(c.quests.find(chain.quests.front())->prerequisites.empty());
    u32 need = 0;
    for (int level = 1; level < 4; ++level) need += c.combat.progression().xpToNext[static_cast<size_t>(level - 1)];
    CHECK(xp >= need);
    CHECK(xp < need + c.combat.progression().xpToNext[3]); // and not past it
}

TEST_CASE("first hour: every town one can start in has everyone and everything the chain needs")
{
    const auto& c = content();
    int towns = 0;
    for (const u64 seed : {u64{1337}, u64{1}, u64{3}, u64{42}, u64{12345}})
    {
        const WorldGenerator gen(seed, c.worldgen, c.blockRegistry, c.stamps);
        const auto& planner = gen.placer().towns();
        const auto first = findTownStart(gen, static_cast<float>(c.config.start.reach));
        REQUIRE(first);
        for (i32 rz = -3; rz <= 3; ++rz)
            for (i32 rx = -3; rx <= 3; ++rx)
            {
                const auto site = planner.siteInRegion(rx, rz);
                if (!site || std::find(site->def->districts.begin(), site->def->districts.end(), "wall") == site->def->districts.end()) continue;
                const auto plan = planner.planInRegion(rx, rz);
                if (!plan || !startInTown(*plan)) continue;
                ++towns;
                CAPTURE(seed);
                CAPTURE(site->name);
                for (const auto& id : firstSteps().quests)
                {
                    const QuestDef& q = *c.quests.find(id);
                    CHECK_MESSAGE(postIn(*plan, q.giver.id), q.giver.id);
                    CHECK_MESSAGE(postIn(*plan, q.turnIn->id), q.turnIn->id);
                    for (const auto& o : q.objectives)
                        if (!o.at.empty()) CHECK_MESSAGE((building(*plan, o.at) || postIn(*plan, o.at)), o.at);
                }
                const PlacedStamp* barracks = building(*plan, "barracks");
                REQUIRE(barracks);
                CHECK(postOf(*barracks, "town_guard"));
                int dummies = 0;
                for (const auto& m : barracks->markers())
                    if (m.tag == "training_dummy")
                    { // on the floor, with room round it
                        ++dummies;
                        CHECK(barracks->voxelAt(m.pos.x, m.pos.y - 1, m.pos.z).shape() == VoxelShape::Full);
                        for (i32 dz = -1; dz <= 1; ++dz)
                            for (i32 dx = -1; dx <= 1; ++dx)
                                for (i32 up = 0; up < 2; ++up) CHECK(barracks->voxelAt(m.pos.x + dx, m.pos.y + up, m.pos.z + dz).isEmpty());
                    }
                CHECK(dummies == 2);
                const PlacedStamp* inn = building(*plan, "inn");
                REQUIRE(inn);
                CHECK(hasBlock(*inn, "campfire"));
            }
    }
    MESSAGE(towns, " towns looked at");
    CHECK(towns >= 5);
}

TEST_CASE("first hour over the network: a new character plays the chain to level 4")
{
    Harness h(27391);
    const auto& c = content();
    const auto start = findTownStart(h.server->generator(), static_cast<float>(c.config.start.reach));
    REQUIRE(start);
    const i32 kx = floorToInt(start->keeper.x), kz = floorToInt(start->keeper.z);
    const auto plans = h.server->generator().placer().towns().plansTouching(kx, kz, kx, kz);
    REQUIRE(plans.size() == 1);
    const TownPlan& town = *plans.front();
    REQUIRE(h.act(net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
    CHECK(h.bot->character()->level == 1);

    // It looks at the innkeeper, also once its own client says which way it faces.
    const glm::vec3 to = start->keeper - h.me();
    const float yaw = h.server->combatantOf(h.bot->entityId())->yaw;
    CHECK(glm::length(glm::vec2(std::sin(yaw), -std::cos(yaw)) - glm::normalize(glm::vec2(to.x, to.z))) < 0.05f);

    const PlacedStamp& barracks = *building(town, "barracks");
    const glm::vec3 guard = *postOf(barracks, "town_guard"), carpenter = *postIn(town, "carpenter_npc"), priest = *postIn(town, "priest_npc");

    h.talk("innkeeper_npc", start->keeper);
    h.take("a_stranger_in_town");
    h.talk("town_guard", guard);
    h.handIn("a_stranger_in_town", {0}); // the sword
    CHECK(h.slotOfGear("sword") >= 0);

    h.talk("town_guard", guard);
    h.take("something_in_your_hands");
    CHECK_FALSE(h.act(net::ActionKind::QuestComplete, {}, {"something_in_your_hands"}).ok);
    REQUIRE(h.act(net::ActionKind::Equip, {h.slotOfGear("sword")}).ok);
    h.talk("town_guard", guard);
    h.handIn("something_in_your_hands");
    REQUIRE(h.act(net::ActionKind::Equip, {h.slotOfGear("boots")}).ok);

    h.talk("town_guard", guard);
    h.take("straw_men");
    const net::NetId dummy = h.nearest("training_dummy", guard, 20.0f);
    REQUIRE(dummy);
    h.go(h.server->combatantOf(dummy)->position + glm::vec3(0.0f, 0.1f, 1.1f));
    const auto progress = [&](const char* quest) -> int
    {
        for (const auto& a : h.bot->questLog()->active)
            if (a.id == quest) return a.progress.front();
        return -1;
    };
    const bool hit = h.fight(dummy, 30.0, [&]
    { return progress("straw_men") == 6; });
    if (!hit)
        for (const auto& e : h.bot->castEvents()) MESSAGE("cast phase ", static_cast<int>(e.phase), " ", e.reason);
    REQUIRE_MESSAGE(hit, "hits counted: ", progress("straw_men"), ", me ", h.me().x, " ", h.me().y, " ", h.me().z, ", dummy ", h.server->combatantOf(dummy)->position.x, " ",
        h.server->combatantOf(dummy)->position.y, " ", h.server->combatantOf(dummy)->position.z);
    CHECK(h.server->combatantOf(dummy)->alive());
    h.talk("town_guard", guard);
    h.handIn("straw_men");
    CHECK(h.slotOfGear("axe") >= 0);

    // Wood: from the nearest trees outside the town, as it grows.
    h.talk("town_guard", guard);
    h.take("wood_for_the_carpenter");
    std::vector<glm::ivec3> logs;
    const auto& gen = h.server->generator();
    const auto isLog = [&](Voxel v)
    {
        const BlockDef* b = v.isEmpty() ? nullptr : &c.blockRegistry.def(v.material());
        return b && b->gather && !b->gather->drops.empty() && b->gather->drops.front().item.ends_with("_log");
    };
    for (i32 ring = 0; ring <= 12 && logs.size() < 3; ++ring)
        for (i32 dz = -ring; dz <= ring && logs.size() < 3; ++dz)
            for (i32 dx = -ring; dx <= ring && logs.size() < 3; ++dx)
            {
                if (std::max(std::abs(dx), std::abs(dz)) != ring) continue;
                const i32 cx = floorDiv(town.site.maxX(), kChunkSize) + 1 + dx, cz = floorDiv(town.site.centerZ, kChunkSize) + dz;
                const auto column = gen.generateColumn({cx, cz});
                for (i32 z = 0; z < kChunkSize; ++z)
                    for (i32 x = 0; x < kChunkSize; ++x)
                    {
                        const i32 wx = cx * kChunkSize + x, wz = cz * kChunkSize + z;
                        const i32 y = floorToInt(gen.surfaceHeight(wx, wz)) + 1 - kWorldMinY;
                        for (i32 up = y - 1; up <= y + 1 && logs.size() < 3; ++up)
                            if (isLog(column[static_cast<size_t>(up / kChunkSize)].get(x, up % kChunkSize, z)))
                            {
                                logs.push_back({wx, up + kWorldMinY, wz});
                                break;
                            }
                    }
            }
    REQUIRE(logs.size() == 3);
    MESSAGE("wood ", glm::length(glm::vec2(logs[0].x - town.site.centerX, logs[0].z - town.site.centerZ)), " m from the middle of a town of radius ", town.site.radius);
    REQUIRE(h.act(net::ActionKind::Equip, {h.slotOfGear("axe")}).ok);
    for (const auto& l : logs)
    {
        if (progress("wood_for_the_carpenter") == 3) break; // a tree gives an extra log now and then
        h.go(glm::vec3(l) + glm::vec3(1.5f, 1.0f, 0.5f));
        const int before = progress("wood_for_the_carpenter");
        const auto r = h.act(net::ActionKind::GatherStart, {l.x, l.y, l.z});
        REQUIRE_MESSAGE(r.ok, r.message);
        const bool cut = h.pumpUntil(8.0, [&]
        { return progress("wood_for_the_carpenter") > before; });
        REQUIRE_MESSAGE(cut, "had ", before, "; at ", h.me().x, " ", h.me().y, " ", h.me().z, ", log ", l.x, " ", l.y, " ", l.z, "; ", h.bot->messages().empty() ? std::string() : h.bot->messages().back(), "; health ",
            h.server->combatantOf(h.bot->entityId())->vitals.health, "; ", h.bot->lastGather() ? h.bot->lastGather()->message : "no gather ended");
    }
    CHECK(progress("wood_for_the_carpenter") == 3);
    h.talk("carpenter_npc", carpenter);
    h.handIn("wood_for_the_carpenter");

    h.talk("carpenter_npc", carpenter);
    h.take("first_cut");
    const bool oak = h.server->inventoryOf(h.bot->entityId())->count("oak_log") > 0;
    const auto planks = h.act(net::ActionKind::Refine, {}, {oak ? "oak_planks" : "pine_planks"});
    REQUIRE_MESSAGE(planks.ok, planks.message);
    h.talk("carpenter_npc", carpenter);
    h.handIn("first_cut");

    h.talk("carpenter_npc", carpenter);
    h.take("something_hot");
    CHECK_FALSE(h.act(net::ActionKind::Refine, {}, {"cook_meat"}).ok); // no fire here
    glm::ivec3 fire{};
    REQUIRE(hasBlock(*building(town, "inn"), "campfire", &fire));
    const auto hearth = std::min_element(start->spots.begin(), start->spots.end(), [&](const glm::vec3& a, const glm::vec3& b)
    { return glm::length(a - glm::vec3(fire)) < glm::length(b - glm::vec3(fire)); });
    h.go(*hearth);
    const auto cooked = h.act(net::ActionKind::Refine, {}, {"cook_meat"});
    REQUIRE_MESSAGE(cooked.ok, cooked.message);
    h.talk("innkeeper_npc", start->keeper);
    h.handIn("something_hot");

    h.talk("innkeeper_npc", start->keeper);
    h.take("a_place_to_come_back_to");
    REQUIRE(h.act(net::ActionKind::Bind, {static_cast<i32>(h.nearest("innkeeper_npc", start->keeper, 4.0f))}).ok);
    CHECK(progress("a_place_to_come_back_to") == 0); // an innkeeper binds too, but it's the temple they want
    h.talk("priest_npc", priest);
    REQUIRE(h.act(net::ActionKind::Bind, {static_cast<i32>(h.nearest("priest_npc", priest, 4.0f))}).ok);
    CHECK(progress("a_place_to_come_back_to") == 1);
    h.talk("priest_npc", priest);
    h.handIn("a_place_to_come_back_to");

    // Two wolves, with the sword again. (They are put in its way: finding them is chance.)
    h.talk("priest_npc", priest);
    h.take("beyond_the_gate");
    REQUIRE(h.act(net::ActionKind::Equip, {h.slotOfGear("sword")}).ok);
    const glm::ivec3 wild = logs.front();
    h.go(glm::vec3(wild) + glm::vec3(1.5f, 1.0f, 0.5f));
    for (int n = 1; n <= 2; ++n)
    {
        const net::NetId wolf = h.server->spawnCreature("wolf", h.me() + glm::vec3(1.5f, 0.2f, 0.0f));
        REQUIRE(wolf);
        const bool won = h.fight(wolf, 60.0, [&]
        { return progress("beyond_the_gate") >= n; });
        REQUIRE_MESSAGE(won, "health left: ", h.server->combatantOf(h.bot->entityId())->vitals.health);
    }
    CHECK(h.server->combatantOf(h.bot->entityId())->alive()); // on its own, in what the chain gave it
    h.talk("town_guard", guard);
    h.handIn("beyond_the_gate");
    REQUIRE(h.pumpUntil(2.0, [&]
    { return h.bot->character()->level >= 4; }));
    CHECK(h.bot->character()->level == 4);
    CHECK(h.server->goldOf(h.bot->entityId()) >= 40);

    // And on to the quests that were there already.
    h.talk("town_guard", guard);
    h.take("wolves_at_the_gate");
}

TEST_CASE("hints: the shipped ones load, and bad ones are refused")
{
    const auto& c = content();
    CHECK(c.hints.hints().size() >= 10);
    for (const auto& h : c.hints.hints())
    {
        CAPTURE(h.id);
        CHECK(expandKeys(h.text, KeyBinds()).find("{key:") == std::string::npos);
    }
    const auto refused = [&](const std::string& body, const char* why)
    {
        HintDatabase db;
        std::vector<std::string> errors;
        db.parse(body, "t.json", errors);
        db.validate(c.quests, errors);
        CHECK_MESSAGE(!errors.empty(), body);
        if (!errors.empty()) CHECK_MESSAGE(errors.front().find(why) != std::string::npos, errors.front());
    };
    refused("[]", "expected");
    refused(R"({"hints":[{"text":"x","on":"died"}]})", "needs an id");
    refused(R"({"hints":[{"id":"a","on":"died"}]})", "text must be");
    refused(R"({"hints":[{"id":"a","text":"x"}]})", "one of");
    refused(R"({"hints":[{"id":"a","text":"x","on":"died","quest":"straw_men"}]})", "one of");
    refused(R"({"hints":[{"id":"a","text":"x","on":"full_moon"}]})", "unknown \"on\"");
    refused(R"({"hints":[{"id":"a","text":"x","quest":"no_such"}]})", "unknown quest");
    refused(R"({"hints":[{"id":"a","text":"{key:sing}","on":"died"}]})", "no key action");
    refused(R"({"hints":[{"id":"a","text":"x","on":"died","seconds":1}]})", "seconds");
    refused(R"({"hints":[{"id":"a","text":"x","on":"died"},{"id":"a","text":"y","on":"died"}]})", "twice");
    refused(R"({"hints":[{"id":7,"text":"x","on":"died"}]})", "type");
}

TEST_CASE("hints: one at a time, and gone for good once followed, dismissed or read")
{
    const auto& c = content();
    HintDatabase db;
    std::vector<std::string> errors;
    db.parse(R"({"hints":[{"id":"hello","text":"a","on":"start"},{"id":"hit","text":"b","quest":"straw_men"},{"id":"wood","text":"c","quest":"wood_for_the_carpenter"},
        {"id":"dead","text":"d","on":"died","seconds":10},{"id":"full","text":"e","on":"bag_full"}]})",
        "t.json", errors);
    REQUIRE(errors.empty());
    HintTracker t(&db);
    QuestLog log;
    Inventory bag;
    const auto shown = [&](double now) -> std::string
    {
        const HintDef* h = t.update(now, log, c.quests, &bag);
        return h ? h->id : "";
    };
    CHECK(shown(0) == "hello");
    CHECK(shown(1000) == "hello"); // as long as it takes
    CHECK_FALSE(t.changed());
    log.accept(*c.quests.find("straw_men"));
    CHECK(shown(1001) == "hit");
    CHECK(t.changed());
    CHECK_FALSE(t.changed());

    // What happens goes over it for a while, one after another, and it comes back.
    t.happened(HintOn::Died);
    t.happened(HintOn::Died);
    t.happened(HintOn::BagFull);
    CHECK(shown(1002) == "dead");
    CHECK(shown(1011) == "dead");
    CHECK(shown(1012) == "full");
    t.dismiss();
    CHECK(shown(1013) == "hit");
    t.happened(HintOn::Died); // read before
    CHECK(shown(1014) == "hit");

    // Followed: the step is done, though it isn't handed in yet.
    log.active.front().progress = {6};
    CHECK(shown(1015).empty());
    CHECK(t.seen() == std::set<std::string>{"hello", "dead", "full", "hit"});

    // Leaving the world is not following it; dismissing is for good, also after a restart.
    log.active.clear();
    log.accept(*c.quests.find("wood_for_the_carpenter"));
    CHECK(shown(1016) == "wood");
    t.leave();
    CHECK_FALSE(t.seen().contains("wood"));
    CHECK(shown(1017) == "wood");
    t.dismiss();
    CHECK(shown(1018).empty());
    HintTracker later(&db);
    later.setSeen(t.seen());
    CHECK(later.update(0, log, c.quests, &bag) == nullptr);
    later.setSeen({}); // Hints switched off and on
    CHECK(later.update(0, log, c.quests, &bag) != nullptr);
}
