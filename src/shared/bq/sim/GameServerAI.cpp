// GameServer, Stage 5 creature AI: targets and threat, group aggro, leashing, path following on
// the realm's nav grid, and the four combat roles (melee, ranged, caster, support) casting
// abilities through the same pipeline as players. See docs/AI_AND_NAVIGATION.md.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"
#include "bq/net/DungeonMessages.h"
#include "bq/script/ScriptHost.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace bq::sim
{

namespace
{

constexpr double kThinkInterval = 0.5;    // Lua onTick
constexpr double kGuardScanInterval = 0.5; // Stage 11: guards look round for monsters
constexpr double kStaffWalkSpeed = 2.2;    // Stage 11: staff with no move_speed of their own
constexpr double kRepathInterval = 1.0;
constexpr double kWalkerRetry = 3.0; // a walker with a partial or no path searches again this much later
constexpr float kHiddenNotice = 3.0f;      // Stage 14: creatures notice a hidden player this close
constexpr float kHiddenNoticeAlert = 5.0f; // ... or this close in front, for alert creatures
constexpr float kRepathMove = 2.0f;       // target moved this far from the path's end: new path
constexpr double kNoProgressLeash = 8.0;  // seconds without getting closer before giving up
constexpr float kWaypointReach = 0.6f;
constexpr float kDirectSteer = 20.0f;     // closer than this with a clear straight line: no A*

double stat(const StatMap& s, const char* k, double def = 0.0)
{
    auto it = s.find(k);
    return it == s.end() ? def : it->second;
}

float flatDistance(const glm::vec3& a, const glm::vec3& b)
{
    const float dx = a.x - b.x, dz = a.z - b.z;
    return std::sqrt(dx * dx + dz * dz);
}

float yawTowards(const glm::vec3& from, const glm::vec3& to) { return std::atan2(to.x - from.x, -(to.z - from.z)); }

bool ranged(const CreatureDef& d) { return d.ai == "ranged" || d.ai == "caster" || d.ai == "support"; }

} // namespace

void GameServer::creatureHook(const Combatant& c, const Creature& cr, const char* hook, const std::map<std::string, double>& args)
{
    if (!m_scripts || cr.def->script.empty() || !m_scripts->hasHook(cr.def->script, hook)) return;
    script::ScriptTable ctx{{"creature", static_cast<double>(c.id)}, {"id", cr.def->id}, {"phase", static_cast<double>(cr.phase)},
        {"health", c.vitals.maxHealth > 0.0 ? c.vitals.health / c.vitals.maxHealth : 0.0}};
    if (const auto it = m_realms.find(cr.instance); it != m_realms.end()) ctx["heroic"] = it->second->heroic; // Stage 15
    for (const auto& [k, v] : args) ctx[k] = v;
    std::map<std::string, double> out;
    m_scripts->callHook(cr.def->script, hook, ctx, out);
}

void GameServer::setNoAggro(bool on)
{
    m_noAggro = on;
    if (on)
    {
        for (auto [e, c, cr] : m_reg.view<Combatant, Creature>().each())
        {
            for (auto it = cr.threat.begin(); it != cr.threat.end();)
            {
                const Combatant* t = combatantOf(it->first);
                it = (!t || t->isPlayer) ? cr.threat.erase(it) : std::next(it);
            }
            if (const Combatant* t = cr.target ? combatantOf(cr.target) : nullptr; t && t->isPlayer)
            {
                cr.target = 0;
                cr.windupUntil = -1.0;
                cr.path.clear();
                if (cr.cast.ability)
                {
                    Caster cs = casterFor(c, cr);
                    interruptCast(cs, "");
                }
                if (cr.state == AiState::Combat) cr.state = AiState::Idle;
            }
        }
    }
    for (auto& [_, p] : m_players) sendCharacterState(p);
}

void GameServer::creatureAggro(Combatant& c, Creature& cr, net::NetId target)
{
    if (cr.state == AiState::Combat || cr.evading) return;
    if (m_noAggro)
    {
        if (const Combatant* t = combatantOf(target); t && t->isPlayer) return;
    }
    if (noAggroFlagsAt(c.realm, c.position).noAggro)
    {
        if (const Combatant* t = combatantOf(target); t && t->isPlayer) return;
    }
    cr.state = AiState::Combat;
    cr.target = target;
    cr.threat[target] += 1.0;
    cr.lastCloser = m_now;
    cr.bestDistance = 1e9f;
    creatureHook(c, cr, "onAggro", {{"target", static_cast<double>(target)}});
    // The rest of its group (a camp, a dungeon room) comes too.
    if (cr.group < 0) return;
    std::vector<net::NetId> pulled;
    for (auto [e, oc, ocr] : m_reg.view<Combatant, Creature>().each())
        if (oc.id != c.id && oc.realm == c.realm && ocr.group == cr.group && ocr.state == AiState::Idle && oc.alive() && !ocr.evading)
            pulled.push_back(oc.id);
    for (net::NetId id : pulled)
    {
        const entt::entity e = entityOf(id);
        Combatant* oc = m_reg.try_get<Combatant>(e);
        Creature* ocr = m_reg.try_get<Creature>(e);
        if (oc && ocr) creatureAggro(*oc, *ocr, target);
    }
}

bool GameServer::creatureUseAbility(Combatant& c, Creature& cr, const Combatant* target)
{
    const CreatureDef& def = *cr.def;
    if (def.abilities.empty() || cr.cast.ability || m_now < cr.gcdUntil) return false;
    const double myHealth = c.vitals.maxHealth > 0.0 ? c.vitals.health / c.vitals.maxHealth : 1.0;
    const Realm& realm = realmOf(c);
    const glm::vec3 eye = c.position + glm::vec3(0.0f, c.size.y * 0.85f, 0.0f);

    // Support: the most hurt ally creature nearby (itself included).
    const Combatant* hurtAlly = nullptr;
    double hurtFrac = 1.0;
    if (def.ai == "support")
        for (const auto [e, oc, ocr] : m_reg.view<const Combatant, const Creature>().each())
        {
            if (!oc.alive() || oc.realm != c.realm || glm::length(oc.position - c.position) > 25.0f) continue;
            const double f = oc.vitals.maxHealth > 0.0 ? oc.vitals.health / oc.vitals.maxHealth : 1.0;
            if (f < hurtFrac)
            {
                hurtFrac = f;
                hurtAlly = &oc;
            }
        }

    struct Option { const AbilityDef* a; net::NetId target; glm::vec3 at; double weight; };
    std::vector<Option> options;
    for (const auto& ca : def.abilities)
    {
        const AbilityDef* a = m_content.combat.ability(ca.id);
        if (!a || !creatureCastBlocker(c, cr, *a).empty()) continue;
        const bool friendly = a->heals || a->targets == TargetFilter::Ally;
        const Combatant* t = friendly ? hurtAlly : target;
        if (friendly && !t && a->kind != AbilityKind::Self) continue;
        const double healthCheck = friendly && t ? (t->vitals.maxHealth > 0.0 ? t->vitals.health / t->vitals.maxHealth : 1.0) : myHealth;
        if (healthCheck > ca.belowHealth) continue;
        if (a->kind == AbilityKind::Self || a->kind == AbilityKind::SelfAoe)
        {
            if (a->kind == AbilityKind::SelfAoe && !friendly && (!target || flatDistance(target->position, c.position) > a->radius + target->size.x * 0.5f)) continue;
            options.push_back({a, c.id, c.position, ca.weight});
            continue;
        }
        if (!t) continue;
        const float d = glm::length(t->centre() - eye);
        const float reach = a->kind == AbilityKind::MeleeArc ? static_cast<float>(a->range) + t->size.x * 0.5f : static_cast<float>(a->range);
        if (d > reach || d < ca.minRange) continue;
        if (t->id != c.id && !lineOfSight(realm, eye, t->centre())) continue;
        options.push_back({a, t->id, t->centre(), ca.weight});
    }
    if (options.empty()) return false;

    // A script may pick (chooseAbility returns an ability id), else a weighted random choice.
    if (m_scripts && !def.script.empty() && m_scripts->hasHook(def.script, "chooseAbility"))
    {
        const script::ScriptTable ctx{{"creature", static_cast<double>(c.id)}, {"target", static_cast<double>(target ? target->id : 0)},
            {"phase", static_cast<double>(cr.phase)}};
        const auto picked = m_scripts->callHookStrings(def.script, "chooseAbility", ctx);
        if (!picked.empty() && !picked.front().empty())
        {
            if (picked.front() == "none") return false;
            for (const auto& o : options)
                if (o.a->id == picked.front()) return creatureCast(c, cr, *o.a, o.target, o.at);
        }
    }
    double total = 0.0;
    for (const auto& o : options) total += std::max(0.0, o.weight);
    if (total <= 0.0) return false;
    double roll = static_cast<double>(rollCount(0, 9999)) / 10000.0 * total;
    for (const auto& o : options)
    {
        roll -= std::max(0.0, o.weight);
        if (roll <= 0.0) return creatureCast(c, cr, *o.a, o.target, o.at);
    }
    return creatureCast(c, cr, *options.back().a, options.back().target, options.back().at);
}

bool GameServer::steerCreature(Combatant& c, Creature& cr, const glm::vec3& goal, float stopAt, CharacterInput& in, double now)
{
    const glm::vec3 pos = cr.body.position;
    const float dist = flatDistance(pos, goal);
    if (dist <= stopAt)
    {
        cr.path.clear();
        cr.pathFailed = false;
        return false;
    }
    nav::NavGrid& navGrid = *realmOf(c).nav;
    glm::vec3 next = goal;
    // Short and clear: walk straight at it. Otherwise follow an A* path (refreshed when the goal
    // moves or every second, within this tick's search budget).
    const bool direct = dist < kDirectSteer && navGrid.walkableLine(pos, goal);
    if (direct)
    {
        cr.path.clear();
        cr.pathFailed = false;
    }
    else
    {
        const bool goalMoved = flatDistance(cr.pathGoal, goal) > kRepathMove;
        if (goalMoved) cr.pathFailed = false;
        // A used-up path is searched again at once, unless the last search already found no way
        // closer: then only once a second (the world may have changed), not every tick. A path to
        // a goal that hasn't moved stays good: the once-a-second refresh is for a chase (the goal
        // drifting less than kRepathMove), a creature that's stuck, or one with no way yet. Before,
        // every walker (wandering mobs, townsfolk) searched again each second, and with a few
        // hundred of them the search budget was spent every tick (the 128-player load test).
        // A walker (chasing nobody) at the end of a partial path waits kWalkerRetry before searching
        // on from there: its goal is far or walled off, and each such search spends maxNodes.
        const bool usedUp = cr.path.empty() || cr.pathIndex >= cr.path.size();
        const bool walker = cr.target == 0;
        const bool waitRetry = walker && cr.pathPartial && now < cr.nextRepath;
        const bool refresh = now >= cr.nextRepath && (cr.target != 0 || cr.lastMoved < 0.02f || cr.pathFailed);
        const bool stale = goalMoved || refresh || (usedUp && !cr.pathFailed && !waitRetry);
        if (stale && m_pathBudget > 0)
        {
            --m_pathBudget;
            const u64 columnsBefore = navGrid.stats().columnsBuilt;
            nav::PathQuery q;
            q.maxRadius = std::max(48.0f, static_cast<float>(cr.def->leashRadius) + 16.0f);
            q.arriveBeside = true; // a walker one cell short of its goal is there (kArrive, attack range)
            auto path = navGrid.findPath(pos, goal, q);
            ++m_pathSearches;
            // Searches cost anything from a few nodes to maxNodes, plus every nav column they're the
            // first to touch: past this tick's work, the rest wait for the next.
            m_pathWork += static_cast<int>(path.expanded + (navGrid.stats().columnsBuilt - columnsBefore) * kColumnNodes);
            if (m_pathWork >= kPathWorkPerTick) m_pathBudget = 0;
            cr.path = std::move(path.points);
            cr.pathIndex = 0;
            cr.pathGoal = goal;
            cr.pathFailed = cr.path.empty(); // no route, or already as close as it can get
            cr.pathPartial = path.partial;
            cr.nextRepath = now + (walker && (path.partial || cr.pathFailed) ? kWalkerRetry : kRepathInterval);
            if (m_cfg.debugPaths)
            { // Dev overlay: who's walking where
                net::DebugPath dp{c.id, cr.path};
                if (dp.points.size() > net::kMaxDebugPathPoints) dp.points.resize(net::kMaxDebugPathPoints);
                const net::Packet pk = net::encode(dp);
                for (auto& [_, p] : m_players)
                    if (p.realm == c.realm && p.view->knows(c.id)) m_host.send(p.clientId, net::Channel::Control, pk, true);
            }
        }
        while (cr.pathIndex < cr.path.size() && flatDistance(pos, cr.path[cr.pathIndex]) < kWaypointReach) ++cr.pathIndex;
        if (cr.pathIndex < cr.path.size()) next = cr.path[cr.pathIndex];
        // At the end of a partial path, or no way closer at all: stop rather than walk straight at
        // the goal into whatever is in the way (a stall counter, a wall). Only with no search yet
        // (waiting for this tick's budget) does it head straight for the goal meanwhile.
        else if (!cr.path.empty() || cr.pathFailed) return false;
    }
    in.yaw = c.yaw = yawTowards(pos, next);
    in.move = {0.0f, 1.0f};
    // Steps and ramps are automatic. Jump when the next waypoint is up a block, or when stuck, but
    // only where the nav grid says the block ahead can be jumped onto: never at a wall or counter
    // it can't clear.
    if (cr.body.onGround && ((next.y - pos.y > 0.55f && flatDistance(pos, next) < 1.6f) || cr.lastMoved < 0.02f))
    {
        const float ax = next.x - pos.x, az = next.z - pos.z;
        const glm::vec3 ahead = pos + (std::abs(ax) >= std::abs(az) ? glm::vec3(ax >= 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 0.0f, az >= 0.0f ? 1.0f : -1.0f));
        if (navGrid.canJumpTo(pos, ahead)) in.jump = true;
    }
    return true;
}

void GameServer::tickCreature(Combatant& c, Creature& cr, double now, const VoxelCollision& collision)
{
    const CreatureDef& def = *cr.def;
    const double dt = 1.0 / static_cast<double>(std::max<u32>(1, m_cfg.host.tickRate));
    if (!c.alive()) return;
    Realm& realm = realmOf(c);
    if (!realm.world->columnReadyAt(cr.body.position.x, cr.body.position.z)) return; // frozen until its ground exists
    CharacterParams params = m_simCfg.params;
    params.halfWidth = def.size.x * 0.5f;
    params.height = def.size.y;
    if (!cr.settled)
    {
        if (realm.dungeonGen)
        {
            if (collision.overlapsSolid(characterBox(cr.body.position, params)))
            {
                if (const auto spot = findClearSpawnSpot(realm, cr.body.position, cr.home, params))
                {
                    cr.body.position = *spot;
                    c.position = *spot;
                    if (flatDistance(cr.home, *spot) > 0.1f && collision.overlapsSolid(characterBox(cr.home, params))) cr.home = *spot;
                }
            }
        }
        else
        {
            for (int i = 0; i < 64 && collision.overlapsSolid(characterBox(cr.body.position, params)); ++i) cr.body.position.y += 1.0f;
        }
        cr.settled = true;
    }

    // Dummies heal back to full once nobody has hit them for a while.
    if (def.dummy && !c.inCombat(now) && now - c.lastHostile > def.resetAfter) c.vitals.health = c.vitals.maxHealth;

    // ---- target ----
    const NoAggroFlags zf = noAggroFlagsAt(c.realm, c.position);
    const glm::vec3 eye = c.position + glm::vec3(0.0f, c.size.y * 0.85f, 0.0f);
    auto valid = [&](net::NetId id, float maxDist) -> const Combatant*
    {
        const Combatant* t = combatantOf(id);
        // Players, and (Stage 11) creatures it's hostile to: guards and the monsters they fight. npcs pick no fights.
        if (!t || t->id == c.id || !t->alive() || t->realm != c.realm || !hostile(c, *t)) return nullptr;
        if ((m_noAggro || zf.noAggro) && t->isPlayer) return nullptr;
        const float d = glm::length(t->position - c.position);
        if (d > maxDist) return nullptr;
        // Stage 14: a hidden player is noticed only close up (alert creatures: a little further in front).
        if (t->statuses.hidden() && d > kHiddenNotice)
        {
            const glm::vec3 to = t->position - c.position;
            const bool inFront = d > 1e-3f && glm::dot(yawForward(c.yaw), to / d) > 0.5f;
            if (!(def.alert && inFront && d <= kHiddenNoticeAlert)) return nullptr;
        }
        return t;
    };
    const float aggro = def.dummy ? static_cast<float>(def.attackRange + 0.5) : static_cast<float>(def.aggroRadius);
    const float leash = static_cast<float>(def.leashRadius);
    if (!def.dummy && !cr.evading && cr.state == AiState::Combat)
    {
        // Leash: too far from home, or chasing without getting any closer for a while.
        const bool tooFar = flatDistance(c.position, cr.home) > leash;
        const bool stuck = now - cr.lastCloser > kNoProgressLeash;
        if (tooFar || stuck)
        {
            cr.evading = true;
            cr.state = AiState::Evade;
            cr.target = 0;
            cr.threat.clear();
            cr.windupUntil = -1.0;
            cr.path.clear();
            if (cr.cast.ability)
            {
                Caster cs = casterFor(c, cr);
                interruptCast(cs, "");
            }
        }
    }
    const Combatant* target = nullptr;
    if (!cr.evading && !def.passive) // passive creatures (Stage 11 escorts) never pick a fight
    {
        if (const EntityRef taunter = c.statuses.taunter()) target = valid(static_cast<net::NetId>(taunter), leash + 10.0f);
        if (!target && cr.target) target = valid(cr.target, std::max(leash + 10.0f, aggro * 2.0f));
        if (!target)
        {
            // Highest threat first, then the nearest player it can see in aggro range.
            double best = 0.0;
            for (const auto& [id, t] : cr.threat)
                if (const Combatant* cand = valid(id, leash + 10.0f); cand && t > best)
                {
                    best = t;
                    target = cand;
                }
            float nearest = aggro;
            if (!target)
                for (const PlayerSpot& p : m_playerSpots)
                {
                    // Out of aggro range is the common case (a few hundred creatures, 128 players):
                    // skip it before looking the player's combatant up.
                    const glm::vec3 off = p.position - c.position;
                    if (p.realm != c.realm || glm::dot(off, off) > aggro * aggro) continue;
                    if (const Combatant* cand = valid(p.id, aggro))
                    {
                        const float d = glm::length(cand->position - c.position);
                        if (d <= nearest && (def.dummy || lineOfSight(realm, eye, cand->centre())))
                        {
                            nearest = d;
                            target = cand;
                        }
                    }
                }
            // Guards (Stage 11) also look round for monsters, twice a second; a player Hostile to
            // them, found above, comes first.
            if (!target && def.guard && now >= cr.nextScan)
            {
                cr.nextScan = now + kGuardScanInterval;
                for (auto [oe, oc] : m_reg.view<Combatant>().each())
                {
                    if (oc.isPlayer) continue;
                    if (const Combatant* cand = valid(oc.id, aggro))
                    {
                        const float d = glm::length(cand->position - c.position);
                        if (d <= nearest && lineOfSight(realm, eye, cand->centre()))
                        {
                            nearest = d;
                            target = cand;
                        }
                    }
                }
            }
        }
    }
    if (target && cr.state == AiState::Idle && !def.dummy) creatureAggro(c, cr, target->id);
    cr.target = target ? target->id : 0;
    if (!target && cr.windupUntil < 0.0)
    {
        cr.threat.clear();
        if (cr.state == AiState::Combat) cr.state = AiState::Idle;
    }
    if (target)
    {
        // Progress toward the target, in 3D: standing under a player on a pillar isn't reaching them.
        const float d = glm::length(target->position - c.position);
        if (d < cr.bestDistance - 0.5f || d <= def.attackRange + 0.5 || (ranged(def) && d <= def.preferredRange + 1.0))
        {
            cr.bestDistance = d;
            cr.lastCloser = now;
        }
    }

    // ---- Lua onTick ----
    if (now >= cr.nextThink)
    {
        cr.nextThink = now + kThinkInterval;
        creatureHook(c, cr, "onTick", {{"target", static_cast<double>(target ? target->id : 0)}});
        target = cr.target ? combatantOf(cr.target) : nullptr; // a script may have changed things
        if (!c.alive()) return;
    }

    const bool stunned = c.statuses.stunned();
    const bool rooted = c.statuses.rooted();

    // ---- melee swing: telegraphed wind-up, then it lands on whoever is still in the arc ----
    const bool swings = def.damage > 0.0 && (def.ai == "melee" || def.dummy);
    if (cr.windupUntil >= 0.0 && stunned) cr.windupUntil = -1.0; // a stun interrupts
    if (cr.windupUntil >= 0.0 && now >= cr.windupUntil)
    {
        cr.windupUntil = -1.0;
        cr.nextAttack = now + def.attackInterval;
        // Every enemy player in the arc, and its target if that's a creature (Stage 11: guards and
        // the monsters they fight). A guard's swing never lands on a player it isn't hostile to.
        std::vector<net::NetId> victims;
        for (auto& [_, p] : m_players) victims.push_back(p.id);
        if (const Combatant* t = cr.target ? combatantOf(cr.target) : nullptr; t && !t->isPlayer) victims.push_back(cr.target);
        const net::NetId self = c.id;
        for (net::NetId vid : victims)
        {
            Combatant* victim = combatantOf(vid);
            if (!victim || !victim->alive() || victim->realm != c.realm || !hostile(c, *victim)) continue;
            if ((m_noAggro || zf.noAggro) && victim->isPlayer) continue;
            if (std::abs(victim->position.y - c.position.y) > 2.5f) continue;
            if (!insideArc(c.position, cr.windupYaw, victim->position, static_cast<float>(def.attackRange + 0.4), static_cast<float>(def.attackArc))) continue;
            HitSpec h;
            h.power = def.damage;
            h.type = DamageType::Physical;
            applyHit(self, vid, h);
            if (const Combatant* me = combatantOf(self); !me || !me->alive()) return; // a reflected blow killed it
        }
    }
    const bool windingUp = cr.windupUntil >= 0.0;
    const bool casting = cr.cast.ability != nullptr;

    // ---- abilities ----
    if (target && !windingUp && !casting && !stunned)
    {
        creatureUseAbility(c, cr, target);
        if (!c.alive()) return;
    }
    else if (!target && !casting && !stunned && def.ai == "support" && cr.state != AiState::Evade)
    {
        creatureUseAbility(c, cr, nullptr); // heal up between fights
    }

    // ---- movement ----
    CharacterInput in;
    in.yaw = c.yaw;
    bool moving = false;
    // Stage 11: shift staff (npcs that stand by default) walk to and from their posts at a stroll.
    const double moveSpeed = def.moveSpeed > 0.0 ? def.moveSpeed : cr.folk ? kStaffWalkSpeed :
                                                                             0.0;
    const bool canMove = moveSpeed > 0.0 && !stunned && !rooted && !zf.immobile && !windingUp && !cr.cast.ability;
    if (target)
    {
        const float d = flatDistance(c.position, target->position);
        if (!windingUp) in.yaw = c.yaw = yawTowards(c.position, target->position);
        if (swings && !windingUp && !stunned && !cr.cast.ability && d <= def.attackRange && now >= cr.nextAttack)
        {
            cr.windupUntil = now + def.windup;
            cr.windupYaw = c.yaw;
            // Observers see the telegraph through the Windup state bit (its length is in the creature data).
        }
        if (canMove)
        {
            if (ranged(def))
            {
                const bool sees = lineOfSight(realm, eye, target->centre());
                if (d < def.fleeRange)
                {
                    // Back off: a few metres straight away from the target, if that ground is walkable.
                    glm::vec3 away = c.position - target->position;
                    away.y = 0.0f;
                    if (glm::length(away) > 1e-3f)
                    {
                        const glm::vec3 to = c.position + glm::normalize(away) * 4.0f;
                        if (realm.nav->walkableLine(c.position, to))
                        {
                            moving = steerCreature(c, cr, to, 0.5f, in, now);
                            if (moving) in.yaw = c.yaw; // (steerCreature faces where it walks)
                        }
                    }
                }
                else if (d > def.preferredRange || !sees)
                {
                    moving = steerCreature(c, cr, target->position, sees ? static_cast<float>(def.preferredRange) : 2.0f, in, now);
                }
            }
            else
            {
                moving = steerCreature(c, cr, target->position, static_cast<float>(def.attackRange * 0.75), in, now);
            }
        }
    }
    else if (cr.folk)
    {
        // Stage 11: a patrolling guard that gave up a chase heals and walks on; its leash runs from
        // wherever its next fight starts.
        if (cr.evading)
        {
            cr.evading = false;
            cr.state = AiState::Idle;
            c.vitals.health = c.vitals.maxHealth;
            purgeStatuses(c, true, "removed");
            cr.lastCloser = now;
        }
        cr.home = c.position;
        if (canMove) moving = tickFolk(c, cr, in, now); // townsfolk walk their town (GameServerTowns.cpp)
    }
    else if (!def.dummy && (cr.evading || (!cr.wanderer && def.patrolRadius <= 0.0 && flatDistance(c.position, cr.home) > 1.0f)))
    {
        if (canMove || cr.evading) moving = steerCreature(c, cr, cr.home, 0.8f, in, now);
        if (!moving && cr.evading && flatDistance(c.position, cr.home) > 1.5f && now - cr.lastCloser > 15.0)
        {
            cr.body = {}; // can't find the way home: put it back
            cr.body.position = cr.home;
            moving = false;
        }
    }
    else if (cr.wanderer && canMove)
    { // Wandering mobs roam with no fixed home (GameServerWander.cpp).
        if (now >= cr.nextPatrol) pickWanderTarget(c, cr, now);
        moving = flatDistance(c.position, cr.patrolTarget) > 1.0f && steerCreature(c, cr, cr.patrolTarget, 0.8f, in, now);
    }
    else if (!def.dummy && def.patrolRadius > 0.0 && canMove)
    {
        // Wander around home.
        if (now >= cr.nextPatrol)
        {
            const float a = static_cast<float>(rollCount(0, 6283)) / 1000.0f;
            const float r = static_cast<float>(def.patrolRadius) * static_cast<float>(rollCount(20, 100)) / 100.0f;
            cr.patrolTarget = cr.home + glm::vec3(std::cos(a) * r, 0.0f, std::sin(a) * r);
            cr.nextPatrol = now + 4.0 + static_cast<double>(rollCount(0, 4000)) / 1000.0;
        }
        moving = steerCreature(c, cr, cr.patrolTarget, 0.8f, in, now);
        if (def.npc)
        { // Ranch animals (docs/TOWNS.md) never hop their fence: stuck, they turn and pick another spot.
            in.jump = false;
            if (moving && cr.lastMoved < 0.02f) cr.nextPatrol = now;
        }
    }
    if (!target && !moving)
    {
        if (cr.evading && flatDistance(c.position, cr.home) <= 1.5f)
        {
            cr.evading = false;
            cr.state = AiState::Idle;
            c.vitals.health = c.vitals.maxHealth;
            purgeStatuses(c, true, "removed");
            cr.lastCloser = now;
        }
        if (def.dummy) c.yaw = cr.homeYaw;
    }
    if (zf.immobile || !(moving && (canMove || cr.evading)))
    {
        in.move = {0.0f, 0.0f};
        in.jump = false;
    }
    params.walkSpeed = params.sprintSpeed = static_cast<float>(moveSpeed * stat(c.stats, "move_speed", 1.0) * (cr.evading ? 1.6 : 1.0));
    const glm::vec3 before = cr.body.position;
    if ((!zf.immobile && moveSpeed > 0.0) || !cr.body.onGround) stepCharacter(cr.body, in, static_cast<float>(dt), collision, params);
    cr.lastMoved = flatDistance(before, cr.body.position);
    if (moving && cr.lastMoved < 0.02f) cr.nextRepath = std::min(cr.nextRepath, now + 0.5); // stuck: rethink the path soon
    if (cr.body.position.y < static_cast<float>(kWorldMinY))
    { // fell out: home
        cr.body = {};
        cr.body.position = cr.home;
    }
    c.position = cr.body.position;
    if (!cr.cast.ability) c.castAbility = 0;
}

} // namespace bq::sim
