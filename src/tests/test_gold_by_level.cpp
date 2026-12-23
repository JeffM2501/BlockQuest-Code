// Stage 16 milestone 12: how much gold a character has made by each level, against the mount prices
// (docs/ITEMS_AND_CRAFTING.md#mounts). A bot takes any quest open to its level, kills a few wild
// creatures of its level on the way to the next (or none), loots it all, and sells the lot to whoever pays
// best. It buys nothing. Dungeons, bounties, rares, gathering and crafting aren't counted: they come on top.
#include "BalanceSim.h"

#include "bq/quest/Quests.h"
#include "bq/script/ScriptHost.h"

#include <sol/sol.hpp>

#include <format>
#include <random>

using namespace bq;
using namespace bq::balance;

namespace
{

struct Purse
{
    u64 quests = 0, loot = 0, sales = 0;
    int questsDone = 0, kills = 0;
    u64 coins() const { return quests + loot; }
    u64 all() const { return coins() + sales; }
};

struct Leveller
{
    Sim& sim;
    sim::BotClient& bot;
    std::mt19937 rng;
    Purse purse;
    int wildKills = 0; // between quests
    std::set<std::string> done;
    std::map<std::string, net::NetId> vendors;
    net::NetId me = 0;

    Leveller(Sim& s, sim::BotClient& b, u32 seed) : sim(s), bot(b), rng(seed), me(b.entityId()) {}

    const GameContent& content() const { return *sim.content; }
    int level() const { return bot.character()->level; }
    u64 gold() const { return sim.server->goldOf(me); }
    glm::vec3 position() const { return sim.server->combatantOf(me)->position; }
    void lua(const std::string& code)
    {
        const auto err = sim.server->scripts()->runString(code, "gold");
        REQUIRE_MESSAGE(!err, code << ": " << err.value_or(""));
    }

    void sellAll()
    {
        const u64 before = gold();
        const Inventory& inv = *sim.server->inventoryOf(me);
        for (int slot = 0; slot < kInventorySlots; ++slot)
        {
            if (!Inventory::isBag(slot) || std::holds_alternative<std::monostate>(inv.at(slot))) continue;
            double rate = 0.0;
            const VendorDef* best = bestMerchantFor(content().items, inv.at(slot), &rate);
            if (!best || sellPriceEach(content().items, inv.at(slot), rate) == 0) continue;
            net::NetId& npc = vendors[best->id];
            if (!npc)
            {
                npc = sim.server->debugSpawnVendor(best->id, {position().x + 1.5f, position().z + 1.5f});
                REQUIRE(npc);
            }
            sim.act(bot, net::ActionKind::VendorSell, {static_cast<i32>(npc), slot, 0});
        }
        purse.sales += gold() - before;
    }

    void kill(const std::string& creature)
    {
        int free = 0;
        for (int slot = 0; slot < kInventorySlots; ++slot)
            free += Inventory::isBag(slot) && std::holds_alternative<std::monostate>(sim.server->inventoryOf(me)->at(slot));
        if (free < 6) sellAll();
        const u64 before = gold();
        const net::NetId mob = sim.server->spawnCreature(creature, position() + glm::vec3(1.5f, 0.2f, 0.0f));
        REQUIRE_MESSAGE(mob, creature);
        sim.step(false);
        sim.server->debugKill(mob, me);
        sim.step(false);
        if (sim.act(bot, net::ActionKind::LootCreature, {static_cast<i32>(mob), 0}).ok) sim.act(bot, net::ActionKind::LootAll, {});
        purse.loot += gold() - before;
        ++purse.kills;
    }

    const QuestDef* nextQuest()
    {
        std::vector<const QuestDef*> open;
        for (const auto& q : content().quests.quests())
            if (!done.contains(q.id) && !q.repeatable && q.level <= level() && q.source.find("playtest") == std::string::npos &&
                std::all_of(q.prerequisites.begin(), q.prerequisites.end(), [&](const std::string& r)
            { return done.contains(r); }))
                open.push_back(&q);
        return open.empty() ? nullptr : open[rng() % open.size()];
    }

