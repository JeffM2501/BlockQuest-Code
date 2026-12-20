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

namespace
{

// A server and bots on a clock of its own: each step is one 50 ms tick, serviced twice so a cast
// sent this step is answered within it or the next. While `realtime`, steps wait a little so the
// world's worker threads keep up (joining, streaming); the duels themselves run flat out.
struct Sim
{
    vfs::AssetSystem assets;
    std::optional<GameContent> content;
    JobSystem jobs;
    std::unique_ptr<sim::GameServer> server;
    std::vector<std::unique_ptr<sim::BotClient>> bots;
    double now = 0.0;
    u64 tick = 0;
    u16 port;

    explicit Sim(u16 p, int startLevel = 1) : port(p)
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
        cfg.devCommands = true; // SetLevel, ChooseClass again
        cfg.startLevel = startLevel;
        cfg.vfs = &assets.vfs;
        server = std::make_unique<sim::GameServer>(*content, 1337, jobs, cfg);
        REQUIRE(server->start());
    }
    sim::BotClient& addBot(const std::string& name, glm::vec2 spawn, bool combat = false, u32 seed = 1)
    {
        sim::BotConfig b;
        b.port = port;
        b.name = name;
        b.contentHash = content->contentHash;
        b.streamRadius = 2;
        b.stationary = !combat;
        b.combat = combat;
        b.seed = seed;
        b.spawn = spawn;
        bots.push_back(std::make_unique<sim::BotClient>(b));
        REQUIRE(bots.back()->start());
        return *bots.back();
    }
    void step(bool realtime)
    {
        now += 0.05;
        server->service(now, tick);
        server->tick(tick++, now);
        for (auto& b : bots) b->update(now);
        server->service(now, tick);
        for (auto& b : bots) b->update(now);
        if (realtime) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    // Steps until done() or `seconds` of this clock; false on timeout.
    bool run(double seconds, const std::function<bool()>& done, bool realtime = true)
    {
        const double until = now + seconds;
        while (now < until)
        {
            step(realtime);
            if (done()) return true;
        }
        return false;
    }
    net::ActionResult act(sim::BotClient& b, net::ActionKind k, std::vector<i32> ints, std::vector<std::string> strs = {})
    {
        const u32 id = b.sendAction(k, std::move(ints), std::move(strs));
        REQUIRE(run(5.0, [&]
        { return b.result(id).has_value(); }));
        return *b.result(id);
    }
};

struct Measure
{
    double dps = 0.0, hps = 0.0, threat = 0.0;
    int casts = 0, rejected = 0;
    std::vector<std::string> used; // abilities that went off
};

struct Fighter
{
    Sim& sim;
    sim::BotClient& bot;
    net::NetId dummy = 0;

    const CombatDatabase& db() const { return sim.content->combat; }
    const ItemDatabase& items() const { return sim.content->items; }

    std::vector<const AbilityDef*> known() const
    {
        std::vector<const AbilityDef*> out;
        for (u32 h : bot.character()->abilities)
            if (const AbilityDef* a = db().abilityByHash(h)) out.push_back(a);
        return out;
    }

    // Spend every talent point: branch by branch, row by row, each talent to its last rank.
    void learnTalents(const std::string& tier2)
    {
        const TalentTree* tree = db().talentTree(tier2);
        if (!tree) return;
        for (const auto& b : tree->branches)
            for (const auto& t : b.talents)
                for (int r = 0; r < t.ranks; ++r)
                    if (!sim.act(bot, net::ActionKind::TalentLearn, {}, {t.id}).ok) break;
    }

