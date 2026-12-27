// GameServer, Stage 4 combat: combatants (players and creatures), the hit pipeline, statuses,
// death and respawn, training dummies and brutes, and combat replication. See docs/COMBAT.md.
#include "bq/sim/GameServer.h"

#include "bq/core/Clock.h"
#include "bq/core/FrameWatch.h"
#include "bq/core/Log.h"
#include "bq/items/Crafting.h"
#include "bq/script/ScriptHost.h"
#include "bq/world/Water.h"
#include "bq/worldgen/Noise.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace bq::sim
{

namespace
{

constexpr double kPi = 3.14159265358979323846;

double stat(const StatMap& s, const char* k, double def = 0.0)
{
    auto it = s.find(k);
    return it == s.end() ? def : it->second;
}

float yawTowards(const glm::vec3& from, const glm::vec3& to) { return std::atan2(to.x - from.x, -(to.z - from.z)); }

} // namespace

// ---- Combatant --------------------------------------------------------------------------------

u8 Combatant::healthByte() const
{
    if (vitals.maxHealth <= 0.0 || vitals.health <= 0.0) return 0;
    return static_cast<u8>(std::clamp(std::ceil(vitals.health / vitals.maxHealth * 255.0), 1.0, 255.0));
}

u8 Combatant::stateBits(double now) const
{
    u8 s = 0;
    if (castAbility != 0 && now < castEnd) s |= net::kStateCasting;
    if (blocking) s |= net::kStateBlocking;
    if (dodging) s |= net::kStateDodging;
    if (statuses.stunned()) s |= net::kStateStunned;
    if (!alive()) s |= net::kStateDead;
    if (inCombat(now)) s |= net::kStateInCombat;
    if (exhausted) s |= net::kStateExhausted;
    return s;
}

// ---- lifecycle --------------------------------------------------------------------------------

entt::entity GameServer::addCombatant(net::NetId id, bool isPlayer, u32 realmId)
{
    const entt::entity e = m_reg.create();
    Combatant& c = m_reg.emplace<Combatant>(e);
    c.id = id;
    c.isPlayer = isPlayer;
    c.realm = realmId;
    m_combatIds[id] = e;
    return e;
}

entt::entity GameServer::entityOf(net::NetId id) const
{
    auto it = m_combatIds.find(id);
    return it == m_combatIds.end() ? entt::null : it->second;
}

const Combatant* GameServer::combatantOf(net::NetId id) const { return const_cast<GameServer*>(this)->combatantOf(id); }
Combatant* GameServer::combatantOf(net::NetId id)
{
    const entt::entity e = entityOf(id);
    return e == entt::null ? nullptr : m_reg.try_get<Combatant>(e);
}

void GameServer::removeCombatant(net::NetId id)
{
    const entt::entity e = entityOf(id);
    if (e == entt::null) return;
    m_reg.destroy(e);
    m_combatIds.erase(id);
}

std::vector<net::NetId> GameServer::creatures() const
{
    std::vector<net::NetId> out;
    for (auto [e, c, cr] : m_reg.view<const Combatant, const Creature>().each()) out.push_back(c.id);
    std::sort(out.begin(), out.end());
    return out;
}

net::NetId GameServer::spawnCreature(const std::string& creatureId, const glm::vec3& position, float yaw, u32 realmId, int group)
{
    const CreatureDef* def = m_content.combat.creature(creatureId);
    if (!def || !m_realms.contains(realmId)) return 0;
    const net::NetId id = spawnCreatureAt(realm(realmId), *def, position, yaw, -1);
    if (Creature* cr = m_reg.try_get<Creature>(entityOf(id))) cr->group = group;
    return id;
}

net::NetId GameServer::spawnCreatureAt(Realm& r, const CreatureDef& def, const glm::vec3& position, float yaw, int spawner)
{
    net::NetId id;
    do
    {
        id = m_nextEntity++;
        if (m_nextEntity == 0) m_nextEntity = 1;
    } while (id == 0 || m_byEntity.contains(id) || m_combatIds.contains(id));
    const entt::entity e = addCombatant(id, false, r.id);
    Combatant& c = m_reg.get<Combatant>(e);
    c.position = position;
    c.yaw = yaw;
    c.size = def.size;
    c.level = def.level;
    c.faction = m_content.factions.index(def.faction); // Stage 11 (docs/FACTIONS.md)
    c.npc = def.npc;
    c.guard = def.guard;
    c.baseStats = {{"max_health", def.health}, {"armor", def.armor}, {"ward", def.ward}, {"damage", def.damage},
        {"max_stamina", 0.0}, {"max_mana", 0.0}, {"crit_chance", 0.0}, {"move_speed", 1.0},
        {"spell_power", def.spellPower}, {"healing_power", def.healingPower}};
    if (r.heroic) // Stage 15: raised to level 30, its stats along the level, and more health (docs/DUNGEONS.md#heroic)
    {
        const double k = std::max(1.0, static_cast<double>(kHeroicLevel) / std::max(1, def.level));
        c.level = std::max(def.level, kHeroicLevel);
        c.baseStats["max_health"] = def.health * k * kHeroicHealth;
        c.baseStats["armor"] = def.armor * k;
        c.baseStats["ward"] = def.ward * k;
        c.baseStats["damage_done"] = k - 1.0; // every blow and spell, fixed ability power included
    }
    refreshCombatStats(c, nullptr);
    c.vitals.health = c.vitals.maxHealth;
    Creature& cr = m_reg.emplace<Creature>(e);
    cr.def = &def;
    cr.home = position;
    cr.homeYaw = yaw;
    cr.body.position = position;
    cr.spawner = spawner;
    cr.nextAttack = m_now + 1.0;
    cr.lastCloser = m_now;
    cr.instance = r.id;
    cr.nextPatrol = m_now + 1.0 + static_cast<double>(rollCount(0, 3000)) / 1000.0;
    return id;
}

std::optional<glm::vec3> GameServer::findClearSpawnSpot(const Realm& r, const glm::vec3& desired, const glm::vec3& anchor,
    const CharacterParams& params) const
{
    const VoxelCollision collision(*r.world, &m_content.blockRegistry);
    const DungeonLayout* layout = r.dungeonGen ? &r.dungeonGen->layout() : nullptr;

    auto trySpot = [&](const glm::vec3& p, bool requireFloor) -> bool
    {
        if (!r.world->columnReadyAt(p.x, p.z)) return false;
        if (layout && layout->roomAt(p) < 0) return false;
        if (collision.overlapsSolid(characterBox(p, params))) return false;
        if (requireFloor && !collision.groundHeightAt(p.x, p.z, p.y + 0.25f, 3.0f)) return false;
        return true;
    };

    auto search = [&](bool requireFloor) -> std::optional<glm::vec3>
    {
        for (float dy : {0.0f, 1.0f})
        {
            const glm::vec3 p = desired + glm::vec3(0.0f, dy, 0.0f);
            if (trySpot(p, requireFloor)) return p;
        }
        if (glm::length(desired - anchor) > 0.05f)
        {
            for (float t : {0.75f, 0.5f, 0.25f, 0.0f})
                for (float dy : {0.0f, 1.0f})
                {
                    const glm::vec3 p = glm::mix(anchor, desired, t) + glm::vec3(0.0f, dy, 0.0f);
                    if (trySpot(p, requireFloor)) return p;
                }
        }
        for (float radius : {0.75f, 1.5f, 2.25f, 3.0f})
            for (int k = 0; k < 8; ++k)
            {
                const float a = static_cast<float>(k) * static_cast<float>(kPi * 0.25);
                const glm::vec3 offset(std::cos(a) * radius, 0.0f, std::sin(a) * radius);
                for (float dy : {0.0f, 1.0f, -1.0f})
                {
                    const glm::vec3 p = anchor + offset + glm::vec3(0.0f, dy, 0.0f);
                    if (trySpot(p, requireFloor)) return p;
                }
            }
        return std::nullopt;
    };

    if (auto spot = search(true)) return spot;
    return search(false);
}

// ---- stats ------------------------------------------------------------------------------------

void GameServer::refreshCombatStats(Combatant& c, Player* p)
{
    c.stats = c.baseStats;
    c.statuses.modify(c.stats);
    c.stats["move_speed"] = std::clamp(stat(c.stats, "move_speed", 1.0), 0.0, 3.0);
    c.stats["sprint_cost"] = std::clamp(stat(c.stats, "sprint_cost", 1.0), 0.1, 3.0);
    c.stats["climb_cost"] = std::clamp(stat(c.stats, "climb_cost", 1.0), 0.1, 3.0);
    applyMaxima(c.vitals, c.stats);
    c.statsVersion = c.statuses.version();
    if (p)
    {
        // Movement follows final stats (a slow slows prediction too: the client gets PlayerStats).
        p->params = scaledParams(m_simCfg.params, static_cast<float>(c.stats["move_speed"]), static_cast<float>(stat(c.stats, "jump_power", 1.0)));
        net::PlayerStats ps;
        for (const auto& [k, v] : c.stats) ps.stats[k] = static_cast<f32>(v);
        m_host.send(p->clientId, net::Channel::Control, net::encode(ps), true);
    }
}

// ---- the hit pipeline -------------------------------------------------------------------------

std::optional<HitResult> GameServer::applyHit(net::NetId srcId, net::NetId dstId, const HitSpec& spec)
{
    Combatant* dst = combatantOf(dstId);
    if (!dst || !dst->alive()) return std::nullopt;
    Combatant* src = srcId ? combatantOf(srcId) : nullptr;
    if (src && src->realm != dst->realm) return std::nullopt; // realms never touch
    if (src && srcId != dstId && (hostile(*src, *dst) == spec.heal)) return std::nullopt; // heal allies, hurt enemies
    if (src && !src->isPlayer && dst->isPlayer && !spec.heal && (m_noAggro || noAggroFlagsAt(src->realm, src->position).noAggro))
        return std::nullopt;
    Creature* dstCreature = m_reg.try_get<Creature>(entityOf(dstId));
    if (dstCreature && !spec.heal && (dstCreature->evading || noAggroFlagsAt(dst->realm, dst->position).nonAttackable))
    {
        m_combatEvents.push_back({srcId, dstId, spec.what, static_cast<u8>(HitKind::Immune), 0.0f});
        return HitResult{0.0, HitKind::Immune};
    }

    HitInput in;
    in.power = spec.power;
    in.coeff = spec.coeff;
    in.type = spec.type;
    in.heal = spec.heal;
    if (src)
    {
        in.attackerLevel = src->level;
        in.attackerStat = spec.heal ? stat(src->stats, "healing_power") : spec.type == DamageType::Physical ? stat(src->stats, "damage") :
                                                                                                              stat(src->stats, "spell_power");
        in.critChance = stat(src->stats, "crit_chance");
        in.damageDoneMult = std::max(0.0, 1.0 + stat(src->stats, "damage_done"));
    }
    in.roll = static_cast<double>(rollCount(0, 9999)) / 10000.0;
    in.resist = spec.type == DamageType::Physical ? stat(dst->stats, "armor") : stat(dst->stats, "ward");
    in.damageTakenMult = std::max(0.0, 1.0 + stat(dst->stats, "damage_taken"));
    in.invulnerable = dst->dodging || dst->statuses.invulnerable();
    if (spec.canBlock && dst->blocking && src && insideBlockArc(dst->position, dst->yaw, src->position) && dst->vitals.stamina > 0.0)
    {
        in.blocked = true;
        in.blockPower = std::clamp(stat(dst->stats, "block_power", 0.4), 0.0, 0.9);
    }
    HitResult r = spec.exact ? HitResult{in.invulnerable ? 0.0 : spec.power, in.invulnerable ? HitKind::Immune : HitKind::Hit} : computeHit(in);

    if (spec.heal)
    {
        const double before = dst->vitals.health;
        dst->vitals.health = std::min(dst->vitals.maxHealth, dst->vitals.health + r.amount);
        m_combatEvents.push_back({srcId, dstId, spec.what, static_cast<u8>(r.kind), static_cast<f32>(dst->vitals.health - before)});
        if (src && srcId != dstId) worldBossContact(srcId, dstId, true); // Stage 15: healing a fighter is world boss credit
        // Healing someone in a fight puts you in it (creatures will come for healers in Stage 5).
        if (src && dst->inCombat(m_now)) src->lastHostile = m_now;
        return r;
    }

    if (in.blocked) dst->vitals.stamina = std::max(0.0, dst->vitals.stamina - kBlockStaminaPerHit);
    // Status scripts may change the blow (a ward that halves it, a mark that makes it hurt more).
    if (r.amount > 0.0)
    {
        r.amount = statusDamageHooks(srcId, dstId, r.amount, spec.type, spec.fromStatus);
        dst = combatantOf(dstId);
        if (!dst || !dst->alive()) return r;
    }
    double amount = r.amount;
    if (amount > 0.0)
    {
        const double left = dst->statuses.absorb(amount);
        if (left < amount && left <= 0.0) r.kind = HitKind::Absorbed;
        amount = left;
    }
    dst->vitals.health = std::max(0.0, dst->vitals.health - amount);
    dst->lastHostile = m_now;
    // Stage 14: a blow that lands ends hiding, for both sides.
    if (r.kind != HitKind::Dodged && r.kind != HitKind::Immune)
    {
        breakHidden(dstId);
        if (src && srcId != dstId) breakHidden(srcId);
        dst = combatantOf(dstId);
        if (!dst) return r;
    }
    if (amount > 0.0 && dst->isPlayer)
        if (Player* hit = playerByEntity(dstId); hit && hit->cast.ability && hit->cast.ability->breakOnDamage)
        { // Stage 10: recall and anything like it stops when you're hurt
            Caster cs = casterFor(*hit);
            interruptCast(cs, "Interrupted: you were hit");
        }
    if (src) src->lastHostile = m_now;
    m_combatEvents.push_back({srcId, dstId, spec.what, static_cast<u8>(r.kind), static_cast<f32>(r.amount)});

    // Gear, affix and set bonus scripts react to damage their wearer deals (Lifedrinker).
    if (src && src->isPlayer && !spec.fromStatus && r.amount > 0.0 && m_scripts)
        if (Player* sp = playerByEntity(srcId))
        {
            const ItemDatabase& db = m_content.items;
            const script::ScriptTable ctx{{"player", static_cast<double>(srcId)}, {"target", static_cast<double>(dstId)}};
            std::vector<std::string> scripts;
            for (const GearInstance* gi : sp->inv.equipped())
            {
                if (const GearDef* gd = db.gear(gi->gear); gd && !gd->script.empty()) scripts.push_back(gd->script);
                for (const auto& af : gi->affixes)
                    if (const AffixDef* ad = db.affix(af); ad && !ad->script.empty()) scripts.push_back(ad->script);
            }
            for (const auto& [set, bonus] : activeSetBonuses(sp->inv, db)) // Stage 14 milestone 11
                if (!bonus->script.empty()) scripts.push_back(bonus->script);
            for (const auto& s : scripts)
                if (m_scripts->hasHook(s, "onDamageDealt"))
                {
                    std::map<std::string, double> v{{"amount", r.amount}};
                    m_scripts->callHook(s, "onDamageDealt", ctx, v);
                }
            dst = combatantOf(dstId);
            if (!dst) return r;
        }
    // Reflect (Riposte, Retribution): direct hits bounce part of their damage back.
    if (src && !spec.fromStatus && srcId != dstId && r.amount > 0.0)
        if (const double frac = dst->statuses.reflect(); frac > 0.0)
        {
            HitSpec back;
            back.power = r.amount * frac;
            back.type = DamageType::Magic;
            back.canBlock = false;
            back.fromStatus = true; // no ping-pong
            for (const auto& a : dst->statuses.active())
                if (a.def->reflect > 0.0) back.what = ItemDatabase::hashId(a.def->id);
            applyHit(dstId, srcId, back);
            dst = combatantOf(dstId); // (the registry may not move, but keep the pointer honest)
            if (!dst) return r;
        }
    if (src && srcId != dstId && r.amount > 0.0) worldBossContact(srcId, dstId, false); // Stage 15: world boss credit
    if (srcId != dstId && r.amount > 0.0 && !spec.fromStatus) // Stage 15: a blow knocks a rider off, and a rider who attacks gets off
    {
        dismountEntity(dstId, "You were knocked from your mount");
        if (srcId) dismountEntity(srcId, nullptr);
        dst = combatantOf(dstId);
        if (!dst) return r;
    }
    if (dstCreature && srcId)
    {
        dstCreature->threat[srcId] += std::max(1.0, r.amount) * spec.threat;
        if (src && srcId != dstId && (src->isPlayer || src->guard || dst->guard) && !dstCreature->def->dummy)
            creatureAggro(*dst, *dstCreature, srcId); // Stage 11: a guard's blow starts a fight too, and a guard fights back
        if (r.amount > 0.0) creatureHook(*dst, *dstCreature, "onDamaged", {{"source", static_cast<double>(srcId)}, {"amount", r.amount}});
        dst = combatantOf(dstId);
        if (!dst) return r;
        if (dstCreature->def->dummy)
        {
            dst->vitals.health = std::max(1.0, dst->vitals.health); // dummies never die
            if (r.amount > 0.0 && !spec.fromStatus && playerByEntity(srcId))
                m_events.emit(GameEvent::OnDummyHit, {{"player", static_cast<double>(srcId)}, {"creature", dstCreature->def->id}});
        }
    }
    // A duel ends at 1 health: nobody dies in one (Stage 6A, docs/SOCIAL.md).
    if (!dst->alive() && src && srcId != dstId && dst->isPlayer && src->isPlayer && dueling(srcId, dstId))
    {
        dst->vitals.health = 1.0;
        Player* winner = playerByEntity(srcId);
        if (Player* loser = playerByEntity(dstId)) endDuel(*loser, winner ? winner->name : std::string(), loser->name + " yields");
        return r;
    }
    if (!dst->alive()) killCombatant(dstId, srcId, spec.cause);
    return r;
}

bool GameServer::applyStatus(net::NetId dstId, const StatusDef& def, net::NetId casterId)
{
    Combatant* dst = combatantOf(dstId);
    if (!dst || !dst->alive()) return false;
    const Combatant* caster = casterId ? combatantOf(casterId) : nullptr;
    double power = 0.0;
    int level = 1;
    if (caster)
    {
        level = caster->level;
        power = def.tickHeals || def.absorb + def.absorbCoeff > 0.0 ? stat(caster->stats, "healing_power") + stat(caster->stats, "spell_power") : def.tickType == DamageType::Physical ? stat(caster->stats, "damage") :
                                                                                                                                                                                         stat(caster->stats, "spell_power");
    }
    if (def.harmful && dst->statuses.invulnerable()) return false;
    const bool refreshed = std::any_of(dst->statuses.active().begin(), dst->statuses.active().end(), [&](const ActiveStatus& a)
    { return a.def == &def && (def.stacking != StatusDef::Stacking::PerCaster || a.caster == casterId); });
    const double scale = ticksDamage(def) ? dotDurationScale(dst->stats) : 1.0; // dot_resist
    if (!dst->statuses.apply(def, casterId, power, level, scale)) return false;
    if (!def.script.empty())
        for (const ActiveStatus& a : dst->statuses.active())
            if (a.def == &def && (def.stacking != StatusDef::Stacking::PerCaster || a.caster == casterId))
            {
                const ActiveStatus copy = a; // the hook may change the set
                statusHook(dstId, copy, "onApply", {{"refreshed", refreshed ? 1.0 : 0.0}});
                break;
            }
    return true;
}

void GameServer::statusHook(net::NetId bearer, const ActiveStatus& a, const char* hook, const script::ScriptTable& extra,
    std::map<std::string, double>* values)
{
    if (!m_scripts || !a.def || a.def->script.empty() || !m_scripts->hasHook(a.def->script, hook)) return;
    if (m_statusHookDepth >= 4) // a status applying a status applying ...: stop there
    {
        BQ_LOG_WARN("lua", "status {}: {} not run, hooks nested 4 deep", a.def->id, hook);
        return;
    }
    script::ScriptTable ctx{{"bearer", static_cast<double>(bearer)}, {"caster", static_cast<double>(a.caster)}, {"status", a.def->id},
        {"stacks", static_cast<double>(a.stacks)}, {"remaining", std::max(0.0, a.remaining)}};
    for (const auto& [k, v] : extra) ctx[k] = v;
    std::map<std::string, double> none;
    ++m_statusHookDepth;
    m_scripts->callHook(a.def->script, hook, ctx, values ? *values : none);
    --m_statusHookDepth;
}

void GameServer::statusesEnded(net::NetId bearer, const std::vector<ActiveStatus>& gone, const char* reason)
{
    for (const ActiveStatus& a : gone)
    {
        if (a.def && !a.def->script.empty()) m_endedStatuses.push_back({bearer, a, reason});
        // Stage 14: an ability that hides you is ready again only its cooldown after you're seen.
        if (a.def && a.def->hidden)
            if (Player* p = playerByEntity(bearer))
                for (const AbilityDef* ab : p->known)
                    if (ab->cooldown > 0.0 && std::find(ab->selfStatuses.begin(), ab->selfStatuses.end(), a.def->id) != ab->selfStatuses.end())
                    {
                        double& until = p->cooldownUntil[ab];
                        until = std::max(until, m_now + ab->cooldown * talentModOf(bearer, *ab).cooldown);
                        p->characterSent = false;
                    }
    }
}

void GameServer::breakHidden(net::NetId id)
{
    Combatant* c = combatantOf(id);
    if (!c || !c->statuses.hidden()) return;
    std::vector<std::string> ids;
    for (const ActiveStatus& a : c->statuses.active())
        if (a.def->hidden) ids.push_back(a.def->id);
    std::vector<ActiveStatus> gone;
    for (const auto& s : ids) c->statuses.remove(s, 0, &gone);
    statusesEnded(id, gone, "broken");
}

size_t GameServer::purgeStatuses(Combatant& c, bool harmful, const char* reason)
{
    std::vector<ActiveStatus> gone;
    const size_t n = c.statuses.purge(harmful, &gone);
    statusesEnded(c.id, gone, reason);
    return n;
}

void GameServer::flushEndedStatuses()
{
    // A hook may end more statuses (bq.removeStatus): those run in the same flush, a few rounds at most.
    for (int round = 0; round < 4 && !m_endedStatuses.empty(); ++round)
    {
        std::vector<EndedStatus> now;
        now.swap(m_endedStatuses);
        for (const auto& e : now) statusHook(e.bearer, e.status, "onExpire", {{"reason", std::string(e.reason)}});
    }
    m_endedStatuses.clear();
}

double GameServer::statusDamageHooks(net::NetId src, net::NetId dst, double amount, DamageType type, bool overTime)
{
    if (!m_scripts || amount <= 0.0) return amount;
    const std::string kind = type == DamageType::Physical ? "physical" : "magic";
    auto run = [&](net::NetId bearer, net::NetId other, const char* hook)
    {
        const Combatant* c = bearer ? combatantOf(bearer) : nullptr;
        if (!c) return;
        std::vector<ActiveStatus> scripted; // copies: a hook may change the set
        for (const ActiveStatus& a : c->statuses.active())
            if (!a.def->script.empty() && m_scripts->hasHook(a.def->script, hook)) scripted.push_back(a);
        for (const ActiveStatus& a : scripted)
        {
            std::map<std::string, double> v{{"amount", amount}};
            statusHook(bearer, a, hook, {{"other", static_cast<double>(other)}, {"type", kind}, {"over_time", overTime ? 1.0 : 0.0}}, &v);
            if (auto it = v.find("amount"); it != v.end() && std::isfinite(it->second)) amount = std::max(0.0, it->second);
        }
    };
    if (src != dst) run(src, dst, "onDamageDealt");
    run(dst, src, "onDamageTaken");
    // Stage 14 milestone 11: keystone talents of the players on either side.
    auto keystones = [&](net::NetId who, net::NetId other, const char* hook)
    {
        const Player* p = who ? playerByEntity(who) : nullptr;
        if (!p) return;
        const auto list = p->keystones; // a copy: a hook may change the player
        for (const auto& [t, rank] : list)
        {
            if (amount <= 0.0 || !m_scripts->hasHook(t->script, hook)) continue;
            std::map<std::string, double> v{{"amount", amount}};
            const script::ScriptTable ctx{{"player", static_cast<double>(who)}, {"other", static_cast<double>(other)}, {"type", kind},
                {"over_time", overTime ? 1.0 : 0.0}, {"talent", t->id}, {"rank", static_cast<double>(rank)}};
            m_scripts->callHook(t->script, hook, ctx, v);
            if (auto it = v.find("amount"); it != v.end() && std::isfinite(it->second)) amount = std::max(0.0, it->second);
        }
    };
    if (src != dst) keystones(src, dst, "onDamageDealt");
    keystones(dst, src, "onDamageTaken");
    return amount;
}

void GameServer::killCombatant(net::NetId victimId, net::NetId killerId, const char* cause)
{
    if (!cause) cause = "";
    Combatant* v = combatantOf(victimId);
    if (!v) return;
    v->vitals.health = 0.0;
    v->diedAt = m_now;
    v->castAbility = 0;
    purgeStatuses(*v, true, "died");
    purgeStatuses(*v, false, "died");
    const glm::vec3 at = v->position;
    const u32 realmId = v->realm;
    if (v->isPlayer)
    {
        if (auto it = m_byEntity.find(victimId); it != m_byEntity.end())
            if (auto p = m_players.find(it->second); p != m_players.end())
            {
                cancelGather(p->second, "You died");
                wearOnDeath(p->second);
                const std::string how = std::string_view(cause) == "drowned" ? "You drowned" :
                    std::string_view(cause) == "lava"                        ? "You burned in lava" :
                                                                               "You died";
                message(p->second, how + ". Respawning in " + std::to_string(static_cast<int>(kPlayerRespawnSeconds)) + " s (or press Respawn).");
            }
        m_events.emit(GameEvent::OnPlayerDied, {{"player", static_cast<double>(victimId)}, {"killer", static_cast<double>(killerId)}, {"cause", std::string(cause)}});
        return;
    }
    Creature* cr = m_reg.try_get<Creature>(entityOf(victimId));
    if (!cr) return;
    if (cr->cast.ability)
    {
        Caster cs = casterFor(*v, *cr);
        interruptCast(cs, "");
    }
    creatureHook(*v, *cr, "onDeath", {{"killer", static_cast<double>(killerId)}});
    // Credit: the killer if it's a player, else whoever did the most damage.
    net::NetId credit = 0;
    if (const Combatant* k = combatantOf(killerId); k && k->isPlayer) credit = killerId;
    double best = 0.0;
    if (!credit)
        for (const auto& [id, t] : cr->threat)
            if (const Combatant* c = combatantOf(id); c && c->isPlayer && t > best)
            {
                best = t;
                credit = id;
            }
    // XP and quest kills for the killer and everyone else who fought it nearby.
    std::vector<net::NetId> earners;
    if (credit) earners.push_back(credit);
    for (const auto& [id, t] : cr->threat)
        if (id != credit) earners.push_back(id);
    const size_t foughtCount = earners.size(); // the rest are party members who didn't fight
    // Party members near the kill share it (Stage 6A), whether or not they landed a hit.
    for (size_t i = 0, n = earners.size(); i < n; ++i)
        if (Player* p = playerByEntity(earners[i]))
            for (Player* m : partyMembersNear(*p, 40.0f))
                if (std::find(earners.begin(), earners.end(), m->id) == earners.end()) earners.push_back(m->id);
    std::vector<Player*> sharers, fought, partyOnly;
    for (size_t i = 0; i < earners.size(); ++i)
        if (Player* p = playerByEntity(earners[i]); p && p->realm == realmId && glm::length(p->sim.state.position - at) < 60.0f)
        {
            sharers.push_back(p);
            (i < foughtCount ? fought : partyOnly).push_back(p);
        }
    if (cr->def->xp > 0)
        for (Player* p : sharers) grantXp(*p, cr->def->xp);
    reputationForKill(sharers, *cr->def); // Stage 11 (docs/FACTIONS.md#reputation)
    questKill(fought, partyOnly, playerByEntity(credit), *cr->def);
    { // Stage 15: achievements count the kill for everyone who shares it
        std::vector<std::string> tags;
        if (cr->def->rare) tags.emplace_back("rare");
        if (cr->def->boss) tags.emplace_back("boss");
        if (cr->def->elite) tags.emplace_back("elite");
        if (cr->def->worldBoss) tags.emplace_back("world_boss");
        achieveAll(sharers, "kill", cr->def->id, tags);
    }
    const LootTable* lootTable = cr->def->loot.empty() ? nullptr : m_content.items.lootTable(cr->def->loot);
    cr->personal.clear();
    if (lootTable)
    {
        cr->loot = rollLootPool(*lootTable);
        cr->lootOwner = credit;
        cr->lootedAt = -1.0;
    }
    if (cr->def->rare) onRareKilled(*cr->def, *cr, credit); // Stage 15
    if (cr->def->worldBoss) onWorldBossKilled(*cr->def, *cr, at, realmId); // Stage 15: a roll each for everyone credited
    else partyLoot(*cr, lootTable, credit, realmId, at);    // Stage 15: Personal pools, or Group's split and loot box
    m_events.emit(GameEvent::OnCreatureKilled, {{"player", static_cast<double>(credit)}, {"creature", cr->def->id}, {"x", static_cast<double>(at.x)}, {"y", static_cast<double>(at.y)}, {"z", static_cast<double>(at.z)}});
    auto& spawners = realm(realmId).spawners;
    if (Realm& r = realm(realmId); r.dungeonGen) onDungeonCreatureKilled(r, victimId, *cr);
    if (cr->spawner >= 0 && static_cast<size_t>(cr->spawner) < spawners.size())
    {
        auto& sp = spawners[static_cast<size_t>(cr->spawner)];
        sp.current = 0;
        const double respawn = sp.respawnSeconds >= 0.0 ? sp.respawnSeconds : cr->def->respawnSeconds;
        if (respawn <= 0.0) sp.spent = true;
        sp.respawnAt = m_now + respawn * m_cfg.timerScale;
    }
    // The body stays briefly (dead state) so clients see the kill, then despawns (tickCombat).
}

void GameServer::respawnPlayer(Player& p)
{
    Combatant* c = combatantOf(p.id);
    if (!c) return;
    c->vitals.health = c->vitals.maxHealth;
    c->vitals.stamina = c->vitals.maxStamina;
    c->vitals.mana = c->vitals.maxMana;
    c->diedAt = -1.0;
    c->lastHostile = -1e9;
    c->nextContactDamage = -1e9;
    auto& s = p.sim.state;
    s = {};
    // Stage 10: the overworld sends you back to where you bound (an inn or temple); dungeons keep
    // their entrance.
    s.position = p.realm == kOverworld && p.bind.set ? p.bind.pos : realmSpawn(realmOf(p));
    p.settled = false;
    p.sim.resetInputs(p.sim.lastAppliedSeq());
    c->history.clear();
    m_host.send(p.clientId, net::Channel::Control, net::encode(net::ServerCorrection{s.position, p.sim.lastAppliedSeq()}));
}

// ---- per tick ---------------------------------------------------------------------------------

void GameServer::tickCombat(double now, u32 tick)
{
    const double dt = 1.0 / static_cast<double>(std::max<u32>(1, m_cfg.host.tickRate));
    m_tick = tick;
    m_pathBudget = kPathsPerTick;
    m_pathWork = 0;
    auto lap = Clock::now();
    auto mark = [&](SimPart part) // the load test's sim split, inside "combat"
    {
        const auto t = Clock::now();
        m_simParts[static_cast<size_t>(part)] += std::chrono::duration<double, std::milli>(t - lap).count();
        lap = t;
        FrameWatch::step(part == SimPart::CombatStatuses ? "combat" : kSimPartNames[static_cast<size_t>(part) + 1]);
    };
    BQ_FRAME_SECTION(kSimPartNames[static_cast<size_t>(SimPart::CombatSpawning)]);
    if (m_cfg.combatArena && !m_arenaPlaced) placeCombatArena();
    if (tick % 10 == 0) activatePoiSpawners();
    if (tick % 10 == 5)
    {
        BQ_FRAME_SECTION("spawning: wanderers");
        tickWanderers(now);
    }
    mark(SimPart::CombatSpawning);
    // The day and night clock starts with the first tick; clients hear it now and then.
    if (m_clockAt < 0.0) m_clockAt = now;
    if (now >= m_nextTimeSync)
    {
        m_nextTimeSync = now + 60.0;
        for (const auto& [clientId, _] : m_players) sendWorldTime(clientId);
    }

    // Players: position, stance and stamina from their simulation.
    for (auto& [_, p] : m_players)
    {
        Combatant* c = combatantOf(p.id);
        if (!c) continue;
        c->position = p.sim.state.position;
        c->yaw = p.sim.yaw;
        c->blocking = c->alive() && p.sim.blocking();
        c->dodging = c->alive() && p.sim.dodging();
        // Dodges the simulation started since last tick cost stamina (it only starts one when allowed).
        while (p.dodgesCharged < p.sim.dodgesStarted())
        {
            c->vitals.stamina = std::max(0.0, c->vitals.stamina - kDodgeStaminaCost);
            ++p.dodgesCharged;
        }
        tickMoveStamina(p, *c, dt);
        if (c->statsVersion != c->statuses.version()) refreshCombatStats(*c, &p);
        tickBreath(p, *c, dt);
        if (!c->alive() && c->diedAt >= 0.0 && now - c->diedAt >= kPlayerRespawnSeconds) respawnPlayer(p);
    }
    mark(SimPart::CombatPlayers);

    // Creatures: think and move.
    m_playerSpots.clear();
    for (const auto& [_, p] : m_players) m_playerSpots.push_back({p.sim.state.position, p.realm, p.id});
    for (auto [e, c, cr] : m_reg.view<Combatant, Creature>().each())
    {
        if (c.statsVersion != c.statuses.version()) refreshCombatStats(c, nullptr);
        const VoxelCollision collision(*realmOf(c).world, &m_content.blockRegistry);
        tickCreature(c, cr, now, collision);
        ++m_creatureTicks;
    }
    tickContactDamage(now);
    mark(SimPart::CombatCreatures);

    // Statuses: ticks (damage / healing over time) and expiry, for everyone.
    std::vector<StatusTick> ticks;
    std::vector<ActiveStatus> expired;
    std::vector<std::pair<net::NetId, StatusTick>> due;
    for (auto [e, c] : m_reg.view<Combatant>().each())
    {
        if (!c.alive()) continue;
        ticks.clear();
        expired.clear();
        c.statuses.update(dt, ticks, expired);
        for (const auto& t : ticks) due.emplace_back(c.id, t);
        for (const ActiveStatus& a : expired)
            statusesEnded(c.id, {a}, a.remaining > 1e-9 && a.def->absorb + a.def->absorbCoeff > 0.0 ? "broken" : "expired");
    }
    for (const auto& [id, t] : due)
    {
        double power = t.amount;
        if (!t.def->script.empty())
        { // onTick may change (or cancel, 0) this tick
            ActiveStatus a;
            a.def = t.def;
            a.caster = t.caster;
            a.stacks = t.stacks;
            if (const Combatant* c = combatantOf(id))
                for (const ActiveStatus& s : c->statuses.active())
                    if (s.def == t.def && s.caster == t.caster) a = s;
            std::map<std::string, double> v{{"amount", power}};
            statusHook(id, a, "onTick", {{"heals", t.heals ? 1.0 : 0.0}}, &v);
            if (auto it = v.find("amount"); it != v.end() && std::isfinite(it->second)) power = std::max(0.0, it->second);
            if (power <= 0.0) continue;
        }
        HitSpec h;
        h.power = power;
        h.type = t.type;
        h.heal = t.heals;
        h.what = ItemDatabase::hashId(t.def->id);
        h.canBlock = false;
        h.fromStatus = true;
        // Over-time effects keep their caster for credit; a caster who left counts as the environment.
        const auto caster = static_cast<net::NetId>(t.caster);
        applyHit(combatantOf(caster) ? caster : net::NetId{0}, id, h);
    }
    flushEndedStatuses(); // onExpire for everything that ended since the last tick
    mark(SimPart::CombatStatuses);

    // Regen, history, dead bodies, respawns.
    std::vector<net::NetId> despawn;
    for (auto [e, c] : m_reg.view<Combatant>().each())
    {
        regenerate(c.vitals, c.stats, dt, c.inCombat(now));
        c.history.record(tick, c.position, c.yaw);
        if (!c.isPlayer && !c.alive() && c.diedAt >= 0.0)
        {
            const Creature* cr = m_reg.try_get<Creature>(e);
            const bool hasLoot = cr && !cr->lootEmpty();
            const double goneAfter = hasLoot ? (kCorpseLootSeconds * m_cfg.timerScale) : 3.0;
            const double refTime = (!hasLoot && cr && cr->lootedAt >= 0.0) ? std::max(c.diedAt, cr->lootedAt) : c.diedAt;
            if (now - refTime > goneAfter) despawn.push_back(c.id);
        }
    }
    despawnScripted(despawn); // Stage 11: bq.despawn, and script spawns left behind
    for (net::NetId id : despawn)
    {
        const u32 rId = combatantOf(id) ? combatantOf(id)->realm : kOverworld;
        removeCombatant(id);
        m_removedEntities.push_back(id);
        for (auto& [_, p] : m_players) p.view->forget(id);
        refreshLootWatchers(rId, net::LootSource::Creature, id, {});
    }
    // Close loot dialogs if the player walked out of reach.
    for (auto& [_, p] : m_players)
    {
        if (p.openLoot.empty()) continue;
        bool keep = false;
        if (p.openLoot.source == net::LootSource::Creature)
        {
            const Combatant* c = combatantOf(p.openLoot.entity);
            const Creature* cr = m_reg.try_get<Creature>(entityOf(p.openLoot.entity));
            keep = c && cr && !c->alive() && !cr->lootEmpty() && c->realm == p.realm &&
                glm::length(p.sim.state.position - c->position) <= kReach + 1.5f;
        }
        else if (p.openLoot.source == net::LootSource::Block)
        {
            const auto& r = realmOf(p);
            const Voxel v = r.world->voxelAt(p.openLoot.cell.x, p.openLoot.cell.y, p.openLoot.cell.z);
            keep = !v.isEmpty() && m_content.blockRegistry.def(v.material()).loot && inReach(p, p.openLoot.cell);
        }
        if (!keep)
        {
            p.openLoot = {};
            sendLootState(p);
        }
    }
    tickPatrols(now); // Stage 11: patrolling guards come back
    for (auto& [_, r] : m_realms)
        for (size_t i = 0; i < r->spawners.size(); ++i)
        {
            auto& sp = r->spawners[i];
            if (sp.current != 0 || sp.spent || now < sp.respawnAt) continue;
            if (!r->world->columnReadyAt(sp.position.x, sp.position.z)) continue;
            // Creatures never spawn in water: a spawner over a lake moves to its shore for good.
            if (!sp.fixedY)
            {
                const glm::vec2 dry = r->source->dryNear(sp.position.x, sp.position.z, 24.0f);
                sp.position.x = dry.x;
                sp.position.z = dry.y;
            }
            glm::vec3 spawnPos = sp.position;
            if (sp.fixedY)
            {
                CharacterParams params = m_simCfg.params;
                params.halfWidth = sp.def->size.x * 0.5f;
                params.height = sp.def->size.y;
                const glm::vec3 anchor = sp.hasAnchor ? sp.anchor : sp.position;
                if (const auto clear = findClearSpawnSpot(*r, sp.position, anchor, params))
                {
                    spawnPos = *clear;
                    sp.position = spawnPos;
                }
                else if (r->dungeonGen && sp.hasAnchor && !r->world->columnReadyAt(sp.anchor.x, sp.anchor.z))
                {
                    continue;
                }
            }
            const float y = sp.fixedY ? spawnPos.y : r->source->surfaceHeight(floorToInt(spawnPos.x), floorToInt(spawnPos.z)) + 1.0f;
            sp.current = spawnCreatureAt(*r, *sp.def, {spawnPos.x, y, spawnPos.z}, sp.yaw, static_cast<int>(i));
            if (Creature* cr = m_reg.try_get<Creature>(entityOf(sp.current)))
            {
                cr->group = sp.group;
                cr->room = sp.room;
            }
        }
}

// ---- breath -----------------------------------------------------------------------------------

// Sprinting and climbing cost stamina (docs/CLIMBING.md); flying fast is free. Paying pauses regeneration: the drain
// adds the regen rate back, so the net loss is the cost alone. Reaching 0 exhausts the player
// (no sprinting or grabbing walls, and a climb lets go) until recover_fraction of max is back.
void GameServer::tickMoveStamina(Player& p, Combatant& c, double dt)
{
    const auto& cfg = m_content.config.stamina;
    MoveEffort effort = MoveEffort::None;
    if (p.sim.climbing()) effort = p.sim.climbMoving() ? MoveEffort::Climb : MoveEffort::Hang;
    else if (p.sim.sprinting() && !p.sim.state.flying && !c.exhausted && glm::length(glm::vec2(p.sim.state.velocity.x, p.sim.state.velocity.z)) > 0.5f)
        effort = MoveEffort::Sprint;
    c.exhausted = payMoveStamina(c.vitals, c.exhausted, effort, c.stats,
        {cfg.sprintPerSecond, cfg.climbPerSecond, cfg.hangPerSecond, cfg.recoverFraction}, dt);
}

// Breath drains while the eye is under water and refills four times as fast in air. With none
// left the player takes 10 % of max health each second, as exact damage with the cause "drowned".
void GameServer::tickBreath(Player& p, Combatant& c, double dt)
{
    Vitals& v = c.vitals;
    v.maxBreath = m_content.config.breathSeconds;
    if (!c.alive())
    {
        v.breath = v.maxBreath;
        p.drownTimer = 0.0;
        return;
    }
    const glm::vec3 feet = p.sim.state.position;
    const float eye = feet.y + p.params.eyeHeight;
    const Realm& r = realmOf(c);
    const Voxel eyeVoxel = r.world->voxelAt(floorToInt(feet.x), floorToInt(eye), floorToInt(feet.z));
    const VoxelCollision collision(*r.world, &m_content.blockRegistry);
    const auto surface = m_content.blockRegistry.contactDamage(eyeVoxel.material()) > 0.0f ? std::nullopt :
                                                                                             collision.waterSurface(feet.x, feet.z, eye, eye + 0.01f);
    const bool underwater = surface && *surface > eye;
    if (!underwater)
    {
        v.breath = std::min(v.maxBreath, v.breath + dt * kBreathRefillRate);
        p.drownTimer = 0.0;
        return;
    }
    v.breath = std::max(0.0, v.breath - dt);
    if (v.breath > 0.0) return;
    p.drownTimer += dt;
    if (p.drownTimer < 1.0) return;
    p.drownTimer -= 1.0;
    HitSpec h;
    h.power = v.maxHealth * kDrownDamageFraction;
    h.exact = true;
    h.canBlock = false;
    h.what = ItemDatabase::hashId("drowned");
    h.cause = "drowned";
    applyHit(0, c.id, h);
}

// Damaging blocks (lava): players and mobs touching any cell with contact_damage > 0 take exact
// environmental hits immediately on contact and every kContactDamageInterval seconds thereafter.
void GameServer::tickContactDamage(double now)
{
    const BlockRegistry& blocks = m_content.blockRegistry;
    struct Due
    {
        net::NetId id;
        MaterialId material;
        float dps;
    };
    std::vector<Due> due;
    for (auto [e, c] : m_reg.view<Combatant>().each())
    {
        if (!c.alive() || (c.npc && !c.guard)) continue;
        const Realm& r = realmOf(c);
        if (!r.world->columnReadyAt(c.position.x, c.position.z)) continue;

        const float hx = std::max(0.05f, c.size.x * 0.5f - 1e-3f);
        const float hz = std::max(0.05f, c.size.z * 0.5f - 1e-3f);
        const float bodyMinX = c.position.x - hx, bodyMaxX = c.position.x + hx;
        const float bodyMinY = c.position.y + 1e-3f, bodyMaxY = c.position.y + std::max(0.05f, c.size.y - 1e-3f);
        const float bodyMinZ = c.position.z - hz, bodyMaxZ = c.position.z + hz;

        constexpr float kSolidSkin = 0.02f;
        const i32 x0 = floorToInt(bodyMinX - kSolidSkin), x1 = floorToInt(bodyMaxX + kSolidSkin);
        const i32 y0 = std::max(kWorldMinY, floorToInt(c.position.y - kSolidSkin));
        const i32 y1 = std::min(kWorldMaxY - 1, floorToInt(bodyMaxY + kSolidSkin));
        const i32 z0 = floorToInt(bodyMinZ - kSolidSkin), z1 = floorToInt(bodyMaxZ + kSolidSkin);

        float bestDps = 0.0f;
        MaterialId bestMat = 0;
        for (i32 y = y0; y <= y1; ++y)
            for (i32 z = z0; z <= z1; ++z)
                for (i32 x = x0; x <= x1; ++x)
                {
                    const Voxel v = r.world->voxelAt(x, y, z);
                    if (v.isEmpty()) continue;
                    const float dps = blocks.contactDamage(v.material());
                    if (dps <= bestDps) continue;
                    const float cellX0 = static_cast<float>(x), cellX1 = cellX0 + 1.0f;
                    const float cellZ0 = static_cast<float>(z), cellZ1 = cellZ0 + 1.0f;
                    const float cellY0 = static_cast<float>(y);
                    if (blocks.liquid(v))
                    {
                        if (bodyMaxX <= cellX0 || bodyMinX >= cellX1 || bodyMaxZ <= cellZ0 || bodyMinZ >= cellZ1) continue;
                        const bool liquidAbove = blocks.liquid(r.world->voxelAt(x, y + 1, z));
                        const float fx = std::clamp(c.position.x - cellX0, 0.0f, 1.0f);
                        const float fz = std::clamp(c.position.z - cellZ0, 0.0f, 1.0f);
                        const float topY = cellY0 + water::surfaceMetres(v, liquidAbove, fx, fz);
                        if (bodyMaxY <= cellY0 || bodyMinY >= topY) continue;
                    }
                    else
                    {
                        const ShapeGeom g = blocks.collisionGeom(v);
                        const float topY = cellY0 + (g.empty ? 1.0f : static_cast<float>(g.maxHeight()) * 0.25f);
                        if (bodyMaxX + kSolidSkin <= cellX0 || bodyMinX - kSolidSkin >= cellX1 ||
                            bodyMaxZ + kSolidSkin <= cellZ0 || bodyMinZ - kSolidSkin >= cellZ1 ||
                            bodyMaxY + kSolidSkin <= cellY0 || c.position.y - kSolidSkin >= topY)
                            continue;
                    }
                    bestDps = dps;
                    bestMat = v.material();
                }

        if (bestDps <= 0.0f || now < c.nextContactDamage) continue;
        if (now - c.nextContactDamage < kContactDamageInterval) c.nextContactDamage += kContactDamageInterval;
        else c.nextContactDamage = now + kContactDamageInterval;
        due.push_back({c.id, bestMat, bestDps});
    }

    for (const auto& d : due)
    {
        const std::string& name = blocks.def(d.material).name;
        HitSpec h;
        h.power = static_cast<double>(d.dps) * kContactDamageInterval;
        h.exact = true;
        h.canBlock = false;
        h.what = ItemDatabase::hashId(name);
        h.cause = name.c_str();
        applyHit(0, d.id, h);
    }
}

// ---- arena ------------------------------------------------------------------------------------

void GameServer::placeCombatArena()
{
    // A training ground a little east of world spawn: four dummies in a row and two brute
    // spawners further out, all facing spawn.
    m_arenaPlaced = true;
    // Stage 15 milestone 13: the world boss load test keeps the crowd's only fight the boss.
    if (m_cfg.worldBossLoad) return;
    struct Spot { const char* creature; float x, z; };
    const Spot spots[] = {{"training_dummy", 10.5f, -4.5f}, {"armored_dummy", 13.5f, -4.5f}, {"warded_dummy", 16.5f, -4.5f},
        {"sparring_dummy", 19.5f, -4.5f}, {"brute", 22.5f, 8.5f}, {"brute", 28.5f, 2.5f}};
    size_t placed = 0;
    for (const auto& s : spots)
    {
        const CreatureDef* def = m_content.combat.creature(s.creature);
        if (!def) continue;
        CreatureSpawner sp;
        sp.def = def;
        sp.position = {s.x, 0.0f, s.z};
        sp.yaw = yawTowards({s.x, 0.0f, s.z}, {0.5f, 0.0f, 0.5f});
        realm(kOverworld).spawners.push_back(sp);
        ++placed;
    }
    // Load tests: a ring of alternating brutes and dummies 20-45 m out, where hub bots crowd.
    const CreatureDef* ringDefs[] = {m_content.combat.creature("brute"), m_content.combat.creature("training_dummy")};
    for (int i = 0; i < m_cfg.arenaCreatures; ++i)
    {
        const CreatureDef* def = ringDefs[i % 2];
        if (!def) continue;
        const float a = static_cast<float>(i) * 2.39996f, r = 20.0f + 25.0f * static_cast<float>(i % 5) / 4.0f;
        CreatureSpawner sp;
        sp.def = def;
        sp.position = {0.5f + std::cos(a) * r, 0.0f, 0.5f + std::sin(a) * r};
        sp.yaw = yawTowards(sp.position, {0.5f, 0.0f, 0.5f});
        realm(kOverworld).spawners.push_back(sp);
        ++placed;
    }
    BQ_LOG_INFO("server", "combat arena: {} spawners near world spawn", placed);
}

// ---- world encounters ---------------------------------------------------------------------------

void GameServer::addMarkerSpawners(Realm& r, const SpawnTableDef& table, const glm::vec3& pos, int group, const std::string& room)
{
    double total = 0.0;
    for (const auto& e : table.entries) total += std::max(0.0, e.weight);
    const int count = static_cast<int>(rollCount(static_cast<u32>(table.countMin), static_cast<u32>(table.countMax)));
    for (int i = 0; i < count; ++i)
    {
        double roll = static_cast<double>(rollCount(0, 9999)) / 10000.0 * total;
        const SpawnTableDef::Entry* pick = &table.entries.back();
        for (const auto& e : table.entries)
        {
            roll -= std::max(0.0, e.weight);
            if (roll <= 0.0)
            {
                pick = &e;
                break;
            }
        }
        const CreatureDef* def = m_content.combat.creature(pick->creature);
        if (!def) continue;
        CreatureSpawner sp;
        sp.def = def;
        // Spread around the marker (the first one on it).
        const float a = static_cast<float>(i) * 2.39996f, d = i == 0 ? 0.0f : static_cast<float>(table.spread);
        sp.position = pos + glm::vec3(std::cos(a) * d, 0.0f, std::sin(a) * d);
        sp.fixedY = true;
        sp.anchor = pos;
        sp.hasAnchor = true;
        sp.yaw = static_cast<float>(rollCount(0, 6283)) / 1000.0f;
        sp.group = group;
        sp.respawnSeconds = table.respawnSeconds;
        sp.room = room;
        r.spawners.push_back(sp);
    }
}

void GameServer::activatePoiSpawners()
{
    Realm& world = realm(kOverworld);
    for (const auto& [_, p] : m_players)
    {
        if (p.realm != kOverworld) continue;
        {
            BQ_FRAME_SECTION("spawning: towns");
            activateTowns(p.sim.state.position);
        }
        {
            BQ_FRAME_SECTION("spawning: caravans");
            activateCaravans(p.sim.state.position);
        }
        BQ_FRAME_SECTION("spawning: places");
        const i32 x = floorToInt(p.sim.state.position.x), z = floorToInt(p.sim.state.position.z);
        for (const auto& ps : m_generator->placer().placementsTouching(x - 96, z - 96, x + 96, z + 96))
        {
            if (!m_activePois.insert(ps.poiKey()).second) continue; // town parts have their own keys
            const int group = m_nextGroup++;
            size_t before = world.spawners.size();
            const auto markers = ps.markers();
            std::optional<glm::vec3> customReturn;
            for (const auto& m : markers)
                if (m.type == StampMarkerType::Custom && m.tag == "return")
                    customReturn = glm::vec3(m.pos) + glm::vec3(0.5f, 0.0f, 0.5f);
            for (const auto& zn : ps.zones())
            {
                if (zn.type == StampZoneType::Trigger)
                {
                    const std::string stampId = ps.stamp ? ps.stamp->meta.id : std::string();
                    world.triggerZones.push_back({zn, stampId, {}});
                    BQ_LOG_INFO("server", "trigger zone '{}' ({}) at [{},{},{}]..[{},{},{}]", zn.tag, stampId, zn.min.x, zn.min.y, zn.min.z, zn.max.x, zn.max.y, zn.max.z);
                    continue;
                }
                if (zn.type == StampZoneType::NoAggro)
                {
                    const std::string stampId = ps.stamp ? ps.stamp->meta.id : std::string();
                    world.noAggroZones.push_back({zn, stampId, zn.enabled});
                    BQ_LOG_INFO("server", "no_aggro zone '{}' ({}) at [{},{},{}]..[{},{},{}] enabled={}", zn.tag, stampId, zn.min.x, zn.min.y, zn.min.z, zn.max.x, zn.max.y, zn.max.z, zn.enabled);
                    continue;
                }
                if (zn.type != StampZoneType::DungeonEntry || !m_content.dungeons.find(zn.tag)) continue;
                glm::vec3 ret = customReturn.value_or(glm::vec3(0.0f));
                if (!customReturn)
                {
                    const glm::vec3 c = zn.centre();
                    const float y = static_cast<float>(zn.min.y);
                    switch (((ps.rotation % 4) + 4) % 4)
                    {
                        case 0: ret = {c.x, y, static_cast<float>(zn.max.z + 1) + 1.5f}; break;
                        case 1: ret = {static_cast<float>(zn.min.x) - 1.5f, y, c.z}; break;
                        case 2: ret = {c.x, y, static_cast<float>(zn.min.z) - 1.5f}; break;
                        default: ret = {static_cast<float>(zn.max.x + 1) + 1.5f, y, c.z}; break;
                    }
                }
                m_portals.push_back({zn, zn.tag, ret, zn.themeTags, zn.singleUse, false});
                BQ_LOG_INFO("server", "dungeon entry zone to {} at [{},{},{}]..[{},{},{}]", zn.tag, zn.min.x, zn.min.y, zn.min.z, zn.max.x, zn.max.y, zn.max.z);
            }
            for (const auto& m : markers)
            {
                if (m.type == StampMarkerType::NpcAnchor && m_content.items.vendor(m.tag))
                { // Stage 6A merchants; Stage 11: a post with day and night staff in a living town
                    const VendorDef* vd = m_content.items.vendor(m.tag);
                    if (vd->stall)
                    { // Stage 13 milestone 7: a Bazaar stall; its merchant stands there while it's rented
                        const glm::vec3 at = glm::vec3(m.pos) + glm::vec3(0.5f, 0.0f, 0.5f);
                        const std::string place = std::format("stall@{},{},{}", m.pos.x, m.pos.y, m.pos.z);
                        m_stallPosts[place] = at;
                        if (m_stalls.contains(place)) spawnStallMerchant(place, at);
                        continue;
                    }
                    const CreatureDef* vc = m_content.combat.creature(vd->creature);
                    const glm::vec3 at = glm::vec3(m.pos) + glm::vec3(0.5f, 0.0f, 0.5f);
                    if (!vc || !addServicePost(at, 0.0f, *vc, m.tag, false)) spawnVendor(world, m.tag, at, 0.0f);
                    continue;
                }
                if (m.type == StampMarkerType::NpcAnchor)
                { // Towns: a guard, priest or other NPC creature that only stands there (docs/TOWNS.md)
                    const CreatureDef* def = m_content.combat.creature(m.tag);
                    if (!def || (!def->npc && !def->dummy)) continue;
                    const glm::vec3 at = glm::vec3(m.pos) + glm::vec3(0.5f, 0.0f, 0.5f);
                    const float yaw = static_cast<float>(gen::mix64(ps.poiKey() ^ static_cast<u64>(m.pos.x * 31 + m.pos.z)) % 6283u) / 1000.0f;
                    if (def->dummy)
                    { // Stage 17: a practice dummy to hit (docs/QUESTS.md#first-steps). It never dies, so it's put up once.
                        spawnCreatureAt(world, *def, at, yaw, -1);
                        continue;
                    }
                    if (def->guard)
                    { // Stage 11: a guard post. A spawner, so a guard that falls is replaced (docs/FACTIONS.md#guards).
                        CreatureSpawner sp;
                        sp.def = def;
                        sp.position = at;
                        sp.fixedY = true;
                        sp.yaw = yaw;
                        world.spawners.push_back(sp);
                        continue;
                    }
                    if (addServicePost(at, yaw, *def, {}, false)) continue; // Stage 11: day and night staff
                    if (const net::NetId id = spawnCreatureAt(world, *def, at, yaw, -1))
                        if (Combatant* c = combatantOf(id)) c->npc = true;
                    continue;
                }
                if (m.type != StampMarkerType::MobSpawn || !m_cfg.poiCreatures) continue;
                const SpawnTableDef* table = m_content.combat.spawnTable(m.tag);
                if (!table) continue;
                addMarkerSpawners(world, *table, glm::vec3(m.pos) + glm::vec3(0.5f, 0.0f, 0.5f), group, {});
            }
            if (world.spawners.size() > before)
                BQ_LOG_DEBUG("server", "POI {} at {}, {}: {} spawners", ps.stamp->meta.id, ps.minX, ps.minZ, world.spawners.size() - before);
        }
    }
}

// ---- replication of combat traffic ------------------------------------------------------------

net::Packet GameServer::statusPacket(const Combatant& c) const
{
    net::StatusUpdate u;
    u.entity = c.id;
    for (const auto& a : c.statuses.active())
        u.statuses.push_back({ItemDatabase::hashId(a.def->id), static_cast<u8>(std::clamp(a.stacks, 1, 255)), static_cast<f32>(a.remaining), static_cast<f32>(a.def->duration)});
    return net::encode(u);
}

void GameServer::sendCombatTraffic()
{
    // Status sets that changed go to the owner and everyone who can see the entity.
    std::vector<std::pair<net::NetId, net::Packet>> statusPackets;
    for (auto [e, c] : m_reg.view<Combatant>().each())
    {
        if (c.statusVersionSent == c.statuses.version()) continue;
        c.statusVersionSent = c.statuses.version();
        statusPackets.emplace_back(c.id, statusPacket(c));
    }
    for (auto& [_, p] : m_players)
    {
        for (const auto& [id, pk] : statusPackets)
            if (id == p.id || p.view->knows(id)) m_host.send(p.clientId, net::Channel::Control, pk, true);
        if (m_combatEvents.empty()) continue;
        net::CombatEvents batch;
        for (const auto& ev : m_combatEvents)
        {
            const bool mine = ev.source == p.id || ev.target == p.id;
            if (!mine && !p.view->knows(ev.target) && !p.view->knows(ev.source)) continue;
            batch.events.push_back(ev);
            if (batch.events.size() == net::kMaxCombatEventsPerMessage)
            {
                m_host.send(p.clientId, net::Channel::Control, net::encode(batch), true);
                batch.events.clear();
            }
        }
        if (!batch.events.empty()) m_host.send(p.clientId, net::Channel::Control, net::encode(batch), true);
    }
    m_combatEvents.clear();
}

} // namespace bq::sim
