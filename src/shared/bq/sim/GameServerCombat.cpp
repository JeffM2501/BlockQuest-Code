// GameServer, Stage 4 combat: combatants (players and creatures), the hit pipeline, statuses,
// death and respawn, training dummies and brutes, and combat replication. See docs/COMBAT.md.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"
#include "bq/items/Crafting.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace bq::sim {

namespace {

constexpr double kPi = 3.14159265358979323846;

double stat(const StatMap& s, const char* k, double def = 0.0) {
    auto it = s.find(k);
    return it == s.end() ? def : it->second;
}

float flatDistance(const glm::vec3& a, const glm::vec3& b) {
    const float dx = a.x - b.x, dz = a.z - b.z;
    return std::sqrt(dx * dx + dz * dz);
}

float yawTowards(const glm::vec3& from, const glm::vec3& to) { return std::atan2(to.x - from.x, -(to.z - from.z)); }

} // namespace

// ---- Combatant --------------------------------------------------------------------------------

u8 Combatant::healthByte() const {
    if (vitals.maxHealth <= 0.0 || vitals.health <= 0.0) return 0;
    return static_cast<u8>(std::clamp(std::ceil(vitals.health / vitals.maxHealth * 255.0), 1.0, 255.0));
}

u8 Combatant::stateBits(double now) const {
    u8 s = 0;
    if (castAbility != 0 && now < castEnd) s |= net::kStateCasting;
    if (blocking) s |= net::kStateBlocking;
    if (dodging) s |= net::kStateDodging;
    if (statuses.stunned()) s |= net::kStateStunned;
    if (!alive()) s |= net::kStateDead;
    if (inCombat(now)) s |= net::kStateInCombat;
    return s;
}

// ---- lifecycle --------------------------------------------------------------------------------

entt::entity GameServer::addCombatant(net::NetId id, bool isPlayer) {
    const entt::entity e = m_reg.create();
    Combatant& c = m_reg.emplace<Combatant>(e);
    c.id = id;
    c.isPlayer = isPlayer;
    m_combatIds[id] = e;
    return e;
}

entt::entity GameServer::entityOf(net::NetId id) const {
    auto it = m_combatIds.find(id);
    return it == m_combatIds.end() ? entt::null : it->second;
}

const Combatant* GameServer::combatantOf(net::NetId id) const { return const_cast<GameServer*>(this)->combatantOf(id); }
Combatant* GameServer::combatantOf(net::NetId id) {
    const entt::entity e = entityOf(id);
    return e == entt::null ? nullptr : m_reg.try_get<Combatant>(e);
}

void GameServer::removeCombatant(net::NetId id) {
    const entt::entity e = entityOf(id);
    if (e == entt::null) return;
    m_reg.destroy(e);
    m_combatIds.erase(id);
}

std::vector<net::NetId> GameServer::creatures() const {
    std::vector<net::NetId> out;
    for (auto [e, c, cr] : m_reg.view<const Combatant, const Creature>().each()) out.push_back(c.id);
    std::sort(out.begin(), out.end());
    return out;
}

net::NetId GameServer::spawnCreature(const std::string& creatureId, const glm::vec3& position, float yaw) {
    const CreatureDef* def = m_content.combat.creature(creatureId);
    return def ? spawnCreatureAt(*def, position, yaw, -1) : 0;
}

net::NetId GameServer::spawnCreatureAt(const CreatureDef& def, const glm::vec3& position, float yaw, int spawner) {
    net::NetId id;
    do {
        id = m_nextEntity++;
        if (m_nextEntity == 0) m_nextEntity = 1;
    } while (id == 0 || m_byEntity.contains(id) || m_combatIds.contains(id));
    const entt::entity e = addCombatant(id, false);
    Combatant& c = m_reg.get<Combatant>(e);
    c.position = position;
    c.yaw = yaw;
    c.size = def.size;
    c.level = def.level;
    c.baseStats = {{"max_health", def.health}, {"armor", def.armor}, {"ward", def.ward}, {"damage", def.damage},
                   {"max_stamina", 0.0},       {"max_mana", 0.0},    {"crit_chance", 0.0}, {"move_speed", 1.0}};
    refreshCombatStats(c, nullptr);
    c.vitals.health = c.vitals.maxHealth;
    Creature& cr = m_reg.emplace<Creature>(e);
    cr.def = &def;
    cr.home = position;
    cr.homeYaw = yaw;
    cr.body.position = position;
    cr.spawner = spawner;
    cr.nextAttack = m_now + 1.0;
    return id;
}