    // The weapon most of its abilities want, counting the deepest choice's own (and its kit's)
    // first and the rest only on a tie; the three weapon basics don't count. A dagger for melee when
    // any ability needs one; with none, a staff for casters and a sword for the rest. A shield as
    // well if anything needs one.
    void arm(const std::string& base, const std::string& deepest)
    {
        std::set<std::string> own;
        if (const ClassDef* c = db().cls(deepest))
        {
            for (const auto& g : c->abilities) own.insert(g.ability);
            if (const ClassDef* k = db().kit(c->kit))
                for (const auto& g : k->abilities) own.insert(g.ability);
        }
        std::map<std::string, int> want;
        bool shield = false;
        for (const AbilityDef* a : known())
        {
            if (a->id == "strike" || a->id == "shoot" || a->id == "bolt") continue;
            if (a->weapon == "shield") shield = true;
            else if (!a->weapon.empty()) want[a->weapon == "dagger" ? "melee" : a->weapon] += own.contains(a->id) ? 100 : 1;
        }
        bool dagger = false;
        for (const AbilityDef* a : known()) dagger |= a->weapon == "dagger";
        std::string kind = base == "mage" || base == "healer" ? "staff" : "melee";
        int best = 0;
        for (const std::string k : {"melee", "staff", "bow"}) // ties: the earlier
            if (want.contains(k) && want.at(k) > best) kind = k, best = want.at(k);
        if (kind == "melee" && dagger) kind = "dagger";
        Inventory* inv = sim.server->inventoryOf(bot.entityId());
        REQUIRE(inv);
        u64 serial = 900000 + bot.entityId() * 10;
        if (kind == "bow") inv->set(kEquipBase + 0, GearInstance{serial, "bow", {{"limbs", "bow_limbs", "oak"}, {"string", "bowstring", "linen"}}});
        else if (kind == "staff") inv->set(kEquipBase + 0, GearInstance{serial, "staff", {{"shaft", "staff_shaft", "oak"}}});
        else if (kind == "dagger") inv->set(kEquipBase + 0, GearInstance{serial, "dagger", {{"blade", "dagger_blade", "iron"}, {"hilt", "hilt", "oak"}}});
        else inv->set(kEquipBase + 0, GearInstance{serial, "sword", {{"blade", "blade", "iron"}, {"hilt", "hilt", "oak"}}});
        if (shield) inv->set(kEquipBase + equipIndexFor(EquipSlot::Offhand), GearInstance{serial + 1, "shield", {{"face", "shield_face", "oak"}}});
    }

    bool usable(const AbilityDef& a, bool healing) const
    {
        if (a.kind == AbilityKind::Dash || !a.effect.empty()) return false; // moves the caster / recall
        if (!a.weapon.empty() && !hasWeaponFor(*sim.server->inventoryOf(bot.entityId()), items(), a.weapon)) return false;
        if (healing) return a.heals && a.targets != TargetFilter::Enemy;
        return !a.heals && a.targets == TargetFilter::Enemy && (a.power > 0.0 || a.coeff > 0.0 || !a.statuses.empty());
    }

