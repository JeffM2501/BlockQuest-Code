// GameServer, Stage 4 abilities: cast requests, cast times and channels, the six ability kinds,
// lag-compensated melee and soft lock, server-simulated projectiles, ground AoEs, Lua hooks and
// the combat Lua API. See docs/COMBAT.md and ADR-0016 / ADR-0017.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"
#include "bq/items/Crafting.h"
#include "bq/script/ScriptHost.h"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <sol/sol.hpp>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <cmath>

namespace bq::sim
{

namespace
{

constexpr float kMaxCameraDistance = 18.0f; // aim origins further than this from the head aren't trusted
constexpr float kSoftLockDegrees = 8.0f;
constexpr float kProjectileRadius = 0.2f;
constexpr float kCastMoveTolerance = 0.4f;   // metres a caster may drift before a cast breaks

double stat(const StatMap& s, const char* k, double def = 0.0)
{
    auto it = s.find(k);
    return it == s.end() ? def : it->second;
}

const char* resourceName(ResourceKind k) { return k == ResourceKind::Mana ? "mana" : "stamina"; }

bool isBasic(const AbilityDef& a) { return a.id == "strike" || a.id == "shoot" || a.id == "bolt"; }

} // namespace

// ---- helpers ----------------------------------------------------------------------------------

bool GameServer::lineOfSight(const Realm& r, const glm::vec3& a, const glm::vec3& b) const
{
    const glm::vec3 d = b - a;
    const float len = glm::length(d);
    if (len < 1e-3f) return true;
    VoxelCollision collision(*r.world, &m_content.blockRegistry);
    const auto hit = collision.raycast(a, d / len, len, true);
    return !hit || hit->distance >= len - 0.3f;
}

GameServer::Caster GameServer::casterFor(Player& p)
{
    Caster c;
    c.id = p.id;
    c.me = combatantOf(p.id);
    c.player = &p;
    c.eye = p.sim.state.position + glm::vec3(0.0f, m_simCfg.params.eyeHeight, 0.0f);
    c.yaw = p.sim.yaw;
    return c;
}

GameServer::Caster GameServer::casterFor(Combatant& me, Creature& cr) const
{
    Caster c;
    c.id = me.id;
    c.me = &me;
    c.creature = &cr;
    c.eye = me.position + glm::vec3(0.0f, me.size.y * 0.85f, 0.0f);
    c.yaw = me.yaw;
    return c;
}

glm::vec3 GameServer::aimPoint(const Caster& cs, const net::CastRequest& req, float range, net::NetId* hitEntity) const
{
    const glm::vec3 eye = cs.eye;
    glm::vec3 origin = req.origin;
    if (glm::length(origin - eye) > kMaxCameraDistance) origin = eye;
    const float maxT = glm::length(origin - eye) + range;
    float best = maxT;
    if (hitEntity) *hitEntity = 0;
    const u32 realmId = cs.me->realm;
    VoxelCollision collision(*realm(realmId).world, &m_content.blockRegistry);
    if (auto hit = collision.raycast(origin, req.dir, maxT, true)) best = hit->distance;
    for (const auto [e, c] : m_reg.view<const Combatant>().each())
    {
        if (c.id == cs.id || !c.alive() || c.realm != realmId) continue;
        if (auto t = rayBox(origin, req.dir, best, c.position, c.size); t && *t < best)
        {
            best = *t;
            if (hitEntity) *hitEntity = c.id;
        }
    }
    glm::vec3 point = origin + req.dir * best;
    if (glm::length(point - eye) > range) point = eye + glm::normalize(point - eye) * range;
    return point;
}

net::NetId GameServer::softLock(const Caster& cs, const AbilityDef& a, const net::CastRequest& req) const
{
    if (!req.hint) return 0;
    const Combatant* me = cs.me;
    const Combatant* t = combatantOf(req.hint);
    if (!me || !t || !t->alive() || t->realm != me->realm) return 0;
    const bool enemy = hostile(*me, *t);
    if (t->id == me->id) return a.targets == TargetFilter::Enemy ? 0 : t->id;
    if ((a.targets == TargetFilter::Enemy) != enemy) return 0;
    // Players: rewound to what they saw, inside a narrow cone of their aim. Creatures pick their
    // target on the server, so only range and line of sight apply.
    const u32 tick = cs.player ? rewindTick(m_tick, req.viewTick) : m_tick;
    const glm::vec3 feet = t->history.at(tick).value_or(t->position);
    const glm::vec3 centre = feet + glm::vec3(0.0f, t->size.y * 0.5f, 0.0f);
    const float dist = glm::length(centre - cs.eye);
    if (dist > static_cast<float>(a.range) + t->size.x) return 0;
    if (cs.player)
    {
        glm::vec3 origin = glm::length(req.origin - cs.eye) > kMaxCameraDistance ? cs.eye : req.origin;
        const glm::vec3 to = centre - origin;
        const float toLen = glm::length(to);
        if (toLen > 1e-3f)
        {
            const float angle = glm::degrees(std::acos(std::clamp(glm::dot(to / toLen, req.dir), -1.0f, 1.0f)));
            const float allowance = kSoftLockDegrees + glm::degrees(std::atan2(t->size.x, toLen));
            if (angle > allowance) return 0;
        }
    }
    if (!lineOfSight(realm(me->realm), cs.eye, centre)) return 0;
    return t->id;
}

void GameServer::sendCastEvent(net::NetId casterId, const net::CastEvent& ev)
{
    const net::Packet own = net::encode(ev);
    net::CastEvent others = ev;
    others.seq = 0;
    others.reason.clear();
    const net::Packet theirs = net::encode(others);
    for (auto& [_, p] : m_players)
    {
        if (p.id == casterId) m_host.send(p.clientId, net::Channel::Control, own, true);
        else if (ev.phase != net::CastPhase::Rejected && p.view->knows(casterId)) m_host.send(p.clientId, net::Channel::Control, theirs, true);
    }
}

// ---- requests ---------------------------------------------------------------------------------

std::string GameServer::castBlocker(Player& p, const AbilityDef& a) const
{
    const Combatant* c = combatantOf(p.id);
    if (!c || !c->alive()) return "You are dead";
    if (c->statuses.stunned()) return "You are stunned";
    if (c->statuses.silenced() && (a.damageType == DamageType::Magic || a.heals || a.resource == ResourceKind::Mana)) return "You are silenced";
    if (p.cast.ability) return "Already casting";
    if (p.use.active) return "You're using an item"; // Stage 9 consumable with a cast time
    if (a.globalCooldown && m_now < p.gcdUntil) return "Not ready yet";
    if (auto it = p.cooldownUntil.find(&a); it != p.cooldownUntil.end() && m_now < it->second) return a.name + " isn't ready yet";
    if (!hasWeaponFor(p.inv, m_content.items, a.weapon))
    {
        if (a.weapon == "shield") return a.name + " needs a shield";
        return a.name + " needs a " + a.weapon + (a.weapon == "melee" ? " weapon" : "");
    }
    if (c->vitals.resource(a.resource) + 1e-9 < a.cost * talentModOf(p.id, a).cost) return std::string("Not enough ") + resourceName(a.resource);
    if (m_scripts && !a.script.empty() && m_scripts->hasHook(a.script, "canCast"))
    {
        const script::ScriptTable ctx{{"player", static_cast<double>(p.id)}, {"ability", a.id}};
        auto out = m_scripts->callHookStrings(a.script, "canCast", ctx);
        if (!out.empty() && !out.front().empty()) return out.front();
    }
    return {};
}

std::string GameServer::creatureCastBlocker(const Combatant& c, const Creature& cr, const AbilityDef& a) const
{
    if (!c.alive()) return "dead";
    if (c.statuses.stunned()) return "stunned";
    if (c.statuses.silenced() && (a.damageType == DamageType::Magic || a.heals)) return "silenced";
    if (cr.cast.ability) return "casting";
    if (a.globalCooldown && m_now < cr.gcdUntil) return "gcd";
    if (auto it = cr.cooldownUntil.find(&a); it != cr.cooldownUntil.end() && m_now < it->second) return "cooldown";
    return {};
}

void GameServer::handleCast(Player& p, const net::CastRequest& req)
{
    const AbilityDef* a = m_content.combat.abilityByHash(req.ability);
    auto reject = [&](std::string why)
    {
        net::CastEvent ev;
        ev.caster = p.id;
        ev.ability = req.ability;
        ev.phase = net::CastPhase::Rejected;
        ev.seq = req.seq;
        ev.reason = std::move(why);
        sendCastEvent(p.id, ev);
    };
    if (!a) return reject("Unknown ability");
    if (std::find(p.known.begin(), p.known.end(), a) == p.known.end()) return reject("You don't know " + a->name);
    if (auto why = castBlocker(p, *a); !why.empty()) return reject(why);
    if (a->effect == "recall" && p.realm != kOverworld) return reject("You can't recall from here");
    Caster cs = casterFor(p);
    // Targeted abilities need a target before anything is spent.
    if (a->kind == AbilityKind::Targeted && !softLock(cs, *a, req) && !(a->targets == TargetFilter::Ally || a->heals))
        return reject("No target (point at an enemy)");
    beginAbility(cs, *a, req);
}

bool GameServer::creatureCast(Combatant& c, Creature& cr, const AbilityDef& a, net::NetId target, const glm::vec3& aimAt)
{
    if (!creatureCastBlocker(c, cr, a).empty()) return false;
    Caster cs = casterFor(c, cr);
    net::CastRequest req;
    req.ability = ItemDatabase::hashId(a.id);
    req.viewTick = m_tick;
    req.origin = cs.eye;
    glm::vec3 to = aimAt;
    if (const Combatant* t = target ? combatantOf(target) : nullptr) to = t->centre();
    const glm::vec3 d = to - cs.eye;
    req.dir = glm::length(d) > 1e-3f ? glm::normalize(d) : yawForward(c.yaw);
    req.hint = target;
    if (a.kind == AbilityKind::Targeted && !softLock(cs, a, req) && !(a.targets == TargetFilter::Ally || a.heals)) return false;
    if (m_scripts && !a.script.empty() && m_scripts->hasHook(a.script, "canCast"))
    {
        const script::ScriptTable ctx{{"player", static_cast<double>(c.id)}, {"ability", a.id}};
        auto out = m_scripts->callHookStrings(a.script, "canCast", ctx);
        if (!out.empty() && !out.front().empty()) return false;
    }
    beginAbility(cs, a, req);
    return true;
}

void GameServer::beginAbility(Caster& cs, const AbilityDef& a, const net::CastRequest& req)
{
    Combatant& c = *cs.me;
    ActiveCast& cast = cs.cast();
    // Stage 14: casting ends hiding, unless it's what hides you.
    if (c.statuses.hidden() && std::none_of(a.selfStatuses.begin(), a.selfStatuses.end(), [&](const std::string& s)
    {
        const StatusDef* d = m_content.combat.status(s);
        return d && d->hidden;
    }))
        breakHidden(cs.id);
    dismountEntity(cs.id, nullptr); // Stage 15: attacking or casting gets you off your mount
    if (a.globalCooldown) cs.gcd() = m_now + m_content.combat.progression().globalCooldown;
    if (a.castTime > 0.0)
    {
        cast = {&a, req, c.position, m_now + a.castTime, 0.0, false};
        c.castAbility = ItemDatabase::hashId(a.id);
        c.castEnd = cast.end;
        net::CastEvent ev{cs.id, req.ability, net::CastPhase::Start, static_cast<f32>(a.castTime), softLock(cs, a, req), {}, req.seq, {}};
        sendCastEvent(cs.id, ev);
        return;
    }
    if (a.channel > 0.0)
    {
        // Channels pay and start their cooldown up front, then tick until they end or break.
        const AbilityTalentMod mod = talentModOf(cs.id, a); // Stage 14: talents
        if (cs.player) c.vitals.spend(a.resource, a.cost * mod.cost);
        if (a.cooldown > 0.0) cs.cooldowns()[&a] = m_now + a.cooldown * mod.cooldown;
        cast = {&a, req, c.position, m_now + a.channel, m_now, true};
        c.castAbility = ItemDatabase::hashId(a.id);
        c.castEnd = cast.end;
        for (const auto& s : a.selfStatuses)
            if (const StatusDef* d = m_content.combat.status(s)) applyStatus(cs.id, *d, cs.id);
        sendCastEvent(cs.id, {cs.id, req.ability, net::CastPhase::Start, static_cast<f32>(a.channel), 0, {}, req.seq, {}});
        return;
    }
    executeAbility(cs, a, req, false);
}

void GameServer::interruptCast(Caster& cs, const std::string& why)
{
    ActiveCast& cast = cs.cast();
    if (!cast.ability) return;
    const u32 h = ItemDatabase::hashId(cast.ability->id);
    sendCastEvent(cs.id, {cs.id, h, net::CastPhase::Interrupt, 0.0f, 0, {}, cast.req.seq, why});
    cast = {};
    if (cs.me) cs.me->castAbility = 0;
}

// ---- effects ----------------------------------------------------------------------------------

void GameServer::hitWith(net::NetId casterId, const AbilityDef& a, net::NetId target)
{
    HitSpec h;
    const double talentPower = talentModOf(casterId, a).power; // Stage 14: talents
    h.power = a.power * talentPower;
    h.coeff = a.coeff * talentPower;
    h.type = a.damageType;
    h.heal = a.heals;
    h.what = ItemDatabase::hashId(a.id);
    h.canBlock = a.damageType == DamageType::Physical;
    h.threat = a.threat;
    if (m_scripts && !a.script.empty() && m_scripts->hasHook(a.script, "modifyDamage"))
    {
        std::map<std::string, double> v{{"power", h.power}, {"coeff", h.coeff}};
        const script::ScriptTable ctx{{"player", static_cast<double>(casterId)}, {"target", static_cast<double>(target)}, {"ability", a.id}};
        m_scripts->callHook(a.script, "modifyDamage", ctx, v);
        h.power = std::max(0.0, v["power"]);
        h.coeff = std::max(0.0, v["coeff"]);
    }
    double amount = 0.0;
    bool landed = true;
    if (a.power > 0.0 || a.coeff > 0.0)
    {
        const auto r = applyHit(casterId, target, h);
        if (!r) return;
        amount = r->amount;
        landed = r->kind != HitKind::Dodged && r->kind != HitKind::Immune;
    }
    if (landed)
        for (const auto& s : a.statuses)
            if (const StatusDef* d = m_content.combat.status(s))
            {
                const Combatant* me = combatantOf(casterId);
                const Combatant* t = combatantOf(target);
                if (me && t && (hostile(*me, *t) == d->harmful || target == casterId)) applyStatus(target, *d, casterId);
            }
    if (m_scripts && !a.script.empty() && m_scripts->hasHook(a.script, "onHit"))
    {
        std::map<std::string, double> v{{"amount", amount}};
        const script::ScriptTable ctx{{"player", static_cast<double>(casterId)}, {"target", static_cast<double>(target)}, {"ability", a.id}};
        m_scripts->callHook(a.script, "onHit", ctx, v);
    }
}

void GameServer::executeAbility(Caster& cs, const AbilityDef& a, const net::CastRequest& req, bool channelTick)
{
    Combatant& me = *cs.me;
    Realm& realm = realmOf(me);
    const glm::vec3 eye = cs.eye;
    const auto filterOk = [&](const Combatant& t)
    {
        if (!t.alive() || t.realm != me.realm) return false;
        if (a.targets == TargetFilter::Enemy) return hostile(me, t);
        return !hostile(me, t); // allies (including yourself)
    };

    glm::vec3 point = eye + req.dir * static_cast<float>(a.range);
    net::NetId target = 0;
    if (!channelTick)
    {
        // Pay, start cooldowns, tell everyone, run onCast.
        const AbilityTalentMod mod = talentModOf(cs.id, a); // Stage 14: talents
        if (cs.player) me.vitals.spend(a.resource, a.cost * mod.cost);
        double cd = a.cooldown * mod.cooldown;
        if (isBasic(a)) cd = std::max(0.25, cd / std::max(0.2, stat(me.stats, "attack_speed", 1.0)));
        if (cd > 0.0) cs.cooldowns()[&a] = m_now + cd;
        for (const auto& s : a.selfStatuses)
            if (const StatusDef* d = m_content.combat.status(s)) applyStatus(cs.id, *d, cs.id);
        if (a.kind == AbilityKind::Targeted) target = softLock(cs, a, req);
        if (a.kind == AbilityKind::GroundAoe || a.kind == AbilityKind::Projectile) point = aimPoint(cs, req, static_cast<float>(a.range), nullptr);
        if (cs.creature && a.kind == AbilityKind::GroundAoe && req.hint)
            if (const Combatant* t = combatantOf(req.hint)) point = t->position; // creatures drop it on their target
        net::CastEvent ev{cs.id, req.ability, net::CastPhase::Complete, static_cast<f32>(cd), target, point, req.seq, {}};
        if (a.kind == AbilityKind::GroundAoe) ev.duration = static_cast<f32>(a.delay); // observers draw the telegraph
        sendCastEvent(cs.id, ev);
        const char* who = cs.player ? "player" : "creature";
        m_events.emit(GameEvent::OnAbilityCast, {{who, static_cast<double>(cs.id)}, {"ability", a.id}, {"target", static_cast<double>(target)}});
        if (m_scripts && !a.script.empty() && m_scripts->hasHook(a.script, "onCast"))
        {
            std::map<std::string, double> v{{"x", point.x}, {"y", point.y}, {"z", point.z}};
            const script::ScriptTable ctx{{"player", static_cast<double>(cs.id)}, {"ability", a.id}, {"target", static_cast<double>(target)}};
            m_scripts->callHook(a.script, "onCast", ctx, v);
        }
    }

    switch (a.kind)
    {
        case AbilityKind::MeleeArc:
        {
            // Lag-compensated for players: targets where the attacker saw them.
            const u32 tick = cs.player ? rewindTick(m_tick, req.viewTick) : m_tick;
            const glm::vec3 flat = glm::length(glm::vec2(req.dir.x, req.dir.z)) > 1e-3f ? glm::normalize(glm::vec3(req.dir.x, 0.0f, req.dir.z)) : yawForward(cs.yaw);
            const float yaw = std::atan2(flat.x, -flat.z);
            std::vector<net::NetId> hits;
            for (const auto [e, t] : m_reg.view<const Combatant>().each())
            {
                if (t.id == cs.id || !filterOk(t)) continue;
                const glm::vec3 feet = t.history.at(tick).value_or(t.position);
                if (std::abs(feet.y - me.position.y) > 2.5f) continue;
                if (!insideArc(me.position, yaw, feet, static_cast<float>(a.range) + t.size.x * 0.5f, static_cast<float>(a.arcDegrees))) continue;
                if (!lineOfSight(realm, eye, feet + glm::vec3(0.0f, t.size.y * 0.5f, 0.0f))) continue;
                hits.push_back(t.id);
            }
            for (net::NetId id : hits) hitWith(cs.id, a, id);
            break;
        }
        case AbilityKind::Projectile:
        {
            if (channelTick) point = aimPoint(cs, req, static_cast<float>(a.range), nullptr);
            if (const net::NetId lock = softLock(cs, a, req))
                if (const Combatant* t = combatantOf(lock)) point = t->centre();
            const glm::vec3 start = eye + glm::normalize(glm::vec3(req.dir.x, 0.0f, req.dir.z) + glm::vec3(0.0f, 1e-4f, 0.0f)) * 0.4f;
            glm::vec3 dir = point - start;
            if (glm::length(dir) < 1e-3f) dir = req.dir;
            dir = glm::normalize(dir);
            Projectile pr;
            pr.id = m_nextProjectile++;
            if (m_nextProjectile == 0) m_nextProjectile = 1;
            pr.owner = cs.id;
            pr.ability = &a;
            pr.position = start;
            pr.gravity = static_cast<float>(a.gravity);
            // Aim a little high for gravity so arrows land where they were pointed.
            const float dist = glm::length(point - start), speed = static_cast<float>(a.speed);
            const float lift = pr.gravity > 0.0f ? 0.5f * pr.gravity * (dist / speed) * (dist / speed) : 0.0f;
            pr.velocity = glm::normalize(point + glm::vec3(0.0f, lift, 0.0f) - start) * speed;
            pr.maxDistance = static_cast<float>(a.range) + 2.0f;
            const net::Packet pk = net::encode(net::ProjectileSpawn{pr.id, cs.id, ItemDatabase::hashId(a.id), pr.position, pr.velocity, pr.gravity, pr.maxDistance});
            for (auto& [_, other] : m_players)
                if (other.id == cs.id || other.view->knows(cs.id)) m_host.send(other.clientId, net::Channel::Control, pk, true);
            realm.projectiles.push_back(pr);
            break;
        }
        case AbilityKind::GroundAoe:
        {
            if (channelTick) point = aimPoint(cs, req, static_cast<float>(a.range), nullptr);
            // Land on the ground below the aim point.
            VoxelCollision collision(*realm.world, &m_content.blockRegistry);
            if (auto down = collision.raycast(point + glm::vec3(0.0f, 0.5f, 0.0f), {0.0f, -1.0f, 0.0f}, 12.0f, true)) point.y = point.y + 0.5f - down->distance;
            realm.aoes.push_back({&a, cs.id, point, m_now + a.delay});
            break;
        }
        case AbilityKind::SelfAoe:
        {
            std::vector<net::NetId> hits;
            for (const auto [e, t] : m_reg.view<const Combatant>().each())
            {
                if (!filterOk(t) || (t.id == cs.id && a.targets == TargetFilter::Enemy)) continue;
                const glm::vec3 d = t.position - me.position;
                if (glm::length(glm::vec2(d.x, d.z)) > a.radius + t.size.x * 0.5f || std::abs(d.y) > 3.0f) continue;
                hits.push_back(t.id);
            }
            for (net::NetId id : hits) hitWith(cs.id, a, id);
            break;
        }
        case AbilityKind::Self:
            if (a.effect == "recall")
            { // Stage 10: home to the bind point (the world spawn if you never bound)
                if (cs.player && cs.player->realm == kOverworld)
                    debugTeleport(cs.id, cs.player->bind.set ? cs.player->bind.pos : realmSpawn(realmOf(*cs.player)));
                break;
            }
            hitWith(cs.id, a, cs.id);
            break;
        case AbilityKind::Targeted:
        {
            if (channelTick || target == 0) target = softLock(cs, a, req);
            if (!target && (a.targets == TargetFilter::Ally || a.heals)) target = cs.id; // self-cast
            if (target) hitWith(cs.id, a, target);
            break;
        }
        case AbilityKind::Dash:
        {
            // Collision-checked dash along the aim; a player's client is told where it ended up.
            glm::vec3 flat{req.dir.x, 0.0f, req.dir.z};
            if (glm::length(flat) < 1e-3f) flat = yawForward(cs.yaw);
            flat = glm::normalize(flat);
            VoxelCollision collision(*realm.world, &m_content.blockRegistry);
            CharacterParams params = m_simCfg.params;
            if (cs.creature)
            {
                params.halfWidth = me.size.x * 0.5f;
                params.height = me.size.y;
            }
            glm::vec3 pos = me.position;
            const float stepLen = 0.25f;
            for (float moved = 0.0f; moved < static_cast<float>(a.dashDistance); moved += stepLen)
            {
                glm::vec3 next = pos + flat * stepLen;
                if (collision.overlapsSolid(characterBox(next, params)))
                {
                    next.y += 1.0f; // up one block at most
                    if (collision.overlapsSolid(characterBox(next, params))) break;
                }
                pos = next;
            }
            me.position = pos;
            if (Player* p = cs.player)
            {
                auto& s = p->sim.state;
                s.position = pos;
                s.velocity = glm::vec3(0.0f);
                p->sim.resetInputs(p->sim.lastAppliedSeq());
                m_host.send(p->clientId, net::Channel::Control, net::encode(net::ServerCorrection{pos, p->sim.lastAppliedSeq()}));
            }
            else if (Creature* cr = cs.creature)
            {
                cr->body.position = pos;
                cr->body.velocity = glm::vec3(0.0f);
                cr->path.clear();
            }
            if (a.power > 0.0 || a.coeff > 0.0 || !a.statuses.empty())
            {
                const float yaw = std::atan2(flat.x, -flat.z);
                std::vector<net::NetId> hits;
                for (const auto [e, t] : m_reg.view<const Combatant>().each())
                    if (t.id != cs.id && filterOk(t) && insideArc(pos, yaw, t.position, 2.5f + t.size.x * 0.5f, 120.0f)) hits.push_back(t.id);
                for (net::NetId id : hits) hitWith(cs.id, a, id);
            }
            break;
        }
    }
}

// ---- per tick ---------------------------------------------------------------------------------

void GameServer::tickCast(Caster& cs, double now)
{
    ActiveCast& cast = cs.cast();
    if (!cast.ability) return;
    Combatant* c = cs.me;
    const AbilityDef& a = *cast.ability;
    if (!c || !c->alive())
    {
        interruptCast(cs, "");
        return;
    }
    if (c->statuses.stunned() || (c->statuses.silenced() && (a.damageType == DamageType::Magic || a.heals)))
    {
        interruptCast(cs, "Interrupted");
        return;
    }
    const bool moveBreaks = !(cast.channel && a.kind == AbilityKind::SelfAoe);
    if (moveBreaks && glm::length(glm::vec2(c->position.x - cast.from.x, c->position.z - cast.from.z)) > kCastMoveTolerance)
    {
        interruptCast(cs, "Interrupted: you moved");
        return;
    }
    if (cast.channel)
    {
        while (cast.ability && now + 1e-9 >= cast.nextTick && cast.nextTick < cast.end)
        {
            executeAbility(cs, a, cast.req, true);
            cast.nextTick += a.tickInterval;
        }
        if (cast.ability && now >= cast.end)
        {
            const double cdLeft = std::max(0.0, cs.cooldowns()[&a] - now);
            sendCastEvent(cs.id, {cs.id, ItemDatabase::hashId(a.id), net::CastPhase::Complete, static_cast<f32>(cdLeft), 0, {}, cast.req.seq, {}});
            cast = {};
            c->castAbility = 0;
        }
        return;
    }
    if (now >= cast.end)
    {
        const net::CastRequest req = cast.req;
        cast = {};
        c->castAbility = 0;
        // Re-check what can change during a cast (resource, a cooldown started by something else).
        if (cs.player && c->vitals.resource(a.resource) + 1e-9 < a.cost * talentModOf(cs.id, a).cost)
        {
            sendCastEvent(cs.id, {cs.id, req.ability, net::CastPhase::Interrupt, 0.0f, 0, {}, req.seq, std::string("Not enough ") + resourceName(a.resource)});
            return;
        }
        executeAbility(cs, a, req, false);
    }
}

void GameServer::tickAbilities(double now)
{
    const double dt = 1.0 / static_cast<double>(std::max<u32>(1, m_cfg.host.tickRate));

    // Casts and channels: players, then creatures.
    for (auto& [_, p] : m_players)
    {
        if (!p.cast.ability) continue;
        Caster cs = casterFor(p);
        tickCast(cs, now);
    }
    std::vector<net::NetId> casting;
    for (auto [e, c, cr] : m_reg.view<Combatant, Creature>().each())
        if (cr.cast.ability) casting.push_back(c.id);
    for (net::NetId id : casting)
    { // (casting can kill and despawn things: look each one up again)
        const entt::entity e = entityOf(id);
        if (e == entt::null) continue;
        Combatant* c = m_reg.try_get<Combatant>(e);
        Creature* cr = m_reg.try_get<Creature>(e);
        if (!c || !cr) continue;
        Caster cs = casterFor(*c, *cr);
        tickCast(cs, now);
    }

    for (auto& [_, realm] : m_realms) tickRealmEffects(*realm, now, dt);
}

void GameServer::tickRealmEffects(Realm& realm, double now, double dt)
{
    // Projectiles: sub-stepped against terrain and combatants.
    VoxelCollision collision(*realm.world, &m_content.blockRegistry);
    std::vector<Projectile> keep;
    keep.reserve(realm.projectiles.size());
    std::vector<Projectile> flying;
    flying.swap(realm.projectiles); // hits can spawn more (Lua): they go into realm.projectiles
    for (auto& pr : flying)
    {
        const Combatant* me = combatantOf(pr.owner);
        bool ended = false;
        net::NetId hit = 0;
        const int sub = 4;
        for (int i = 0; i < sub && !ended; ++i)
        {
            const float h = static_cast<float>(dt) / static_cast<float>(sub);
            pr.velocity.y -= pr.gravity * h;
            const glm::vec3 next = pr.position + pr.velocity * h;
            const glm::vec3 d = next - pr.position;
            const float len = glm::length(d);
            float stop = len;
            bool terrain = false;
            if (len > 1e-5f)
                if (auto v = collision.raycast(pr.position, d / len, len, true))
                {
                    stop = v->distance;
                    terrain = true;
                }
            const glm::vec3 end = len > 1e-5f ? pr.position + d / len * stop : next;
            if (me)
                for (const auto [e, t] : m_reg.view<const Combatant>().each())
                {
                    if (t.id == pr.owner || !t.alive() || t.realm != realm.id) continue;
                    if ((pr.ability->targets == TargetFilter::Enemy) != hostile(*me, t)) continue;
                    if (segmentBoxDistance(pr.position, end, t.position, t.size) <= kProjectileRadius)
                    {
                        hit = t.id;
                        break;
                    }
                }
            pr.travelled += stop;
            pr.position = end;
            if (hit || terrain || pr.travelled >= pr.maxDistance) ended = true;
        }
        if (!ended)
        {
            keep.push_back(pr);
            continue;
        }
        if (me)
        {
            if (pr.ability->radius > 0.0)
            { // splash
                std::vector<net::NetId> hits;
                for (const auto [e, t] : m_reg.view<const Combatant>().each())
                {
                    if (t.id == pr.owner || !t.alive() || t.realm != realm.id || (pr.ability->targets == TargetFilter::Enemy) != hostile(*me, t)) continue;
                    if (glm::length(t.centre() - pr.position) <= pr.ability->radius + t.size.x * 0.5f) hits.push_back(t.id);
                }
                for (net::NetId id : hits) hitWith(pr.owner, *pr.ability, id);
            }
            else if (hit)
            {
                hitWith(pr.owner, *pr.ability, hit);
            }
        }
        const net::Packet pk = net::encode(net::ProjectileEnd{pr.id, pr.position, hit});
        for (auto& [_, other] : m_players)
            if (other.realm == realm.id &&
                (other.id == pr.owner || other.view->knows(pr.owner) || glm::length(other.sim.state.position - pr.position) < m_repl.aoiRadius))
                m_host.send(other.clientId, net::Channel::Control, pk, true);
    }
    for (auto& pr : realm.projectiles) keep.push_back(pr);
    realm.projectiles.swap(keep);

    // Delayed ground AoEs.
    std::vector<PendingAoe> due;
    for (auto it = realm.aoes.begin(); it != realm.aoes.end();)
    {
        if (now < it->at)
        {
            ++it;
            continue;
        }
        due.push_back(*it);
        it = realm.aoes.erase(it);
    }
    for (const auto& aoe : due)
    {
        const Combatant* me = combatantOf(aoe.caster);
        if (!me) continue;
        std::vector<net::NetId> hits;
        for (const auto [e, t] : m_reg.view<const Combatant>().each())
        {
            if (!t.alive() || t.realm != realm.id || (aoe.ability->targets == TargetFilter::Enemy) != hostile(*me, t)) continue;
            const glm::vec3 d = t.position - aoe.centre;
            if (glm::length(glm::vec2(d.x, d.z)) <= aoe.ability->radius + t.size.x * 0.5f && std::abs(d.y) < 3.0f) hits.push_back(t.id);
        }
        for (net::NetId id : hits) hitWith(aoe.caster, *aoe.ability, id);
    }
}

// ---- Lua combat API ---------------------------------------------------------------------------

void GameServer::bindCombatApi()
{
    sol::state& lua = m_scripts->lua();
    sol::table bq = lua["bq"];
    const CombatDatabase& cdb = m_content.combat;

    // bq.entity(id) -> { id, player, alive, health, max_health, level, x, y, z } or nil
    bq.set_function("entity", [this](sol::this_state s, double id) -> sol::object
    {
        sol::state_view L(s);
        const Combatant* c = combatantOf(static_cast<net::NetId>(id));
        if (!c) return sol::make_object(L, sol::lua_nil);
        sol::table t = L.create_table();
        t["id"] = c->id;
        t["player"] = c->isPlayer;
        t["alive"] = c->alive();
        t["health"] = c->vitals.health;
        t["max_health"] = c->vitals.maxHealth;
        t["level"] = c->level;
        t["x"] = c->position.x;
        t["y"] = c->position.y;
        t["z"] = c->position.z;
        t["yaw"] = c->yaw; // Stage 14: facing (sin yaw, -cos yaw) in x, z
        t["hidden"] = c->statuses.hidden();
        // Stage 11: a creature's id in the data, who spawned it (bq.spawnCreature's summoner, 0 =
        // none) and who it's fighting (0 = nobody).
        if (const Creature* cr = m_reg.try_get<Creature>(entityOf(c->id)))
        {
            t["creature"] = cr->def->id;
            t["summoner"] = cr->summoner;
            t["target"] = cr->target;
        }
        return t;
    });
    // bq.damage(src, dst, amount [, "physical" | "magic"]) -> amount dealt (0 if not allowed)
    bq.set_function("damage", [this](double src, double dst, double amount, sol::optional<std::string> type) -> double
    {
        if (!(amount >= 0.0) || amount > 100000.0) throw sol::error("bq.damage: amount must be 0..100000");
        HitSpec h;
        h.power = amount;
        h.type = type.value_or("physical") == "magic" ? DamageType::Magic : DamageType::Physical;
        h.canBlock = false;
        const auto r = applyHit(static_cast<net::NetId>(src), static_cast<net::NetId>(dst), h);
        return r ? r->amount : 0.0;
    });
    // bq.heal(src, dst, amount) -> amount healed
    bq.set_function("heal", [this](double src, double dst, double amount) -> double
    {
        if (!(amount >= 0.0) || amount > 100000.0) throw sol::error("bq.heal: amount must be 0..100000");
        HitSpec h;
        h.power = amount;
        h.heal = true;
        const auto r = applyHit(static_cast<net::NetId>(src), static_cast<net::NetId>(dst), h);
        return r ? r->amount : 0.0;
    });
    bq.set_function("applyStatus", [this, &cdb](double dst, const std::string& status, sol::optional<double> caster) -> bool
    {
        const StatusDef* d = cdb.status(status);
        if (!d) throw sol::error("bq.applyStatus: unknown status '" + status + "'");
        return applyStatus(static_cast<net::NetId>(dst), *d, static_cast<net::NetId>(caster.value_or(0.0)));
    });
    bq.set_function("removeStatus", [this](double dst, const std::string& status) -> bool
    {
        Combatant* c = combatantOf(static_cast<net::NetId>(dst));
        std::vector<ActiveStatus> gone;
        if (!c || !c->statuses.remove(status, 0, &gone)) return false;
        statusesEnded(c->id, gone, "removed");
        return true;
    });
    // bq.purge(id [, harmful = true]) -> number of statuses removed
    bq.set_function("purge", [this](double id, sol::optional<bool> harmful) -> double
    {
        Combatant* c = combatantOf(static_cast<net::NetId>(id));
        return c ? static_cast<double>(purgeStatuses(*c, harmful.value_or(true), "removed")) : 0.0;
    });
    bq.set_function("hasStatus", [this](double id, const std::string& status) -> bool
    {
        const Combatant* c = combatantOf(static_cast<net::NetId>(id));
        return c && c->statuses.has(status);
    });
    // bq.entitiesInRadius(id, radius, "enemy" | "ally" | "any") -> { ids } around entity `id`,
    // relative to it (enemies of it, allies of it). The entity itself is never included.
    bq.set_function("entitiesInRadius", [this](sol::this_state s, double id, double radius, sol::optional<std::string> filter)
    {
        sol::state_view L(s);
        sol::table out = L.create_table();
        const Combatant* me = combatantOf(static_cast<net::NetId>(id));
        if (!me) return out;
        const std::string f = filter.value_or("enemy");
        int n = 1;
        for (const auto [e, t] : m_reg.view<const Combatant>().each())
        {
            if (t.id == me->id || !t.alive() || t.realm != me->realm) continue;
            if (f == "enemy" && !hostile(*me, t)) continue;
            if (f == "ally" && hostile(*me, t)) continue;
            if (glm::length(t.position - me->position) <= std::clamp(radius, 0.0, 30.0)) out[n++] = t.id;
        }
        return out;
    });
    // bq.dropThreat(creature, fromId): the creature forgets fromId (its threat, and its target if
    // that's fromId) and looks again. Stage 14 (Smoke Bomb).
    bq.set_function("dropThreat", [this](double id, double from)
    {
        const entt::entity e = entityOf(static_cast<net::NetId>(id));
        Creature* cr = e == entt::null ? nullptr : m_reg.try_get<Creature>(e);
        if (!cr) return;
        const auto who = static_cast<net::NetId>(from);
        cr->threat.erase(who);
        if (cr->target == who)
        {
            cr->target = 0;
            cr->path.clear();
        }
    });
    // bq.knockback(id, fromId, strength): pushes a creature away from another entity.
    bq.set_function("knockback", [this](double id, double from, double strength)
    {
        const entt::entity e = entityOf(static_cast<net::NetId>(id));
        Creature* cr = e == entt::null ? nullptr : m_reg.try_get<Creature>(e);
        const Combatant* src = combatantOf(static_cast<net::NetId>(from));
        if (!cr || !src) return;
        glm::vec3 d = cr->body.position - src->position;
        d.y = 0.0f;
        if (glm::length(d) < 1e-3f) return;
        const float k = static_cast<float>(std::clamp(strength, 0.0, 12.0));
        cr->body.velocity += glm::normalize(d) * k + glm::vec3(0.0f, k * 0.4f, 0.0f);
        cr->body.onGround = false;
    });
}

} // namespace bq::sim