// ---- stats ------------------------------------------------------------------------------------

void GameServer::refreshCombatStats(Combatant& c, Player* p) {
    c.stats = c.baseStats;
    c.statuses.modify(c.stats);
    c.stats["move_speed"] = std::clamp(stat(c.stats, "move_speed", 1.0), 0.0, 3.0);
    applyMaxima(c.vitals, c.stats);
    c.statsVersion = c.statuses.version();
    if (p) {
        // Movement follows final stats (a slow slows prediction too: the client gets PlayerStats).
        p->params = scaledParams(m_simCfg.params, static_cast<float>(c.stats["move_speed"]), static_cast<float>(stat(c.stats, "jump_power", 1.0)));
        net::PlayerStats ps;
        for (const auto& [k, v] : c.stats) ps.stats[k] = static_cast<f32>(v);
        m_host.send(p->clientId, net::Channel::Control, net::encode(ps), true);
    }
}

// ---- the hit pipeline -------------------------------------------------------------------------

std::optional<HitResult> GameServer::applyHit(net::NetId srcId, net::NetId dstId, const HitSpec& spec) {
    Combatant* dst = combatantOf(dstId);
    if (!dst || !dst->alive()) return std::nullopt;
    Combatant* src = srcId ? combatantOf(srcId) : nullptr;
    if (src && srcId != dstId && (hostile(*src, *dst) == spec.heal)) return std::nullopt; // heal allies, hurt enemies
    Creature* dstCreature = m_reg.try_get<Creature>(entityOf(dstId));
    if (dstCreature && dstCreature->evading && !spec.heal) {
        m_combatEvents.push_back({srcId, dstId, spec.what, static_cast<u8>(HitKind::Immune), 0.0f});
        return HitResult{0.0, HitKind::Immune};
    }

    HitInput in;
    in.power = spec.power;
    in.coeff = spec.coeff;
    in.type = spec.type;
    in.heal = spec.heal;
    if (src) {
        in.attackerLevel = src->level;
        in.attackerStat = spec.heal ? stat(src->stats, "healing_power") : spec.type == DamageType::Physical ? stat(src->stats, "damage") : stat(src->stats, "spell_power");
        in.critChance = stat(src->stats, "crit_chance");
        in.damageDoneMult = std::max(0.0, 1.0 + stat(src->stats, "damage_done"));
    }
    in.roll = static_cast<double>(rollCount(0, 9999)) / 10000.0;
    in.resist = spec.type == DamageType::Physical ? stat(dst->stats, "armor") : stat(dst->stats, "ward");
    in.damageTakenMult = std::max(0.0, 1.0 + stat(dst->stats, "damage_taken"));
    in.invulnerable = dst->dodging || dst->statuses.invulnerable();
    if (spec.canBlock && dst->blocking && src && insideBlockArc(dst->position, dst->yaw, src->position) && dst->vitals.stamina > 0.0) {
        in.blocked = true;
        in.blockPower = std::clamp(stat(dst->stats, "block_power", 0.4), 0.0, 0.9);
    }
    HitResult r = computeHit(in);

    if (spec.heal) {
        const double before = dst->vitals.health;
        dst->vitals.health = std::min(dst->vitals.maxHealth, dst->vitals.health + r.amount);
        m_combatEvents.push_back({srcId, dstId, spec.what, static_cast<u8>(r.kind), static_cast<f32>(dst->vitals.health - before)});
        // Healing someone in a fight puts you in it (creatures will come for healers in Stage 5).
        if (src && dst->inCombat(m_now)) src->lastHostile = m_now;
        return r;
    }

    if (in.blocked) dst->vitals.stamina = std::max(0.0, dst->vitals.stamina - kBlockStaminaPerHit);
    double amount = r.amount;
    if (amount > 0.0) {
        const double left = dst->statuses.absorb(amount);
        if (left < amount && left <= 0.0) r.kind = HitKind::Absorbed;
        amount = left;
    }
    dst->vitals.health = std::max(0.0, dst->vitals.health - amount);
    dst->lastHostile = m_now;
    if (src) src->lastHostile = m_now;
    m_combatEvents.push_back({srcId, dstId, spec.what, static_cast<u8>(r.kind), static_cast<f32>(r.amount)});

    // Reflect (Riposte, Retribution): direct hits bounce part of their damage back.
    if (src && !spec.fromStatus && srcId != dstId && r.amount > 0.0)
        if (const double frac = dst->statuses.reflect(); frac > 0.0) {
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
    if (dstCreature && srcId) {
        dstCreature->threat[srcId] += std::max(1.0, r.amount) * spec.threat;
        if (dstCreature->def->dummy) dst->vitals.health = std::max(1.0, dst->vitals.health); // dummies never die
    }
    if (!dst->alive()) killCombatant(dstId, srcId);
    return r;
}

bool GameServer::applyStatus(net::NetId dstId, const StatusDef& def, net::NetId casterId) {
    Combatant* dst = combatantOf(dstId);
    if (!dst || !dst->alive()) return false;
    const Combatant* caster = casterId ? combatantOf(casterId) : nullptr;
    double power = 0.0;
    int level = 1;
    if (caster) {
        level = caster->level;
        power = def.tickHeals || def.absorb + def.absorbCoeff > 0.0 ? stat(caster->stats, "healing_power") + stat(caster->stats, "spell_power")
              : def.tickType == DamageType::Physical                ? stat(caster->stats, "damage")
                                                                    : stat(caster->stats, "spell_power");
    }
    if (def.harmful && dst->statuses.invulnerable()) return false;
    return dst->statuses.apply(def, casterId, power, level);
}

void GameServer::killCombatant(net::NetId victimId, net::NetId killerId) {
    Combatant* v = combatantOf(victimId);
    if (!v) return;
    v->vitals.health = 0.0;
    v->diedAt = m_now;
    v->castAbility = 0;
    v->statuses.purge(true);
    v->statuses.purge(false);
    const glm::vec3 at = v->position;
    if (v->isPlayer) {
        if (auto it = m_byEntity.find(victimId); it != m_byEntity.end())
            if (auto p = m_players.find(it->second); p != m_players.end()) {
                cancelGather(p->second, "You died");
                message(p->second, "You died. Respawning in " + std::to_string(static_cast<int>(kPlayerRespawnSeconds)) + " s (or press Respawn).");
            }
        m_events.emit(GameEvent::OnPlayerDied, {{"player", static_cast<double>(victimId)}, {"killer", static_cast<double>(killerId)}});
        return;
    }
    Creature* cr = m_reg.try_get<Creature>(entityOf(victimId));
    if (!cr) return;
    // Credit: the killer if it's a player, else whoever did the most damage.
    net::NetId credit = 0;
    if (const Combatant* k = combatantOf(killerId); k && k->isPlayer) credit = killerId;
    double best = 0.0;
    if (!credit)
        for (const auto& [id, t] : cr->threat)
            if (const Combatant* c = combatantOf(id); c && c->isPlayer && t > best) {
                best = t;
                credit = id;
            }
    // XP for the killer and everyone else who fought it nearby.
    if (cr->def->xp > 0) {
        std::vector<net::NetId> earners;
        if (credit) earners.push_back(credit);
        for (const auto& [id, t] : cr->threat)
            if (id != credit) earners.push_back(id);
        for (net::NetId id : earners)
            if (Player* p = playerByEntity(id); p && glm::length(p->sim.state.position - at) < 60.0f) grantXp(*p, cr->def->xp);
    }
    if (Player* p = playerByEntity(credit)) {
        if (const LootTable* table = cr->def->loot.empty() ? nullptr : m_content.items.lootTable(cr->def->loot)) {
            const std::string got = rollLootInto(*p, *table);
            if (!got.empty()) message(*p, cr->def->name + " dropped: " + got);
        }
    }
    m_events.emit(GameEvent::OnCreatureKilled, {{"player", static_cast<double>(credit)}, {"creature", cr->def->id},
                                                {"x", static_cast<double>(at.x)}, {"y", static_cast<double>(at.y)}, {"z", static_cast<double>(at.z)}});
    if (cr->spawner >= 0 && static_cast<size_t>(cr->spawner) < m_spawners.size()) {
        auto& sp = m_spawners[static_cast<size_t>(cr->spawner)];
        sp.current = 0;
        sp.respawnAt = m_now + cr->def->respawnSeconds * m_cfg.timerScale;
    }
    // The body stays briefly (dead state) so clients see the kill, then despawns (tickCombat).
}

void GameServer::respawnPlayer(Player& p) {
    Combatant* c = combatantOf(p.id);
    if (!c) return;
    c->vitals.health = c->vitals.maxHealth;
    c->vitals.stamina = c->vitals.maxStamina;
    c->vitals.mana = c->vitals.maxMana;
    c->diedAt = -1.0;
    c->lastHostile = -1e9;
    auto& s = p.sim.state;
    const float x = 0.5f, z = 0.5f;
    s = {};
    s.position = {x, m_generator->surfaceHeight(floorToInt(x), floorToInt(z)) + 1.0f, z};
    p.settled = false;
    p.sim.resetInputs(p.sim.lastAppliedSeq());
    c->history.clear();
    m_host.send(p.clientId, net::Channel::Control, net::encode(net::ServerCorrection{s.position, p.sim.lastAppliedSeq()}));
}

// ---- per tick ---------------------------------------------------------------------------------

void GameServer::tickCombat(double now, u32 tick) {
    const double dt = 1.0 / static_cast<double>(std::max<u32>(1, m_cfg.host.tickRate));
    m_tick = tick;
    if (m_cfg.combatArena && !m_arenaPlaced) placeCombatArena();

    // Players: position, stance and stamina from their simulation.
    for (auto& [_, p] : m_players) {
        Combatant* c = combatantOf(p.id);
        if (!c) continue;
        c->position = p.sim.state.position;
        c->yaw = p.sim.yaw;
        c->blocking = c->alive() && p.sim.blocking();
        c->dodging = c->alive() && p.sim.dodging();
        // Dodges the simulation started since last tick cost stamina (it only starts one when allowed).
        while (p.dodgesCharged < p.sim.dodgesStarted()) {
            c->vitals.stamina = std::max(0.0, c->vitals.stamina - kDodgeStaminaCost);
            ++p.dodgesCharged;
        }
        if (p.sim.sprinting() && glm::length(glm::vec2(p.sim.state.velocity.x, p.sim.state.velocity.z)) > 0.5f)
            c->vitals.stamina = std::max(0.0, c->vitals.stamina - (kSprintStaminaPerSecond + stat(c->stats, "stamina_regen", 12.0)) * dt);
        if (c->statsVersion != c->statuses.version()) refreshCombatStats(*c, &p);
        if (!c->alive() && c->diedAt >= 0.0 && now - c->diedAt >= kPlayerRespawnSeconds) respawnPlayer(p);
    }

    // Creatures: think and move.
    VoxelCollision collision(*m_world, &m_content.blockRegistry);
    for (auto [e, c, cr] : m_reg.view<Combatant, Creature>().each()) {
        if (c.statsVersion != c.statuses.version()) refreshCombatStats(c, nullptr);
        tickCreature(c, cr, now, collision);
    }

    // Statuses: ticks (damage / healing over time) and expiry, for everyone.
    std::vector<StatusTick> ticks;
    std::vector<const StatusDef*> expired;
    std::vector<std::pair<net::NetId, StatusTick>> due;
    for (auto [e, c] : m_reg.view<Combatant>().each()) {
        if (!c.alive()) continue;
        ticks.clear();
        expired.clear();
        c.statuses.update(dt, ticks, expired);
        for (const auto& t : ticks) due.emplace_back(c.id, t);
    }
    for (const auto& [id, t] : due) {
        HitSpec h;
        h.power = t.amount;
        h.type = t.type;
        h.heal = t.heals;
        h.what = ItemDatabase::hashId(t.def->id);
        h.canBlock = false;
        h.fromStatus = true;
        // Over-time effects keep their caster for credit; a caster who left counts as the environment.
        const auto caster = static_cast<net::NetId>(t.caster);
        applyHit(combatantOf(caster) ? caster : net::NetId{0}, id, h);
    }

    // Regen, history, dead bodies, respawns.
    std::vector<net::NetId> despawn;
    for (auto [e, c] : m_reg.view<Combatant>().each()) {
        regenerate(c.vitals, c.stats, dt, c.inCombat(now));
        c.history.record(tick, c.position, c.yaw);
        if (!c.isPlayer && !c.alive() && c.diedAt >= 0.0 && now - c.diedAt > 3.0) despawn.push_back(c.id);
    }
    for (net::NetId id : despawn) {
        removeCombatant(id);
        m_removedEntities.push_back(id);
        for (auto& [_, p] : m_players) p.view->forget(id);
    }
    for (size_t i = 0; i < m_spawners.size(); ++i) {
        auto& sp = m_spawners[i];
        if (sp.current != 0 || now < sp.respawnAt) continue;
        if (!m_world->columnReadyAt(sp.position.x, sp.position.z)) continue;
        const float y = m_generator->surfaceHeight(floorToInt(sp.position.x), floorToInt(sp.position.z)) + 1.0f;
        sp.current = spawnCreatureAt(*sp.def, {sp.position.x, y, sp.position.z}, sp.yaw, static_cast<int>(i));
    }
}

void GameServer::tickCreature(Combatant& c, Creature& cr, double now, const VoxelCollision& collision) {
    const CreatureDef& def = *cr.def;
    const double dt = 1.0 / static_cast<double>(std::max<u32>(1, m_cfg.host.tickRate));
    if (!c.alive()) return;
    if (!m_world->columnReadyAt(cr.body.position.x, cr.body.position.z)) return; // frozen until its ground exists
    if (!cr.settled) {
        CharacterParams p = m_simCfg.params;
        p.halfWidth = def.size.x * 0.5f;
        p.height = def.size.y;
        for (int i = 0; i < 64 && collision.overlapsSolid(characterBox(cr.body.position, p)); ++i) cr.body.position.y += 1.0f;
        cr.settled = true;
    }

    // Dummies heal back to full once nobody has hit them for a while.
    if (def.dummy && !c.inCombat(now) && now - c.lastHostile > def.resetAfter) c.vitals.health = c.vitals.maxHealth;

    // ---- target ----
    auto valid = [&](net::NetId id, float maxDist) -> const Combatant* {
        const Combatant* t = combatantOf(id);
        if (!t || !t->isPlayer || !t->alive()) return nullptr;
        if (glm::length(t->position - c.position) > maxDist) return nullptr;
        return t;
    };
    const float aggro = def.dummy ? static_cast<float>(def.attackRange + 0.5) : static_cast<float>(def.aggroRadius);
    const float leash = static_cast<float>(def.leashRadius);
    const bool leashed = !def.dummy && flatDistance(c.position, cr.home) > leash;
    if (leashed && !cr.evading) {
        cr.evading = true; // drop everything and walk home
        cr.target = 0;
        cr.threat.clear();
        cr.windupUntil = -1.0;
    }
    const Combatant* target = nullptr;
    if (!cr.evading) {
        if (const EntityRef taunter = c.statuses.taunter()) target = valid(static_cast<net::NetId>(taunter), leash);
        if (!target && cr.target) target = valid(cr.target, std::max(aggro * 2.0f, 6.0f));
        if (!target) {
            // Highest threat first, then the nearest player in aggro range.
            double best = 0.0;
            for (const auto& [id, t] : cr.threat)
                if (const Combatant* cand = valid(id, leash); cand && t > best) {
                    best = t;
                    target = cand;
                }
            float nearest = aggro;
            if (!target)
                for (const auto& [_, p] : m_players)
                    if (const Combatant* cand = valid(p.id, aggro)) {
                        const float d = glm::length(cand->position - c.position);
                        if (d <= nearest) {
                            nearest = d;
                            target = cand;
                        }
                    }
        }
    }
    cr.target = target ? target->id : 0;
    if (!target && cr.windupUntil < 0.0) cr.threat.clear();

    const bool stunned = c.statuses.stunned();
    const bool rooted = c.statuses.rooted();

    // ---- attack: telegraphed wind-up, then the swing lands on whoever is still in the arc ----
    if (cr.windupUntil >= 0.0 && stunned) cr.windupUntil = -1.0; // a stun interrupts
    if (cr.windupUntil >= 0.0 && now >= cr.windupUntil) {
        cr.windupUntil = -1.0;
        cr.nextAttack = now + def.attackInterval;
        for (auto& [_, p] : m_players) {
            Combatant* victim = combatantOf(p.id);
            if (!victim || !victim->alive()) continue;
            if (std::abs(victim->position.y - c.position.y) > 2.5f) continue;
            if (!insideArc(c.position, cr.windupYaw, victim->position, static_cast<float>(def.attackRange + 0.4), static_cast<float>(def.attackArc))) continue;
            HitSpec h;
            h.power = def.damage;
            h.type = DamageType::Physical;
            applyHit(c.id, victim->id, h);
        }
    }
    const bool windingUp = cr.windupUntil >= 0.0;

    // ---- movement ----
    CharacterInput in;
    in.yaw = c.yaw;
    bool wantMove = false;
    if (target) {
        const float d = flatDistance(c.position, target->position);
        if (!windingUp) in.yaw = c.yaw = yawTowards(c.position, target->position);
        if (!windingUp && !stunned && d <= def.attackRange && now >= cr.nextAttack) {
            cr.windupUntil = now + def.windup;
            cr.windupYaw = c.yaw;
            // Observers see the telegraph through the Windup state bit (its length is in the creature data).
        }
        wantMove = d > def.attackRange * 0.75;
    } else if (!def.dummy && flatDistance(c.position, cr.home) > 1.0f) {
        wantMove = true;
        in.yaw = c.yaw = yawTowards(c.position, cr.home);
    } else {
        if (cr.evading) {
            cr.evading = false;
            c.vitals.health = c.vitals.maxHealth;
            c.statuses.purge(true);
        }
        if (def.dummy && !target) c.yaw = cr.homeYaw;
    }
    if (def.moveSpeed > 0.0 && !stunned && !rooted && !windingUp && wantMove) {
        in.move = {0.0f, 1.0f};
        // Step-ups are automatic; jump a full block when stuck against one.
        if (cr.lastMoved < 0.02f && cr.body.onGround) in.jump = true;
    }
    CharacterParams p = m_simCfg.params;
    p.halfWidth = def.size.x * 0.5f;
    p.height = def.size.y;
    p.walkSpeed = p.sprintSpeed = static_cast<float>(def.moveSpeed * stat(c.stats, "move_speed", 1.0) * (cr.evading ? 1.6 : 1.0));
    const glm::vec3 before = cr.body.position;
    if (def.moveSpeed > 0.0 || !cr.body.onGround) stepCharacter(cr.body, in, static_cast<float>(dt), collision, p);
    cr.lastMoved = flatDistance(before, cr.body.position);
    if (cr.body.position.y < static_cast<float>(kWorldMinY)) { // fell out: home
        cr.body = {};
        cr.body.position = cr.home;
    }
    c.position = cr.body.position;
    c.castAbility = 0;
}

// ---- arena ------------------------------------------------------------------------------------

void GameServer::placeCombatArena() {
    // A training ground a little east of world spawn: four dummies in a row and two brute
    // spawners further out, all facing spawn.
    m_arenaPlaced = true;
    struct Spot { const char* creature; float x, z; };
    const Spot spots[] = {{"training_dummy", 10.5f, -4.5f},      {"armored_dummy", 13.5f, -4.5f},  {"warded_dummy", 16.5f, -4.5f},
                          {"sparring_dummy", 19.5f, -4.5f},       {"brute", 22.5f, 8.5f},           {"brute", 28.5f, 2.5f}};
    size_t placed = 0;
    for (const auto& s : spots) {
        const CreatureDef* def = m_content.combat.creature(s.creature);
        if (!def) continue;
        CreatureSpawner sp;
        sp.def = def;
        sp.position = {s.x, 0.0f, s.z};
        sp.yaw = yawTowards({s.x, 0.0f, s.z}, {0.5f, 0.0f, 0.5f});
        m_spawners.push_back(sp);
        ++placed;
    }
    // Load tests: a ring of alternating brutes and dummies 20-45 m out, where hub bots crowd.
    const CreatureDef* ringDefs[] = {m_content.combat.creature("brute"), m_content.combat.creature("training_dummy")};
    for (int i = 0; i < m_cfg.arenaCreatures; ++i) {
        const CreatureDef* def = ringDefs[i % 2];
        if (!def) continue;
        const float a = static_cast<float>(i) * 2.39996f, r = 20.0f + 25.0f * static_cast<float>(i % 5) / 4.0f;
        CreatureSpawner sp;
        sp.def = def;
        sp.position = {0.5f + std::cos(a) * r, 0.0f, 0.5f + std::sin(a) * r};
        sp.yaw = yawTowards(sp.position, {0.5f, 0.0f, 0.5f});
        m_spawners.push_back(sp);
        ++placed;
    }
    BQ_LOG_INFO("server", "combat arena: {} spawners near world spawn", placed);
}

// ---- replication of combat traffic ------------------------------------------------------------

void GameServer::sendCombatTraffic() {
    // Status sets that changed go to the owner and everyone who can see the entity.
    std::vector<std::pair<net::NetId, net::Packet>> statusPackets;
    for (auto [e, c] : m_reg.view<Combatant>().each()) {
        if (c.statusVersionSent == c.statuses.version()) continue;
        c.statusVersionSent = c.statuses.version();
        net::StatusUpdate u;
        u.entity = c.id;
        for (const auto& a : c.statuses.active())
            u.statuses.push_back({ItemDatabase::hashId(a.def->id), static_cast<u8>(std::clamp(a.stacks, 1, 255)), static_cast<f32>(a.remaining), static_cast<f32>(a.def->duration)});
        statusPackets.emplace_back(c.id, net::encode(u));
    }
    for (auto& [_, p] : m_players) {
        for (const auto& [id, pk] : statusPackets)
            if (id == p.id || p.view->knows(id)) m_host.send(p.clientId, net::Channel::Control, pk, true);
        if (m_combatEvents.empty()) continue;
        net::CombatEvents batch;
        for (const auto& ev : m_combatEvents) {
            const bool mine = ev.source == p.id || ev.target == p.id;
            if (!mine && !p.view->knows(ev.target) && !p.view->knows(ev.source)) continue;
            batch.events.push_back(ev);
            if (batch.events.size() == net::kMaxCombatEventsPerMessage) {
                m_host.send(p.clientId, net::Channel::Control, net::encode(batch), true);
                batch.events.clear();
            }
        }
        if (!batch.events.empty()) m_host.send(p.clientId, net::Channel::Control, net::encode(batch), true);
    }
    m_combatEvents.clear();
}

} // namespace bq::sim