    // `seconds` of casting: long cooldowns first, then the strongest, the basic attack between.
    Measure duel(double seconds, bool healing)
    {
        std::vector<const AbilityDef*> rotation;
        for (const AbilityDef* a : known())
            if (usable(*a, healing)) rotation.push_back(a);
        std::stable_sort(rotation.begin(), rotation.end(), [](const AbilityDef* x, const AbilityDef* y)
        {
            if (x->globalCooldown != y->globalCooldown) return x->globalCooldown;
            if (x->cooldown != y->cooldown) return x->cooldown > y->cooldown;
            return x->power + x->coeff * 10.0 > y->power + y->coeff * 10.0;
        });
        Measure m;
        if (rotation.empty()) return m;
        const net::NetId me = bot.entityId();
        sim::Combatant* self = sim.server->combatantOf(me);
        sim::Combatant* target = sim.server->combatantOf(dummy);
        REQUIRE(self);
        REQUIRE(target);
        // Start full on resources, with nothing on cooldown from the last duel.
        sim.run(3.0, []
        { return false; }, false);
        self->vitals.health = self->vitals.maxHealth;
        self->vitals.mana = self->vitals.maxMana;
        self->vitals.stamina = self->vitals.maxStamina;
        const size_t eventsFrom = bot.combatEvents().size();
        double threat = 0.0, lastThreat = sim.server->threatOn(dummy, me); // what it gains (smoke bombs drop it)
        const double gcd = db().progression().globalCooldown;
        std::map<const AbilityDef*, double> blocked;
        double nextGcd = 0.0, nextAny = 0.0;
        u32 pending = 0;
        const AbilityDef* pendingDef = nullptr;
        double sentAt = 0.0;
        const double end = sim.now + seconds;
        while (sim.now < end)
        {
            if (healing) self->vitals.health = self->vitals.maxHealth * 0.3;
            if (pending)
            {
                bool done = false;
                for (const auto& e : bot.castEvents())
                {
                    if (e.seq != pending) continue;
                    if (e.phase == net::CastPhase::Complete)
                    {
                        ++m.casts;
                        if (std::find(m.used.begin(), m.used.end(), pendingDef->id) == m.used.end()) m.used.push_back(pendingDef->id);
                        blocked[pendingDef] = sim.now + pendingDef->cooldown * 0.9;
                        if (pendingDef->globalCooldown) nextGcd = std::max(sentAt + gcd, sim.now);
                        done = true;
                    }
                    else if (e.phase == net::CastPhase::Rejected || e.phase == net::CastPhase::Interrupt)
                    {
                        ++m.rejected;
                        blocked[pendingDef] = sim.now + 0.25;
                        done = true;
                    }
                }
                if (done || sim.now - sentAt > 3.0 + pendingDef->castTime + pendingDef->channel) pending = 0;
            }
            if (!pending && sim.now >= nextAny)
                for (const AbilityDef* a : rotation)
                {
                    if (blocked[a] > sim.now || (a->globalCooldown && sim.now < nextGcd)) continue;
                    const glm::vec3 eye = bot.position() + glm::vec3(0.0f, 1.62f, 0.0f);
                    glm::vec3 aim = healing ? glm::vec3(0.0f, -1.0f, -0.2f) : target->position + glm::vec3(0.0f, 1.0f, 0.0f) - eye;
                    if (glm::length(aim) < 1e-3f) aim = {0.0f, 0.0f, -1.0f};
                    pending = bot.sendCast(a->id, eye, glm::normalize(aim), healing ? me : dummy);
                    pendingDef = a;
                    sentAt = sim.now;
                    nextAny = sim.now + 0.05;
                    break;
                }
            sim.step(false);
            const double t = sim.server->threatOn(dummy, me);
            threat += std::max(0.0, t - lastThreat);
            lastThreat = t;
        }
        sim.run(1.5, []
        { return false; }, false); // ticks and projectiles in flight land
        double damage = 0.0, heal = 0.0;
        const auto& ev = bot.combatEvents();
        for (size_t i = eventsFrom; i < ev.size(); ++i)
        {
            if (ev[i].source != me) continue;
            const auto kind = static_cast<HitKind>(ev[i].kind);
            if (kind == HitKind::Heal || kind == HitKind::HealCrit) heal += ev[i].amount;
            else if (ev[i].target == dummy) damage += ev[i].amount;
        }
        m.dps = damage / seconds;
        m.hps = heal / seconds;
        m.threat = (threat + std::max(0.0, sim.server->threatOn(dummy, me) - lastThreat)) / seconds;
        return m;
    }
};

struct SpecPath
{
    std::string base, tier2, spec;
};

std::vector<SpecPath> specPaths(const CombatDatabase& db)
{
    std::vector<SpecPath> out;
    for (const ClassDef& c : db.classes())
    {
        if (c.tier != 3) continue;
        const ClassDef* t2 = db.cls(c.parent);
        if (!t2) continue;
        out.push_back({t2->parent, t2->id, c.id});
    }
    return out;
}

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
