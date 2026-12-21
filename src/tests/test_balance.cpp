// Stage 14 milestone 12, balance (docs/CLASSES_AND_ABILITIES.md#balance): every specialisation
// against a training dummy at levels 10, 20 and 30, over real ENet with the clock run faster than
// real time. A bot learns its talents, holds the weapon its kit wants, and casts what it knows that
// deals damage (then, for healers, what heals, on itself kept at 30% health). The test reports
// damage, healing and threat a second, and fails on a specialisation far outside the others.
//
// The full sweep (19 specialisations x 3 levels, about two minutes) is skipped in the normal run:
//   Tests.exe -tc="Balance: every*" --no-skip
// It writes cache/logs/balance_stage14.md. The quick test below runs one specialisation always.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/items/Crafting.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include "BalanceSim.h"
#include "ServerTestUtil.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <thread>

using namespace bq;
using namespace bq::balance;

namespace
{

struct Row
{
    SpecPath path;
    int level = 0;
    Measure damage, healing;
};

// Takes one bot through a specialisation: tier 2 at 10, the specialisation at 20, then 30.
std::vector<Row> sweep(Sim& sim, const SpecPath& p, int index, double seconds, std::vector<int> levels)
{
    std::vector<Row> rows;
    const glm::vec2 spot{8.0f * static_cast<float>(index % 6) + 0.5f, 8.0f * static_cast<float>(index / 6) + 0.5f};
    auto& bot = sim.addBot(std::format("Duel{}", index), spot);
    REQUIRE(sim.run(15.0, [&]
    { return bot.character() && bot.entityId(); }));
    REQUIRE(sim.run(30.0, [&]
    { return sim.server->world().columnReadyAt(bot.position().x, bot.position().z); }));
    sim.run(0.6, []
    { return false; });
    Fighter f{sim, bot};
    f.dummy = sim.server->spawnCreature("training_dummy", bot.position() + glm::vec3(0.0f, 0.3f, -2.0f), 3.14159f);
    REQUIRE(f.dummy != 0);
    CHECK(sim.act(bot, net::ActionKind::ChooseClass, {}, {p.base}).ok);
    int level = 1;
    for (int to : levels)
    {
        CAPTURE(p.spec);
        CAPTURE(to);
        CHECK(sim.act(bot, net::ActionKind::SetLevel, {to}).ok);
        REQUIRE(sim.run(3.0, [&]
        { return bot.character()->level == to; }));
        if (level < 10 && to >= 10) CHECK(sim.act(bot, net::ActionKind::ChooseSpec, {}, {p.tier2}).ok);
        if (level < 20 && to >= 20) CHECK(sim.act(bot, net::ActionKind::ChooseSpec, {}, {p.spec}).ok);
        level = to;
        sim.run(0.5, []
        { return false; });
        f.learnTalents(p.tier2);
        f.arm(p.base, to < 20 ? p.tier2 : p.spec);
        sim.run(0.5, []
        { return false; });
        Row r{p, to, f.duel(seconds, false), {}};
        const auto kit = f.known();
        if (std::any_of(kit.begin(), kit.end(), [&](const AbilityDef* a)
        { return f.usable(*a, true); })) r.healing = f.duel(seconds, true);
        rows.push_back(r);
    }
    bot.stop();
    sim.run(0.3, []
    { return false; });
    return rows;
}

double median(std::vector<double> v)
{
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

} // namespace

TEST_CASE("Balance: one specialisation duels a dummy, with damage, healing and threat (Stage 14 milestone 12, ENet)")
{
    Sim sim(27357);
    const auto paths = specPaths(sim.content->combat);
    REQUIRE(paths.size() == 19);
    const auto it = std::find_if(paths.begin(), paths.end(), [](const SpecPath& p)
    { return p.spec == "cleric"; });
    REQUIRE(it != paths.end());
    const auto rows = sweep(sim, *it, 0, 6.0, {10, 20});
    REQUIRE(rows.size() == 2);
    for (const Row& r : rows)
    {
        CAPTURE(r.level);
        CHECK(r.damage.dps > 0.0);
        CHECK(r.damage.casts > 2);
        CHECK(r.damage.threat > 0.0);
        CHECK(r.healing.hps > 0.0);
    }
    CHECK(rows[1].damage.dps > rows[0].damage.dps);
    CHECK(rows[1].healing.hps > rows[0].healing.hps);
}

TEST_CASE("Balance: every specialisation at 10, 20 and 30 (Stage 14 milestone 12, ENet; run with --no-skip)" * doctest::skip())
{
    Sim sim(27358);
    const auto paths = specPaths(sim.content->combat);
    std::vector<Row> rows;
    for (size_t i = 0; i < paths.size(); ++i)
    {
        const auto r = sweep(sim, paths[i], static_cast<int>(i), 20.0, {10, 20, 30});
        rows.insert(rows.end(), r.begin(), r.end());
    }

    std::string report = "# Stage 14 balance: every specialisation against a training dummy\n\n"
                         "20 s each, no gear but a plain weapon, talents spent branch by branch. Damage and threat "
                         "against the dummy; healing on itself held at 30% health. `x median`: damage against the other "
                         "damage dealers at that level (healers: healing against the other healers). Written by `test_balance.cpp`.\n";
    for (int level : {10, 20, 30})
    {
        // Healers are measured on healing, the rest on damage.
        std::vector<double> dps, hps;
        for (const Row& r : rows)
            if (r.level == level) (r.path.base == "healer" ? hps : dps).push_back(r.path.base == "healer" ? r.healing.hps : r.damage.dps);
        const double md = median(dps), mh = median(hps);
        report += std::format("\n## Level {} (median {:.1f} damage a second among the rest, {:.1f} healing among healers)\n\n", level, md, mh);
        report += "| Specialisation | Damage/s | x median | Threat/s | Healing/s | x median | Casts | Refused | Abilities used |\n|---|---|---|---|---|---|---|---|---|\n";
        for (const Row& r : rows)
        {
            if (r.level != level) continue;
            std::string used;
            for (const auto& u : r.damage.used) used += (used.empty() ? "" : ", ") + u;
            for (const auto& u : r.healing.used) used += (used.empty() ? "" : ", ") + u;
            report += std::format("| {} ({}) | {:.1f} | {:.2f} | {:.1f} | {} | {} | {} | {} | {} |\n", r.path.spec, level < 20 ? r.path.tier2 : r.path.base, r.damage.dps,
                md > 0 ? r.damage.dps / md : 0.0, r.damage.threat, r.healing.hps > 0 ? std::format("{:.1f}", r.healing.hps) : "-",
                r.healing.hps > 0 && mh > 0 ? std::format("{:.2f}", r.healing.hps / mh) : "-", r.damage.casts + r.healing.casts,
                r.damage.rejected + r.healing.rejected, used);
            // Within a band of their role: damage dealers between 0.6 and 1.6 x their median, healers'
            // healing between 0.75 and 1.33 x theirs, and healers still deal a fifth of it.
            CAPTURE(r.path.spec);
            CAPTURE(level);
            if (r.path.base == "healer")
            {
                CHECK(r.healing.hps >= mh * 0.75);
                CHECK(r.healing.hps <= mh * 1.33);
                CHECK(r.damage.dps >= md * 0.2);
            }
            else
            {
                CHECK(r.damage.dps >= md * 0.6);
                CHECK(r.damage.dps <= md * 1.6);
            }
        }
    }
    for (const SpecPath& p : paths)
    {
        std::vector<double> byLevel;
        for (const Row& r : rows)
            if (r.path.spec == p.spec) byLevel.push_back(r.damage.dps);
        CAPTURE(p.spec);
        REQUIRE(byLevel.size() == 3);
        CHECK(byLevel[1] > byLevel[0]);
        CHECK(byLevel[2] > byLevel[1]);
    }
    std::filesystem::create_directories("cache/logs");
    std::ofstream("cache/logs/balance_stage14.md") << report;
    std::printf("%s", report.c_str());
}

TEST_CASE("Bots: combat bots take all four classes, and Rogues hide now and then (Stage 14 milestone 12, ENet)")
{
    Sim sim(27359, 10); // as the load test's servers: a kit to fight with, and Hide
    std::vector<sim::BotClient*> bots;
    for (u32 seed = 0; seed < 4; ++seed) bots.push_back(&sim.addBot(std::format("Fighter{}", seed), {0.5f + 1.5f * static_cast<float>(seed), 0.5f}, true, seed));
    REQUIRE(sim.run(15.0, [&]
    {
        return std::all_of(bots.begin(), bots.end(), [](const sim::BotClient* b)
        { return b->character() && b->entityId() && b->character()->cls != 0; });
    }));
    std::set<u32> classes;
    for (const auto* b : bots) classes.insert(b->character()->cls);
    CHECK(classes == std::set<u32>{ItemDatabase::hashId("fighter"), ItemDatabase::hashId("mage"), ItemDatabase::hashId("healer"), ItemDatabase::hashId("rogue")});
    sim::BotClient* rogue = *std::find_if(bots.begin(), bots.end(), [](const sim::BotClient* b)
    { return b->character()->cls == ItemDatabase::hashId("rogue"); });
    REQUIRE(sim.run(30.0, [&]
    { return sim.server->world().columnReadyAt(rogue->position().x, rogue->position().z); }));
    // Nothing between the bots and the dummy 30 m north of the Rogue.
    const int rx = static_cast<int>(std::floor(rogue->position().x)), rz = static_cast<int>(std::floor(rogue->position().z));
    REQUIRE(sim.run(20.0, [&]
    { return test::clearTrees(*sim.server, sim.content->blockRegistry, rx - 12, rz - 40, rx + 12, rz + 8).has_value(); }));

    // A dummy 30 m off: the Rogue hides, holds 4 s, and comes out to fight; everyone casts.
    REQUIRE(sim.server->spawnCreature("training_dummy", rogue->position() + glm::vec3(0.0f, 0.3f, -30.0f), 0.0f) != 0);
    const sim::Combatant* rc = sim.server->combatantOf(rogue->entityId());
    REQUIRE(rc);
    CHECK(sim.run(15.0, [&]
    { return rc->statuses.hidden(); }));
    CHECK(rogue->stats().hides >= 1);
    CHECK(sim.run(30.0, [&]
    { return std::all_of(bots.begin(), bots.end(), [](const sim::BotClient* b)
      { return b->stats().casts >= 3; }); }));
    CHECK_FALSE(rc->statuses.hidden()); // attacking ended it
    for (auto* b : bots) b->stop();
    sim.run(0.3, []
    { return false; });
}