    void quest(const QuestDef& q)
    {
        done.insert(q.id);
        lua(std::format("bq.quests.give({}, '{}')", me, q.id));
        std::string mob; // what drops the things to collect: what the quest has killed
        for (const auto& o : q.objectives)
            if (o.kind == ObjectiveKind::Kill)
            {
                mob = o.target;
                for (u32 i = 0; i < o.count; ++i) kill(o.target);
            }
        Inventory& inv = *sim.server->inventoryOf(me);
        for (const auto& o : q.objectives)
            if (o.kind == ObjectiveKind::Collect)
            {
                for (int i = 0; !mob.empty() && inv.count(o.target) < o.count && i < 30; ++i) kill(mob);
                inv.take(o.target, "", std::min(o.count, inv.count(o.target))); // handed over
            }
        const u64 before = gold();
        lua(std::format("bq.quests.complete({}, '{}')", me, q.id));
        sim.step(false);
        purse.quests += gold() - before;
        ++purse.questsDone;
    }

    // Something from the wild a level or two around the character's.
    void hunt()
    {
        std::set<std::string> here;
        int nearest = 99;
        for (const auto& b : content().worldgen.biomes)
            for (const auto* mobs : {&b.surfaceMobs, &b.caveMobs})
                for (const auto& m : *mobs)
                    if (const CreatureDef* c = content().combat.creature(m.creature); c && c->xp > 0 && !c->boss)
                    {
                        const int off = std::max(0, std::abs(c->level - level()) - 1);
                        if (off < nearest) here.clear(), nearest = off;
                        if (off == nearest) here.insert(c->id);
                    }
        REQUIRE_FALSE(here.empty());
        kill(*std::next(here.begin(), static_cast<std::ptrdiff_t>(rng() % here.size())));
    }

    void levelTo(int target)
    {
        for (int guard = 0; level() < target && guard < 5000; ++guard)
        {
            for (int i = 0; i < wildKills && level() < target; ++i) hunt();
            if (level() >= target) break;
            if (const QuestDef* q = nextQuest()) quest(*q);
            else hunt();
        }
        REQUIRE(level() >= target);
        sellAll();
    }
};

struct Start
{
    Sim sim;
    Leveller who;
    Start(u16 port, u32 seed) : sim(port, 1, [](sim::GameServerConfig& cfg)
    { cfg.noAggro = true; }),
                                who(sim, sim.addBot("Earner", {0.5f, 0.5f}), seed)
    {
        REQUIRE(sim.run(30.0, [&]
        { return who.bot.connected() && who.bot.character() && who.bot.haveInventory() && who.bot.self().maxHealth > 0; }));
        who.me = who.bot.entityId();
        REQUIRE(sim.act(who.bot, net::ActionKind::ChooseClass, {}, {"fighter"}).ok);
        sim.run(1.0, []
        { return false; });
    }
};

} // namespace

TEST_CASE("Gold by level: quests, loot and sales add up to what the character has (Stage 16 milestone 12, ENet)")
{
    Start s(27387, 1);
    const u64 before = s.who.gold();
    s.who.levelTo(4);
    CHECK(s.who.purse.questsDone > 0);
    CHECK(s.who.purse.kills > 0);
    CHECK(s.who.purse.quests > 0);
    CHECK(s.who.purse.sales > 0);
    CHECK(s.who.gold() - before == s.who.purse.all());
}

TEST_CASE("Gold by level: at 10, 20 and 30 against the mounts (Stage 16 milestone 12, ENet; run with --no-skip)" * doctest::skip())
{
    for (const int wild : {0, 5}) // quests only while there are any; and five kills on the way to each
        for (const u32 seed : {1u, 2u, 3u})
        {
            Start s(27387, seed);
            s.who.wildKills = wild;
            const VendorDef* stable = s.sim.content->items.vendor("stablemaster");
            REQUIRE(stable);
            const u64 horse = stable->sells[0].price, both = horse + stable->sells[1].price;
            std::string line = std::format("{} kills between quests, seed {}:", wild, seed);
            int horseAt = 0, bothAt = 0;
            for (int level = 2; level <= 30; ++level)
            {
                s.who.levelTo(level);
                const Purse& p = s.who.purse;
                if (!horseAt && p.all() >= horse) horseAt = level;
                if (!bothAt && p.all() >= both) bothAt = level;
                if (level % 10 == 0)
                    line += std::format(" level {}: {} gold (quests {}, coins {}, sales {}; {} quests, {} kills);", level, p.all(), p.quests, p.loot, p.sales, p.questsDone, p.kills);
            }
            MESSAGE(line << " could pay for the riding horse (" << horse << ") at " << horseAt << ", and the warhorse too (" << both << ") at " << bothAt);
        }
}
