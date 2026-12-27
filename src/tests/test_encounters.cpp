// Stage 15 milestone 13, encounter balance (docs/DUNGEONS.md#balance, docs/COMBAT.md#world-bosses):
// groups of bots fight every dungeon boss at the dungeon's level (and on Heroic at 30) in its real
// boss room, and the world bosses at 30 with 10 and 20 fighters, over real ENet with the clock run
// faster than real time. A group is a tank, a healer and three damage dealers, each with its
// talents, a weapon and armour of the level's metal. They fight by a plain plan: the tank holds the
// boss, damage dealers kill adds first, the healer keeps the lowest of them up. Nobody dodges.
//
// The full sweep (four dungeons, normal and Heroic, and both world bosses at 10 and 20 fighters,
// each five times; about eight minutes) is skipped in the normal run:
//   Tests.exe -tc="Encounters: every*" --no-skip
// It writes cache/logs/balance_stage15.md. The quick test below fights the Crypt's boss always.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/net/DungeonMessages.h"

#include "BalanceSim.h"
#include "ServerTestUtil.h"

#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>

using namespace bq;
using namespace bq::balance;

namespace
{

enum class Role
{
    Tank,
    Healer,
    Damage
};

// Who fights at a level: the specialisations a group would bring.
struct Pick
{
    Role role;
    SpecPath path;
};

std::vector<Pick> groupFor(int size)
{
    // A tank and a healer per five; the rest deal damage, melee and ranged in turn.
    static const SpecPath kTank{"fighter", "fighter_might", "knight"};
    static const SpecPath kHealers[] = {{"healer", "healer_light", "cleric"}, {"healer", "healer_nature", "druid"}};
    static const SpecPath kDamage[] = {{"mage", "mage_fire", "pyromancer"}, {"rogue", "rogue_thieves", "assassin"},
        {"mage", "mage_frost", "frostweaver"}, {"fighter", "fighter_might", "mercenary"}, {"rogue", "rogue_discipline", "archer"},
        {"fighter", "fighter_nature", "ranger"}};
    std::vector<Pick> out;
    const int fives = std::max(1, size / 5);
    for (int i = 0; i < fives; ++i) out.push_back({Role::Tank, kTank});
    for (int i = 0; i < fives; ++i) out.push_back({Role::Healer, kHealers[i % 2]});
    for (int i = 0; static_cast<int>(out.size()) < size; ++i) out.push_back({Role::Damage, kDamage[i % 6]});
    return out;
}

// The level's metal, wood and hide: what a player of that level could craft.
struct Kit
{
    const char* metal;
    const char* wood;
    const char* hide;
};

Kit kitFor(int level)
{
    if (level < 10) return {"copper", "oak", "leather"};
    if (level < 16) return {"iron", "oak", "leather"};
    if (level < 22) return {"steel", "pine", "wolf_leather"};
    return {"gravesteel", "pine", "wolf_leather"};
}

struct Member
{
    Fighter f;
    Pick pick;
    bool ranged = false;
    std::vector<const AbilityDef*> attacks, heals;
    std::map<const AbilityDef*, double> blocked;
    u32 pending = 0;
    const AbilityDef* pendingDef = nullptr;
    double sentAt = 0.0, nextGcd = 0.0, nextAny = 0.0;
    int casts = 0, deaths = 0;
    bool wasDead = false;
    size_t castsSeen = 0;      // cast events already read for telegraphs
    double dodgeUntil = 0.0;   // stepping out of a circle
};

// A telegraphed circle on the ground: where a boss's ground AoE will land.
struct Danger
{
    glm::vec3 at;
    float radius;
    double until;
};

struct Result
{
    std::string what;
    int level = 0, fighters = 0;
    bool won = false;
    double seconds = 0.0, bossHealth = 0.0;
    int deaths = 0;
    double groupDps = 0.0, healing = 0.0, tankTaken = 0.0;
};

std::vector<const AbilityDef*> rotationOf(const Fighter& f, bool healing)
{
    std::vector<const AbilityDef*> r;
    for (const AbilityDef* a : f.known())
        if (f.usable(*a, healing)) r.push_back(a);
    std::stable_sort(r.begin(), r.end(), [](const AbilityDef* x, const AbilityDef* y)
    {
        if (x->globalCooldown != y->globalCooldown) return x->globalCooldown;
        if (x->cooldown != y->cooldown) return x->cooldown > y->cooldown;
        return x->power + x->coeff * 10.0 > y->power + y->coeff * 10.0;
    });
    return r;
}

// A group of bots at `level`, each through its class, specialisation, talents and gear.
std::vector<Member> makeGroup(Sim& sim, const std::string& tag, int level, int size, glm::vec2 at)
{
    const auto picks = groupFor(size);
    std::vector<sim::BotClient*> bots;
    for (size_t i = 0; i < picks.size(); ++i)
        bots.push_back(&sim.addBot(std::format("{}{}", tag, i), at + glm::vec2(1.5f * static_cast<float>(i % 5), 1.5f * static_cast<float>(i / 5))));
    REQUIRE(sim.run(20.0, [&]
    {
        return std::all_of(bots.begin(), bots.end(), [](sim::BotClient* b)
        { return b->character() && b->entityId() && b->self().maxHealth > 0; });
    }));
    std::vector<Member> group;
    const Kit kit = kitFor(level);
    for (size_t i = 0; i < picks.size(); ++i)
    {
        sim::BotClient& bot = *bots[i];
        const SpecPath& p = picks[i].path;
        CAPTURE(p.spec);
        REQUIRE(sim.act(bot, net::ActionKind::ChooseClass, {}, {p.base}).ok);
        REQUIRE(sim.act(bot, net::ActionKind::SetLevel, {level}).ok);
        if (level >= 10) CHECK(sim.act(bot, net::ActionKind::ChooseSpec, {}, {p.tier2}).ok);
        if (level >= 20) CHECK(sim.act(bot, net::ActionKind::ChooseSpec, {}, {p.spec}).ok);
        Member m{Fighter{sim, bot}, picks[i]};
        m.f.learnTalents(p.tier2);
        m.f.arm(p.base, level < 20 ? p.tier2 : p.spec, kit.metal, kit.wood);
        Inventory* inv = sim.server->inventoryOf(bot.entityId());
        REQUIRE(inv);
        const u64 serial = 950000 + bot.entityId() * 10;
        const bool plate = picks[i].role == Role::Tank || p.base == "fighter";
        const std::string body = plate ? kit.metal : kit.hide;
        inv->set(kEquipBase + equipIndexFor(EquipSlot::Helm), GearInstance{serial + 2, "helm", {{"shell", "helm_shell", body}}});
        inv->set(kEquipBase + equipIndexFor(EquipSlot::Chest), GearInstance{serial + 3, "chestplate", {{"plate", "chest_plate", body}}});
        inv->set(kEquipBase + equipIndexFor(EquipSlot::Legs), GearInstance{serial + 4, "greaves", {{"guards", "leg_guards", kit.hide}}});
        inv->set(kEquipBase + equipIndexFor(EquipSlot::Boots), GearInstance{serial + 5, "boots", {{"soles", "boot_soles", kit.hide}}});
        if (picks[i].role == Role::Tank && std::holds_alternative<std::monostate>(inv->at(kEquipBase + equipIndexFor(EquipSlot::Offhand))))
            inv->set(kEquipBase + equipIndexFor(EquipSlot::Offhand), GearInstance{serial + 1, "shield", {{"face", "shield_face", kit.wood}}});
        group.push_back(std::move(m));
    }
    // Parties of five (a party's leader takes it into a dungeon together); more than five, a raid
    // of them, so heals reach everyone.
    for (size_t first = 0; first < group.size(); first += 5)
        for (size_t i = first + 1; i < std::min(group.size(), first + 5); ++i)
        {
            sim::BotClient& member = group[i].f.bot;
            REQUIRE(sim.act(group[first].f.bot, net::ActionKind::PartyInvite, {}, {std::format("{}{}", tag, i)}).ok);
            REQUIRE(sim.run(5.0, [&]
            { return member.partyInvite().has_value(); }));
            REQUIRE(sim.act(member, net::ActionKind::PartyRespond, {1}).ok);
        }
    if (group.size() > 5)
    {
        REQUIRE(sim.act(group.front().f.bot, net::ActionKind::RaidForm, {}).ok);
        for (size_t first = 5; first < group.size(); first += 5)
        {
            sim::BotClient& leader = group[first].f.bot;
            const auto r = sim.act(group.front().f.bot, net::ActionKind::RaidInvite, {}, {std::format("{}{}", tag, first)});
            REQUIRE_MESSAGE(r.ok, r.message);
            sim.run(0.5, []
            { return false; });
            const auto ok = sim.act(leader, net::ActionKind::RaidRespond, {1});
            REQUIRE_MESSAGE(ok.ok, ok.message);
        }
    }
    sim.run(1.0, []
    { return false; });
    for (Member& m : group)
    {
        m.attacks = rotationOf(m.f, false);
        if (m.pick.role == Role::Healer) m.heals = rotationOf(m.f, true);
        const GearInstance* g = std::get_if<GearInstance>(&sim.server->inventoryOf(m.f.bot.entityId())->at(kEquipBase + 0));
        m.ranged = g && (g->gear == "staff" || g->gear == "bow");
        CAPTURE(m.pick.path.spec);
        CHECK_FALSE(m.attacks.empty());
    }
    return group;
}

void fillUp(Sim& sim, std::vector<Member>& group)
{
    for (Member& m : group)
        if (sim::Combatant* c = sim.server->combatantOf(m.f.bot.entityId()))
        {
            c->vitals.health = c->vitals.maxHealth;
            c->vitals.mana = c->vitals.maxMana;
            c->vitals.stamina = c->vitals.maxStamina;
        }
}

bool dead(const Member& m) { return (m.f.bot.self().state & net::kStateDead) != 0; }

// Fights until `boss` dies, everyone is dead, or `limit` seconds. Adds are the other living
// creatures within 30 m of the boss in its realm.
Result fight(Sim& sim, std::vector<Member>& group, net::NetId boss, double limit)
{
    Result r;
    r.fighters = static_cast<int>(group.size());
    const double start = sim.now, gcd = sim.content.value().combat.progression().globalCooldown;
    std::vector<size_t> eventsFrom;
    for (Member& m : group) eventsFrom.push_back(m.f.bot.combatEvents().size());
    std::vector<Danger> dangers;
    const sim::Combatant* bc = sim.server->combatantOf(boss);
    REQUIRE(bc);
    const u32 realm = bc->realm;
    const glm::vec3 home = bc->position; // a boss room is 23 m across, the boss near its middle
    r.bossHealth = bc->vitals.maxHealth;
    for (Member& m : group) m.f.bot.setGoal(std::nullopt);
    while (sim.now - start < limit)
    {
        bc = sim.server->combatantOf(boss);
        if (bc) r.bossHealth = std::max(r.bossHealth, bc->vitals.maxHealth); // a world boss scales up
        if (!bc || !bc->alive())
        {
            r.won = true;
            break;
        }
        // A death takes a member out (nobody is raised); everyone out is a wipe.
        if (std::all_of(group.begin(), group.end(), [](const Member& m)
        { return m.deaths > 0 || m.wasDead; }))
            break;
        // Adds: the living creatures in the boss room (or near a world boss), weakest first.
        std::vector<net::NetId> adds;
        for (net::NetId id : sim.server->creatures())
        {
            const sim::Combatant* c = sim.server->combatantOf(id);
            if (id == boss || !c || c->realm != realm || !c->alive()) continue;
            const glm::vec3 d = c->position - home;
            if (realm != 0 ? (std::abs(d.x) > 12.0f || std::abs(d.z) > 12.0f || std::abs(d.y) > 5.0f) : glm::length(d) > 30.0f) continue;
            adds.push_back(id);
        }
        std::sort(adds.begin(), adds.end(), [&](net::NetId a, net::NetId b)
        { return sim.server->combatantOf(a)->vitals.health < sim.server->combatantOf(b)->vitals.health; });
        // Telegraphed circles any member has seen (the boss's ground attacks), for everyone.
        for (Member& m : group)
        {
            const auto& ev = m.f.bot.castEvents();
            for (; m.castsSeen < ev.size(); ++m.castsSeen)
            {
                const auto& e = ev[m.castsSeen];
                if (e.phase != net::CastPhase::Start && e.phase != net::CastPhase::Complete) continue;
                if (std::any_of(group.begin(), group.end(), [&](const Member& o)
                { return o.f.bot.entityId() == e.caster; }))
                    continue;
                const AbilityDef* a = sim.content->combat.abilityByHash(e.ability);
                if (!a || a->kind != AbilityKind::GroundAoe || a->radius <= 0.0) continue;
                dangers.push_back({e.point, static_cast<float>(a->radius), sim.now + std::max(0.6, static_cast<double>(e.duration)) + 0.4});
            }
        }
        std::erase_if(dangers, [&](const Danger& d)
        { return d.until < sim.now; });
        // The member most in need of healing.
        // The tank is topped up from 90%, the rest from 80%.
        const Member* hurt = nullptr;
        double worst = 1.0;
        for (const Member& m : group)
            if (!m.wasDead)
                if (const sim::Combatant* c = sim.server->combatantOf(m.f.bot.entityId()))
                {
                    const double f = c->vitals.health / c->vitals.maxHealth - (m.pick.role == Role::Tank ? 0.1 : 0.0);
                    if (f < 0.8 && f < worst) worst = f, hurt = &m;
                }
        // The tank's threat on the boss: the others keep under 80% of it.
        double tankThreat = 0.0;
        for (const Member& m : group)
            if (m.pick.role == Role::Tank && !m.wasDead) tankThreat = std::max(tankThreat, sim.server->threatOn(boss, m.f.bot.entityId()));
        for (Member& m : group)
        {
            sim::BotClient& bot = m.f.bot;
            const bool isDead = dead(m);
            if (isDead && !m.wasDead) ++m.deaths;
            m.wasDead = m.wasDead || isDead;
            if (m.wasDead)
            {
                bot.setGoal(std::nullopt);
                continue;
            }
            if (m.pending)
            {
                bool done = false;
                for (const auto& e : bot.castEvents())
                {
                    if (e.seq != m.pending) continue;
                    if (e.phase == net::CastPhase::Complete)
                    {
                        ++m.casts;
                        m.blocked[m.pendingDef] = sim.now + m.pendingDef->cooldown + 0.1;
                        if (m.pendingDef->globalCooldown) m.nextGcd = std::max(m.sentAt + gcd, sim.now);
                        done = true;
                    }
                    else if (e.phase == net::CastPhase::Rejected || e.phase == net::CastPhase::Interrupt)
                    {
                        m.blocked[m.pendingDef] = sim.now + 0.25;
                        done = true;
                    }
                }
                if (done || sim.now - m.sentAt > 3.0 + m.pendingDef->castTime + m.pendingDef->channel) m.pending = 0;
            }
            // Heal, or hit: the tank the boss; ranged the weakest add first; melee the nearest enemy.
            const bool healing = m.pick.role == Role::Healer && hurt && !m.heals.empty();
            net::NetId target = boss;
            if (healing) target = hurt->f.bot.entityId();
            else if (m.pick.role != Role::Tank && !adds.empty())
            {
                if (m.ranged || m.pick.role == Role::Healer) target = adds.front();
                else
                {
                    float best = glm::length(bc->position - bot.position());
                    for (net::NetId id : adds)
                        if (const float d = glm::length(sim.server->combatantOf(id)->position - bot.position()); d < best) best = d, target = id;
                }
            }
            const sim::Combatant* tc = sim.server->combatantOf(target);
            if (!tc) continue;
            const bool back = healing || m.ranged || m.pick.role == Role::Healer;
            const float want = back ? 9.0f : 2.2f;
            const float dist = glm::length(glm::vec2(tc->position.x - bot.position().x, tc->position.z - bot.position().z));
            const glm::vec2 fromBoss{bot.position().x - bc->position.x, bot.position().z - bc->position.z};
            // Out of a telegraphed circle first; then ranged and healers keep out of the boss's swings; melee close in.
            const Danger* in = nullptr;
            for (const Danger& d : dangers)
                if (glm::length(glm::vec2(bot.position().x - d.at.x, bot.position().z - d.at.z)) < d.radius + 0.8f) in = &d;
            if (in)
            {
                glm::vec2 out{bot.position().x - in->at.x, bot.position().z - in->at.z};
                out = glm::length(out) > 1e-3f ? glm::normalize(out) : glm::vec2(1.0f, 0.0f);
                const glm::vec2 to = glm::vec2(in->at.x, in->at.z) + out * (in->radius + 2.0f);
                bot.setGoal(glm::vec3(to.x, bot.position().y, to.y));
                m.dodgeUntil = sim.now + 0.3;
            }
            else if (sim.now < m.dodgeUntil)
            {
            }
            else if (m.pending && (m.pendingDef->castTime > 0.0 || m.pendingDef->channel > 0.0))
                bot.setGoal(std::nullopt); // standing still while casting: moving breaks a cast
            else if (back && glm::length(fromBoss) < 7.0f && glm::length(fromBoss) > 1e-3f)
            {
                const glm::vec2 away = glm::normalize(fromBoss) * 4.0f;
                bot.setGoal(bot.position() + glm::vec3(away.x, 0.0f, away.y));
            }
            else if (dist > want + 0.5f) bot.setGoal(tc->position);
            else bot.setGoal(std::nullopt);
            // The tank opens: the rest wait for it to hold the boss.
            if (m.pick.role != Role::Tank && sim.now - start < 3.0) continue;
            if (m.pending || sim.now < m.nextAny || in) continue;
            if (!healing && target == boss && m.pick.role != Role::Tank && tankThreat > 0.0 &&
                sim.server->threatOn(boss, bot.entityId()) > 0.8 * tankThreat)
                continue; // holding back so the boss stays on the tank
            if (!healing && m.pick.role == Role::Healer)
                if (const sim::Combatant* me = sim.server->combatantOf(bot.entityId()); me && me->vitals.mana < me->vitals.maxMana * 0.5)
                    continue; // keeping its mana for heals
            // Healers: the cheapest heal that works, the strongest only for someone low or when rich in mana.
            std::vector<const AbilityDef*> order = healing ? m.heals : m.attacks;
            if (healing)
            {
                const sim::Combatant* me = sim.server->combatantOf(bot.entityId());
                const sim::Combatant* low = sim.server->combatantOf(target);
                const bool urgent = low && low->vitals.health < low->vitals.maxHealth * 0.4;
                const bool rich = me && me->vitals.mana > me->vitals.maxMana * 0.6;
                if (!urgent && !rich)
                    std::stable_sort(order.begin(), order.end(), [](const AbilityDef* x, const AbilityDef* y)
                    { return x->cost / std::max(1.0, x->power + x->coeff * 10.0) < y->cost / std::max(1.0, y->power + y->coeff * 10.0); });
            }
            for (const AbilityDef* a : order)
            {
                if (m.blocked[a] > sim.now || (a->globalCooldown && sim.now < m.nextGcd)) continue;
                if (dist > static_cast<float>(a->range) + 0.8f) continue;
                const glm::vec3 eye = bot.position() + glm::vec3(0.0f, 1.62f, 0.0f);
                glm::vec3 aim = tc->position + glm::vec3(0.0f, 1.0f, 0.0f) - eye;
                if (glm::length(aim) < 1e-3f) aim = {0.0f, 0.0f, -1.0f};
                m.pending = bot.sendCast(a->id, eye, glm::normalize(aim), target);
                m.pendingDef = a;
                m.sentAt = sim.now;
                m.nextAny = sim.now + 0.05;
                break;
            }
        }
        if (std::getenv("BQ_ENCOUNTER_DEBUG") && sim.now - start < 60.0 && std::fmod(sim.now - start, 5.0) < 0.05)
        {
            std::string line = std::format("t={:.0f} boss {:.0f}/{:.0f} adds {}:", sim.now - start, bc->vitals.health, bc->vitals.maxHealth, adds.size());
            for (const Member& m : group)
            {
                const sim::Combatant* c = sim.server->combatantOf(m.f.bot.entityId());
                line += std::format(" [{} d={:.1f} h={:.0f}%{}]", m.pick.path.base, glm::length(c->position - bc->position), 100.0 * c->vitals.health / c->vitals.maxHealth,
                    dead(m) ? " dead" : "");
            }
            MESSAGE(line);
        }
        sim.step(false);
    }
    for (Member& m : group) m.f.bot.setGoal(std::nullopt);
    if (std::getenv("BQ_ENCOUNTER_DEBUG"))
    {
        // What hurt the group: by the attacker's kind and the ability (or its plain swing).
        std::map<std::string, double> hurt;
        for (size_t i = 0; i < group.size(); ++i)
        {
            const auto& ev = group[i].f.bot.combatEvents();
            for (size_t k = eventsFrom[i]; k < ev.size(); ++k)
            {
                const auto kind = static_cast<HitKind>(ev[k].kind);
                if (ev[k].target != group[i].f.bot.entityId() || kind == HitKind::Heal || kind == HitKind::HealCrit) continue;
                const CreatureDef* cd = sim.content->combat.creatureByHash(group[i].f.bot.archetypeOf(ev[k].source).value_or(0));
                const AbilityDef* ad = sim.content->combat.abilityByHash(ev[k].what);
                const StatusDef* sd = ad ? nullptr : sim.content->combat.statusByHash(ev[k].what);
                hurt[std::format("{} / {}", cd ? cd->id : std::string("?"), ad ? ad->id : sd ? sd->id :
                                                                                               std::string("swing"))] += ev[k].amount;
            }
        }
        for (const auto& [k, v] : hurt) MESSAGE(std::format("  hurt by {}: {:.0f}", k, v));
    }
    if (std::getenv("BQ_ENCOUNTER_DEBUG"))
        for (const Member& m : group)
        {
            int rejected = 0;
            std::map<std::string, int> why;
            for (const auto& e : m.f.bot.castEvents())
                if (e.caster == m.f.bot.entityId() && e.phase == net::CastPhase::Rejected)
                {
                    ++rejected;
                    const AbilityDef* ad = sim.content->combat.abilityByHash(e.ability);
                    ++why[(ad ? ad->id : std::string("?")) + ": " + e.reason];
                }
            for (const auto& [w, n] : why) MESSAGE(std::format("  {} x{}", w, n));
            std::string rot;
            for (const AbilityDef* a2 : m.attacks) rot += " " + a2->id;
            rot += " |";
            for (const AbilityDef* a2 : m.heals) rot += " " + a2->id;
            MESSAGE(std::format("  rotation{}", rot));
            const sim::Combatant* b2 = sim.server->combatantOf(boss);
            MESSAGE(std::format("{} {} casts {} rejected {} at ({:.1f},{:.1f},{:.1f}) boss at ({:.1f},{:.1f},{:.1f}) attacks {} ranged {}", m.pick.path.spec,
                m.f.bot.entityId(), m.casts, rejected, m.f.bot.position().x, m.f.bot.position().y, m.f.bot.position().z, b2 ? b2->position.x : 0.0f,
                b2 ? b2->position.y : 0.0f, b2 ? b2->position.z : 0.0f, m.attacks.size(), m.ranged));
        }
    r.seconds = sim.now - start;
    double damage = 0.0, heal = 0.0, taken = 0.0;
    for (size_t i = 0; i < group.size(); ++i)
    {
        const Member& m = group[i];
        const net::NetId me = m.f.bot.entityId();
        const auto& ev = m.f.bot.combatEvents();
        for (size_t k = eventsFrom[i]; k < ev.size(); ++k)
        {
            const auto kind = static_cast<HitKind>(ev[k].kind);
            const bool isHeal = kind == HitKind::Heal || kind == HitKind::HealCrit;
            if (ev[k].source == me) (isHeal ? heal : damage) += ev[k].amount;
            if (m.pick.role == Role::Tank && ev[k].target == me && !isHeal) taken += ev[k].amount;
        }
        r.deaths += m.deaths;
    }
    r.groupDps = damage / std::max(1.0, r.seconds);
    r.healing = heal / std::max(1.0, r.seconds);
    r.tankTaken = taken / std::max(1.0, r.seconds);
    return r;
}

const glm::vec3 portalOf(size_t i) { return {-7.5f - 8.0f * static_cast<float>(i), 0.0f, 8.5f}; }

// A group through dungeon `i`'s waiting room (on Heroic if asked) into its boss room; the boss's id.
net::NetId enterBossRoom(Sim& sim, std::vector<Member>& group, size_t i, bool heroic)
{
    const glm::vec3 portal = portalOf(i);
    group.front().f.bot.setGoal(portal); // the party's leader brings the rest
    sim::BotClient& lead = group.front().f.bot;
    if (heroic)
    {
        REQUIRE(sim.run(15.0, [&]
        { return lead.portalGroup() && lead.portalGroup()->canHeroic && lead.portalGroup()->members == group.size(); }));
        REQUIRE(sim.act(lead, net::ActionKind::PortalMode, {1}).ok);
    }
    const bool inside = sim.run(120.0, [&]
    {
        return std::all_of(group.begin(), group.end(), [&](const Member& m)
        { return m.f.bot.realm() != 0 && m.f.bot.realm() == lead.realm(); });
    });
    if (!inside)
        for (const Member& m : group)
            MESSAGE(std::format("server realm {} {} realm {} at ({:.1f}, {:.1f}, {:.1f}) group {} portal ({:.1f}, {:.1f})", sim.server->combatantOf(m.f.bot.entityId()) ? static_cast<int>(sim.server->combatantOf(m.f.bot.entityId())->realm) : -1, m.f.bot.entityId(), m.f.bot.realm(), m.f.bot.position().x,
                m.f.bot.position().y, m.f.bot.position().z, m.f.bot.portalGroup() ? static_cast<int>(m.f.bot.portalGroup()->members) : -1, portal.x, portal.z));
    if (!inside)
        for (const Member& m : group)
        {
            for (const auto& c : m.f.bot.chat()) MESSAGE(std::format("{} chat: {}", m.f.bot.entityId(), c.text));
            for (const auto& c : m.f.bot.messages()) MESSAGE(std::format("{} msg: {}", m.f.bot.entityId(), c));
            if (m.f.bot.portalGroup()) MESSAGE(std::format("{} countdown {:.1f} max {}", m.f.bot.entityId(), m.f.bot.portalGroup()->countdown, m.f.bot.portalGroup()->maxMembers));
        }
    REQUIRE(inside);
    for (Member& m : group) m.f.bot.setGoal(std::nullopt);
    const DungeonLayout* L = sim.server->layoutOf(lead.realm());
    REQUIRE(L);
    const DungeonRoom& hall = L->rooms[static_cast<size_t>(L->bossRoom)];
    const DungeonRoom::Door* entry = nullptr;
    for (const auto& d : hall.doors)
        if (d.used) entry = &d;
    REQUIRE(entry);
    glm::ivec3 inward{0}, side{0};
    switch (entry->dir)
    {
        case Orientation::North: inward = {0, 0, 1}, side = {1, 0, 0}; break;
        case Orientation::South: inward = {0, 0, -1}, side = {1, 0, 0}; break;
        case Orientation::East: inward = {-1, 0, 0}, side = {0, 0, 1}; break;
        case Orientation::West: inward = {1, 0, 0}, side = {0, 0, 1}; break;
    }
    for (size_t k = 0; k < group.size(); ++k)
    {
        const int across = static_cast<int>(k % 3) - 1, deep = 3 + static_cast<int>(k / 3);
        sim.server->debugTeleport(group[k].f.bot.entityId(), glm::vec3(entry->cell + inward * deep + side * across) + glm::vec3(0.5f, 0.05f, 0.5f));
    }
    REQUIRE(sim.run(20.0, [&]
    { return lead.encounter() && lead.encounter()->sealed && lead.encounter()->boss != 0; }));
    fillUp(sim, group);
    return lead.encounter()->boss;
}

void leave(Sim& sim, std::vector<Member>& group)
{
    for (Member& m : group) m.f.bot.stop();
    sim.run(1.0, []
    { return false; });
}

void configure(sim::GameServerConfig& cfg)
{
    cfg.dungeonPortal = "all";
    cfg.portalWindow = 3.0;
    cfg.exitWindow = 1.2;
    cfg.instanceLinger = 1.0;
    cfg.worldBosses = true; // risen by hand (debugRiseWorldBoss); their own timers are hours away
}

// One dungeon boss: the group at the dungeon's level (30 on Heroic).
Result dungeonBoss(Sim& sim, size_t i, bool heroic, int run)
{
    const DungeonDef& def = sim.content.value().dungeons.dungeons()[i];
    const int level = heroic ? 30 : def.level;
    auto group = makeGroup(sim, std::format("G{}{}", run, heroic ? "h" : "n"), level, 5, {portalOf(i).x - 3.0f, 20.5f});
    const net::NetId boss = enterBossRoom(sim, group, i, heroic);
    Result r = fight(sim, group, boss, 600.0);
    r.what = std::format("{}{}", def.name, heroic ? " (Heroic)" : "");
    r.level = level;
    leave(sim, group);
    return r;
}

// A world boss at 30 with `fighters` bots, risen and fought at its first place.
Result worldBoss(Sim& sim, const std::string& id, int fighters, int run)
{
    auto group = makeGroup(sim, std::format("W{}x", run), 30, fighters, {0.5f, 0.5f + 4.0f * static_cast<float>(run)});
    sim.server->debugRiseWorldBoss(id, 0.5);
    REQUIRE(sim.run(10.0, [&]
    { return sim.server->worldBossInfo(id).alive != 0; }));
    const auto info = sim.server->worldBossInfo(id);
    for (size_t k = 0; k < group.size(); ++k)
    {
        const float a = static_cast<float>(k) * 6.2832f / static_cast<float>(group.size());
        sim.server->debugTeleport(group[k].f.bot.entityId(), info.place + glm::vec3(std::cos(a) * 8.0f, 1.0f, std::sin(a) * 8.0f));
    }
    REQUIRE(sim.run(40.0, [&]
    {
        return std::all_of(group.begin(), group.end(), [&](const Member& m)
        { return sim.server->world().columnReadyAt(m.f.bot.position().x, m.f.bot.position().z); });
    }));
    sim.run(1.0, []
    { return false; });
    fillUp(sim, group);
    Result r = fight(sim, group, info.alive, 900.0);
    const CreatureDef* def = sim.content.value().combat.creature(id);
    r.what = std::format("{} ({} fighters)", def ? def->name : id, fighters);
    r.level = 30;
    // Its health as scaled for the fighters it counted.
    leave(sim, group);
    if (!r.won) // put it away for the next run
        if (const auto alive = sim.server->worldBossInfo(id).alive) sim.server->debugKill(alive, 0);
    sim.run(2.0, []
    { return false; });
    return r;
}

std::string row(const Result& r)
{
    return std::format("| {} | {} | {} | {} | {:.0f} s | {} | {:.0f} | {:.0f} | {:.0f} | {:.0f} |", r.what, r.level, r.fighters, r.won ? "won" : "**lost**", r.seconds,
        r.deaths, r.bossHealth, r.groupDps, r.healing, r.tankTaken);
}

} // namespace

