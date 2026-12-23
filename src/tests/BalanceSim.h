#pragma once
// Shared by the balance tests (test_balance: Stage 14 milestone 12; test_encounters: Stage 15
// milestone 13): a server and bots on a clock of their own, and a fighter that learns its talents,
// arms itself and casts a rotation.
#include <doctest.h>

#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/items/Crafting.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace bq::balance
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

    // `tweak` changes the server's settings before it starts (dungeon portals, world bosses).
    explicit Sim(u16 p, int startLevel = 1, const std::function<void(sim::GameServerConfig&)>& tweak = {}) : port(p)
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
        if (tweak) tweak(cfg);
        server = std::make_unique<sim::GameServer>(*content, 1337, jobs, cfg);
        REQUIRE(server->start());
        // The first tick can take seconds on a busy machine (finding places for portals and world
        // bosses), and a bot gives up connecting after 5: so it comes before the bots.
        step(false);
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
    // `metal` and `wood` for the weapon's parts (Stage 15: gear for the level).
    void arm(const std::string& base, const std::string& deepest, const std::string& metal = "iron", const std::string& wood = "oak")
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
        if (kind == "bow") inv->set(kEquipBase + 0, GearInstance{serial, "bow", {{"limbs", "bow_limbs", wood}, {"string", "bowstring", "linen"}}});
        else if (kind == "staff") inv->set(kEquipBase + 0, GearInstance{serial, "staff", {{"shaft", "staff_shaft", wood}}});
        else if (kind == "dagger") inv->set(kEquipBase + 0, GearInstance{serial, "dagger", {{"blade", "dagger_blade", metal}, {"hilt", "hilt", wood}}});
        else inv->set(kEquipBase + 0, GearInstance{serial, "sword", {{"blade", "blade", metal}, {"hilt", "hilt", wood}}});
        if (shield) inv->set(kEquipBase + equipIndexFor(EquipSlot::Offhand), GearInstance{serial + 1, "shield", {{"face", "shield_face", wood}}});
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

inline std::vector<SpecPath> specPaths(const CombatDatabase& db)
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

} // namespace bq::balance