TEST_CASE("Encounters: a group of five clears the Crypt's boss at level 6 (Stage 15 milestone 13, ENet)")
{
    Sim sim(27373, 1, configure);
    const auto& dungeons = sim.content.value().dungeons.dungeons();
    size_t crypt = dungeons.size();
    for (size_t i = 0; i < dungeons.size(); ++i)
        if (dungeons[i].id == "crypt") crypt = i;
    REQUIRE(crypt < dungeons.size());
    // About one fight in eight goes badly (of 600 watched, whatever the build): the group gets up to three.
    Result r;
    for (int run = 0; run < 3; ++run)
    {
        r = dungeonBoss(sim, crypt, false, run);
        MESSAGE(row(r));
        if (r.won && r.seconds <= 240.0 && r.deaths <= 2) break;
    }
    CHECK(r.won);
    CHECK(r.seconds >= 30.0);
    CHECK(r.seconds <= 240.0);
    CHECK(r.deaths <= 2);
}

TEST_CASE("Encounters: every dungeon boss, normal and Heroic, and the world bosses at 10 and 20 (Stage 15 milestone 13, ENet; run with --no-skip)" *
    doctest::skip())
{
    Sim sim(27374, 1, configure);
    // BQ_ENCOUNTER_ONLY=<dungeon or creature id> runs just that one, BQ_ENCOUNTER_RUNS=n each n times (tuning).
    const char* only = std::getenv("BQ_ENCOUNTER_ONLY");
    const int runs = std::clamp(std::getenv("BQ_ENCOUNTER_RUNS") ? std::atoi(std::getenv("BQ_ENCOUNTER_RUNS")) : 5, 1, 9);
    std::vector<std::vector<Result>> encounters; // each encounter's runs
    const auto& dungeons = sim.content.value().dungeons.dungeons();
    int run = 0;
    for (size_t i = 0; i < dungeons.size(); ++i)
        for (bool heroic : {false, true})
        {
            if (only && dungeons[i].id != only) continue;
            encounters.emplace_back();
            for (int k = 0; k < runs; ++k)
            {
                encounters.back().push_back(dungeonBoss(sim, i, heroic, run++));
                MESSAGE(row(encounters.back().back()));
            }
        }
    for (const CreatureDef& c : sim.content.value().combat.creatures())
        if (c.worldBoss && (!only || c.id == only))
            for (int n : {10, 20})
            {
                encounters.emplace_back();
                for (int k = 0; k < runs; ++k)
                {
                    encounters.back().push_back(worldBoss(sim, c.id, n, run++));
                    MESSAGE(row(encounters.back().back()));
                }
            }

    // Each encounter: wins out of its runs, the median time and deaths of its wins and losses alike.
    struct Summary
    {
        Result median;
        int wins = 0, runs = 0;
    };
    std::vector<Summary> summaries;
    for (const auto& rs : encounters)
    {
        Summary sm{rs.front(), 0, static_cast<int>(rs.size())};
        std::vector<double> secs, deaths, dps, heal, taken;
        for (const Result& r : rs)
        {
            sm.wins += r.won ? 1 : 0;
            secs.push_back(r.seconds), deaths.push_back(r.deaths), dps.push_back(r.groupDps), heal.push_back(r.healing), taken.push_back(r.tankTaken);
            sm.median.bossHealth = std::max(sm.median.bossHealth, r.bossHealth);
        }
        auto mid = [](std::vector<double> v)
        {
            std::sort(v.begin(), v.end());
            return v[v.size() / 2];
        };
        sm.median.won = sm.wins * 2 > sm.runs;
        sm.median.seconds = mid(secs);
        sm.median.deaths = static_cast<int>(mid(deaths));
        sm.median.groupDps = mid(dps), sm.median.healing = mid(heal), sm.median.tankTaken = mid(taken);
        summaries.push_back(sm);
    }

    std::filesystem::create_directories("cache/logs");
    std::ofstream out("cache/logs/balance_stage15.md");
    out << "# Encounter balance (Stage 15 milestone 13)\n\n"
           "Groups of bots against each boss: a tank and a healer per five, the rest damage dealers, with talents and\n"
           "gear of the level's metal; a raid of parties past five. Each encounter is fought "
        << runs
        << " times: the medians, and wins of the runs. Written by\n"
           "`Tests.exe -tc=\"Encounters: every*\" --no-skip` (`test_encounters.cpp`; docs/DUNGEONS.md#balance).\n\n"
           "| Encounter | Level | Fighters | Wins | Time | Deaths | Boss health | Group damage/s | Healing/s | Tank takes/s |\n"
           "|---|---|---|---|---|---|---|---|---|---|\n";
    for (const Summary& sm : summaries)
    {
        const Result& r = sm.median;
        out << std::format("| {} | {} | {} | {} of {} | {:.0f} s | {} | {:.0f} | {:.0f} | {:.0f} | {:.0f} |\n", r.what, r.level, r.fighters, sm.wins, sm.runs, r.seconds, r.deaths,
            r.bossHealth, r.groupDps, r.healing, r.tankTaken);
    }
    out << "\n## Every run\n\n| Encounter | Level | Fighters | Result | Time | Deaths | Boss health | Group damage/s | Healing/s | Tank takes/s |\n"
           "|---|---|---|---|---|---|---|---|---|---|\n";
    for (const auto& rs : encounters)
        for (const Result& r : rs) out << row(r) << "\n";

    // The bands (docs/DUNGEONS.md#balance): most runs won; a dungeon boss in 1-4 minutes (Heroic
    // 1-5: harder by its mechanics, not by length), a world boss in 2-10; at most two deaths in
    // five, a quarter of a raid.
    for (const Summary& sm : summaries)
    {
        const Result& r = sm.median;
        CAPTURE(r.what);
        CHECK(r.won);
        const bool world = r.fighters > 5;
        const bool heroic = r.what.find("(Heroic)") != std::string::npos;
        CHECK(r.seconds >= (world ? 120.0 : 60.0));
        CHECK(r.seconds <= (world ? 600.0 : heroic ? 300.0 :
                                                     240.0));
        CHECK(r.deaths <= std::max(2, r.fighters / 4));
    }
}
