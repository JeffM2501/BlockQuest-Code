// Stage 4 combat on the client (docs/COMBAT.md): combat messages, casting with aim and soft lock,
// and the world-space combat markers (telegraph rings, target rings). The frames, cast bar,
// floating text and Character screen are the game UI (ui/*.cpp). Everything here is presentation:
// the server decides every hit.
#include "ClientApp.h"

#include "bq/core/Log.h"
#include "bq/items/Crafting.h"
#include "bq/sim/GameServer.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <glm/geometric.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>

namespace bq::client
{

namespace
{

ImU32 rgba(u32 c, float shade = 1.0f, u8 alpha = 255)
{
    auto ch = [&](int shift)
    { return static_cast<u8>(std::clamp(static_cast<float>((c >> shift) & 0xFF) * shade, 0.0f, 255.0f)); };
    return IM_COL32(ch(24), ch(16), ch(8), alpha);
}

void bar(ImDrawList* dl, ImVec2 a, ImVec2 size, float frac, ImU32 fill, const char* text)
{
    dl->AddRectFilled(a, {a.x + size.x, a.y + size.y}, IM_COL32(15, 15, 18, 210), 3.0f);
    dl->AddRectFilled(a, {a.x + size.x * std::clamp(frac, 0.0f, 1.0f), a.y + size.y}, fill, 3.0f);
    dl->AddRect(a, {a.x + size.x, a.y + size.y}, IM_COL32(0, 0, 0, 200), 3.0f);
    if (text && *text)
    {
        const ImVec2 ts = ImGui::CalcTextSize(text);
        dl->AddText({a.x + (size.x - ts.x) * 0.5f, a.y + (size.y - ts.y) * 0.5f}, IM_COL32(255, 255, 255, 235), text);
    }
}

const char* kindVerb(HitKind k)
{
    switch (k)
    {
        case HitKind::Blocked: return "Blocked ";
        case HitKind::Dodged: return "Dodged";
        case HitKind::Immune: return "Immune";
        case HitKind::Absorbed: return "Absorbed";
        default: return "";
    }
}

} // namespace

// ---- messages ---------------------------------------------------------------------------------

bool ClientApp::handleCombatMessage(net::MessageType type, const net::Packet& p)
{
    const double now = m_frameTime;
    const net::NetId me = m_net.welcome() ? m_net.welcome()->entityId : 0;
    const CombatDatabase& cdb = m_content.combat;
    switch (type)
    {
        case net::MessageType::CharacterState:
            if (auto c = net::decodeCharacterState(p))
            {
                if (m_game.character && c->level > m_game.character->level)
                {
                    sfx("player.levelup");
                    m_hints.happened(HintOn::LevelUp);
                    if (const VfxAnchor* a = vfxAnchor(me)) playVfx("player.levelup", a->feet);
                }
                // Stage 14: a Guildmaster's "rethink my training" opens the Talents tab.
                const bool respec = (c->flags & net::kCharCanRespec) && !(c->flags & net::kCharDevCommands);
                if (respec && !(m_game.character && (m_game.character->flags & net::kCharCanRespec)))
                {
                    m_game.showCharacter = true;
                    m_uiCache.charTab = "talents";
                }
                m_game.character = *c;
                for (const auto& cd : c->cooldowns) m_game.cooldowns[cd.ability] = {now + cd.remaining, cd.total};
                if (c->globalCooldown > 0.0f) m_game.gcdUntil = now + c->globalCooldown;
            }
            return true;
        case net::MessageType::CastEvent:
            if (auto e = net::decodeCastEvent(p))
            {
                const AbilityDef* a = cdb.abilityByHash(e->ability);
                animateCast(*e, a);
                vfxCast(*e, a);
                if (e->caster == me)
                {
                    switch (e->phase)
                    {
                        case net::CastPhase::Start:
                            m_game.cast = GameplayState::OwnCast{e->ability, now, now + e->duration, a && a->channel > 0.0};
                            if (a && a->globalCooldown) m_game.gcdUntil = now + cdb.progression().globalCooldown;
                            if (a && a->channel > 0.0 && a->cooldown > 0.0) m_game.cooldowns[e->ability] = {now + a->cooldown, a->cooldown};
                            break;
                        case net::CastPhase::Complete:
                            m_game.cast.reset();
                            if (a && a->kind != AbilityKind::GroundAoe && e->duration > 0.0f && a->channel <= 0.0) m_game.cooldowns[e->ability] = {now + e->duration, e->duration};
                            if (a && a->kind == AbilityKind::GroundAoe && a->cooldown > 0.0) m_game.cooldowns[e->ability] = {now + a->cooldown, a->cooldown};
                            if (a && a->globalCooldown && a->castTime <= 0.0 && a->channel <= 0.0) m_game.gcdUntil = now + cdb.progression().globalCooldown;
                            if (e->target && !m_game.currentTarget) m_game.currentTarget = e->target;
                            break;
                        case net::CastPhase::Interrupt:
                            m_game.cast.reset();
                            if (!e->reason.empty()) toast(e->reason, true);
                            break;
                        case net::CastPhase::Rejected:
                            m_game.cast.reset();
                            toast(e->reason.empty() ? "Can't do that now" : e->reason, true);
                            break;
                    }
                }
                else if (e->phase == net::CastPhase::Start && e->duration > 0.0f)
                {
                    m_game.remoteCasts[e->caster] = {e->ability, now, now + e->duration, a && a->channel > 0.0};
                }
                else
                {
                    m_game.remoteCasts.erase(e->caster);
                }
                // Ground AoEs (anyone's) telegraph where and when they land.
                if (a && a->kind == AbilityKind::GroundAoe && e->phase == net::CastPhase::Complete)
                    m_game.telegraphs.push_back({e->point, static_cast<float>(a->radius), now, now + std::max(0.4, a->delay), a->color});
            }
            return true;
        case net::MessageType::CombatEvents:
            if (auto c = net::decodeCombatEvents(p))
            {
                for (const auto& ev : c->events)
                {
                    const HitKind k = static_cast<HitKind>(ev.kind);
                    const bool heal = k == HitKind::Heal || k == HitKind::HealCrit;
                    const bool crit = k == HitKind::Crit || k == HitKind::HealCrit;
                    const bool toMe = ev.target == me, byMe = ev.source == me;
                    if (!toMe && !byMe && !heal) continue; // only your own fight's numbers (keeps crowds readable)
                    GameplayState::FloatText f;
                    f.on = ev.target;
                    f.born = now;
                    f.scale = crit ? 1.35f : 1.0f;
                    f.drift = static_cast<float>((ev.target * 37 + static_cast<u32>(now * 10.0)) % 9) * 0.1f - 0.4f;
                    const int amount = static_cast<int>(std::lround(ev.amount));
                    f.text = std::string(kindVerb(k)) + (k == HitKind::Dodged || k == HitKind::Immune || k == HitKind::Absorbed ? "" : (heal ? "+" : "") + std::to_string(amount)) + (crit ? "!" : "");
                    f.color = heal ? teamColour(false, 0x70F070FF) : toMe ? teamColour(true, 0xFF5A4AFF) :
                        crit                                              ? 0xFFD040FF :
                                                                            0xFFFFFFFF;
                    if (m_settings.on(Opt::DamageNumbers)) m_game.floats.push_back(f);
                    // Your own fight's sounds (2D, like the numbers: they're about you).
                    if (heal) sfx("combat.heal");
                    else if (k == HitKind::Dodged || k == HitKind::Immune || k == HitKind::Absorbed) sfx("combat.miss");
                    else if (k == HitKind::Blocked) sfx("combat.block");
                    else if (toMe) sfx("combat.hurt");
                    else sfx(crit ? "combat.crit" : "combat.hit");
                    vfxCombatEvent(ev, crit, heal);
                    if (!heal && ev.amount > 0.0f) m_game.hitFlash[ev.target] = now;
                    if (byMe && !heal && ev.target != me)
                    {
                        if (!m_game.currentTarget) m_game.currentTarget = ev.target; // first thing you hit, if nothing is selected
                        auto& d = m_game.dps[ev.target];
                        if (now - d.last > 8.0) d = {now, now, 0.0};
                        d.last = now;
                        d.total += ev.amount;
                    }
                }
                while (m_game.floats.size() > 80) m_game.floats.pop_front();
            }
            return true;
        case net::MessageType::ProjectileSpawn:
            if (auto s = net::decodeProjectileSpawn(p)) m_game.projectiles[s->id] = {s->origin, s->velocity, s->gravity, s->maxDistance, now, s->ability};
            return true;
        case net::MessageType::ProjectileEnd:
            if (auto e = net::decodeProjectileEnd(p))
            {
                vfxProjectileEnd(e->id, e->position, e->hit);
                m_game.projectiles.erase(e->id);
            }
            return true;
        case net::MessageType::StatusUpdate:
            if (auto u = net::decodeStatusUpdate(p))
            {
                m_game.statuses[u->entity] = {*u, now};
                vfxStatuses(u->entity, *u);
            }
            return true;
        default: return handleDungeonMessage(type, p);
    }
}

// ---- casting ----------------------------------------------------------------------------------

void ClientApp::updateAutoCast(double now)
{
#if !defined(BQ_SHIPPING)
    if (!m_online || !m_net.welcome() || !m_game.character) return;
    if (auto cls = m_cli.get("class"); cls && !m_autoClassSent && m_game.character->cls == 0)
    {
        m_autoClassSent = true;
        sendAction(net::ActionKind::ChooseClass, {}, {*cls});
        m_ui.show("class_picker", false);
    }
    if (auto spec = m_cli.get("spec"); spec && !m_autoSpecSent && m_game.character->cls != 0 && m_game.character->spec == 0)
    {
        m_autoSpecSent = true;
        sendAction(net::ActionKind::ChooseSpec, {}, {*spec});
    }
    if (m_autoCast.empty() || now < m_autoCastAt) return;
    m_autoCastAt = now + m_autoCastEvery;
    const std::string& id = m_autoCast[m_autoCastNext++ % m_autoCast.size()];
    // Aim through the middle of the screen: a hidden test window's cursor sits in its corner.
    m_aimCentre = true;
    if (const AbilityDef* a = m_content.combat.abilityByHash(ItemDatabase::hashId(id))) castAbility(*a);
    else BQ_LOG_WARN("client", "--auto-cast: no ability '{}'", id);
    m_aimCentre = false;
#else
    (void)now;
#endif
}

u32 ClientApp::viewTick() const
{
    // The server tick of what remote entities look like on screen right now.
    const double tickRate = m_net.welcome() ? static_cast<double>(m_net.welcome()->tickRate) : 20.0;
    const double t = m_remotes.renderTime(m_frameTime);
    return t > 0.0 ? static_cast<u32>(t * tickRate) : 0u;
}

double ClientApp::abilityCooldownLeft(const AbilityDef& a) const
{
    const double now = m_frameTime;
    double left = 0.0;
    if (auto it = m_game.cooldowns.find(ItemDatabase::hashId(a.id)); it != m_game.cooldowns.end()) left = it->second.until - now;
    if (a.globalCooldown) left = std::max(left, m_game.gcdUntil - now);
    return std::max(0.0, left);
}

void ClientApp::castAbility(const AbilityDef& a)
{
    if (!m_online) return;
    if (m_game.self.state & net::kStateDead) return;
    if (m_game.cast && a.castTime > 0.0) return; // already casting: the server would refuse anyway
    net::CastRequest r;
    r.seq = m_game.nextCastSeq++;
    r.ability = ItemDatabase::hashId(a.id);
    r.viewTick = viewTick();
    r.origin = cameraPosition();
    r.dir = aimDirection();
    // WoW-style: the current target if it's the right kind for this ability and in range - aimed
    // at, so the server's cone check passes wherever the cursor is - else the entity under the
    // cursor (selected, when nothing suitable is). Range and line of sight are the server's call.
    const bool wantEnemy = a.targets == TargetFilter::Enemy;
    auto fits = [&](net::NetId id) -> const sim::RemoteEntity*
    {
        const auto it = m_remotes.entities().find(id);
        if (it == m_remotes.entities().end() || (it->second.state & net::kStateDead)) return nullptr;
        return (it->second.kind == net::EntityKind::Creature) == wantEnemy ? &it->second : nullptr;
    };
    const sim::RemoteEntity* current = fits(m_game.currentTarget);
    if (current && glm::length(entityCentre(*current) - eyePosition()) <= static_cast<float>(a.range) + 2.0f)
    {
        r.hint = m_game.currentTarget;
        if (a.kind != AbilityKind::GroundAoe && a.kind != AbilityKind::Dash) r.dir = glm::normalize(entityCentre(*current) - r.origin);
    }
    else if (fits(m_game.softTarget))
    {
        r.hint = m_game.softTarget;
        if (wantEnemy && !current) m_game.currentTarget = m_game.softTarget;
    }
    m_net.send(net::Channel::Control, net::encode(r), true);
}

bool ClientApp::isHostile(net::NetId id) const
{
    const auto it = m_remotes.entities().find(id);
    if (!id || it == m_remotes.entities().end() || it->second.kind != net::EntityKind::Creature || (it->second.state & net::kStateDead)) return false;
    const CreatureDef* d = m_content.combat.creatureByHash(it->second.archetype);
    return d && !d->npc;
}

bool ClientApp::isHiddenEntity(net::NetId id) const
{
    const auto it = m_game.statuses.find(id);
    if (it == m_game.statuses.end()) return false;
    return std::any_of(it->second.update.statuses.begin(), it->second.update.statuses.end(), [&](const net::StatusEntry& s)
    {
        const StatusDef* d = m_content.combat.statusByHash(s.status);
        return d && d->hidden;
    });
}

void ClientApp::startAutoAttack(net::NetId target)
{
    m_game.currentTarget = target;
    m_game.autoAttack = true;
    m_game.autoAttackTarget = target;
}

void ClientApp::toggleAutoAttack()
{
    if (m_game.autoAttack)
    {
        m_game.autoAttack = false;
        return;
    }
    // No enemy selected: the one under the cursor, else the nearest in front (as Tab).
    if (!isHostile(m_game.currentTarget))
    {
        if (isHostile(m_game.softTarget)) m_game.currentTarget = m_game.softTarget;
        else cycleTarget();
    }
    if (!isHostile(m_game.currentTarget))
    {
        toast("No enemy to attack", true);
        return;
    }
    startAutoAttack(m_game.currentTarget);
}

void ClientApp::updateAutoAttack(double now)
{
    auto& g = m_game;
    if (!g.autoAttack) return;
    // It stops when the target changes, dies or goes, or when you die.
    if (g.currentTarget != g.autoAttackTarget || !isHostile(g.autoAttackTarget) || (g.self.state & net::kStateDead) || !m_online)
    {
        g.autoAttack = false;
        return;
    }
    if (now < g.autoAttackNext || g.cast) return;
    const AbilityDef* basic = m_content.combat.ability(basicAttackFor(g.inv, m_content.items));
    if (!basic || abilityCooldownLeft(*basic) > 0.0) return;
    const sim::RemoteEntity& t = m_remotes.entities().at(g.autoAttackTarget);
    if (glm::length(entityCentre(t) - eyePosition()) > static_cast<float>(basic->range) + 1.5f) return; // out of range: wait
    if (basic->cost > 0.0)
    {
        const double have = basic->resource == ResourceKind::Mana ? g.self.mana : basic->resource == ResourceKind::Stamina ? g.self.stamina :
                                                                                                                             1e9;
        if (have + 1e-6 < basic->cost) return; // wait for the resource rather than spam refusals
    }
    castAbility(*basic);
    g.autoAttackNext = now + 0.25; // the server's cooldown answer arrives before the next try
}

glm::vec3 ClientApp::entityCentre(const sim::RemoteEntity& e) const
{
    float h = 1.8f;
    if (e.kind == net::EntityKind::Creature)
        if (const CreatureDef* d = m_content.combat.creatureByHash(e.archetype)) h = d->size.y;
    return e.current.position + glm::vec3(0.0f, h * 0.5f, 0.0f);
}

void ClientApp::cycleTarget()
{
    // Enemies within 40 m in front of the camera, nearest first; Tab moves to the next one.
    const glm::vec3 eye = eyePosition(), fwd = viewForward();
    std::vector<std::pair<float, net::NetId>> cands;
    for (const auto& [id, e] : m_remotes.entities())
    {
        if (e.kind != net::EntityKind::Creature || (e.state & net::kStateDead)) continue;
        const glm::vec3 d = entityCentre(e) - eye;
        const float dist = glm::length(d);
        if (dist > 40.0f || (dist > 3.0f && glm::dot(d / dist, fwd) < 0.3f)) continue;
        cands.emplace_back(dist, id);
    }
    if (cands.empty())
    {
        m_game.currentTarget = 0;
        return;
    }
    std::sort(cands.begin(), cands.end());
    size_t next = 0;
    for (size_t i = 0; i < cands.size(); ++i)
        if (cands[i].second == m_game.currentTarget) next = (i + 1) % cands.size();
    m_game.currentTarget = cands[next].second;
}

void ClientApp::updateSoftTarget()
{
    m_game.softTarget = 0;
    m_game.softTargetDistance = 0.0f;
    // The current target goes when it despawns or you walk away from it.
    if (m_game.currentTarget)
    {
        const auto it = m_remotes.entities().find(m_game.currentTarget);
        if (it == m_remotes.entities().end() || glm::length(it->second.current.position - eyePosition()) > 60.0f) m_game.currentTarget = 0;
    }
    if (!m_online) return;
    const glm::vec3 origin = cameraPosition(), dir = aimDirection();
    float best = 60.0f;
    for (const auto& [id, e] : m_remotes.entities())
    {
        if ((e.state & net::kStateDead) && !(e.current.flags & net::kEntityLootable)) continue;
        glm::vec3 size{0.6f, 1.8f, 0.6f};
        if (e.kind == net::EntityKind::Creature)
            if (const CreatureDef* d = m_content.combat.creatureByHash(e.archetype)) size = d->size;
        // A little generous: the box grows with distance so far targets aren't pixel hunts.
        const float dist = glm::length(e.current.position - origin);
        const glm::vec3 grown = size + glm::vec3(dist * 0.02f);
        if (auto t = rayBox(origin, dir, best, e.current.position - glm::vec3(0.0f, dist * 0.01f, 0.0f), grown); t && *t < best)
        {
            best = *t;
            m_game.softTarget = id;
            m_game.softTargetDistance = *t;
        }
    }
}

// ---- avatars: projectiles, hit flashes ------------------------------------------------------

void ClientApp::addCombatAvatars(FrameView& view, double now)
{
    for (auto it = m_game.projectiles.begin(); it != m_game.projectiles.end();)
    {
        auto& pr = it->second;
        const float t = static_cast<float>(now - pr.start);
        const glm::vec3 pos = pr.origin + pr.velocity * t - glm::vec3(0.0f, 0.5f * pr.gravity * t * t, 0.0f);
        if (glm::length(pos - pr.origin) > pr.maxDistance + 2.0f || t > 6.0f)
        {
            it = m_game.projectiles.erase(it);
            continue;
        }
        ++it;
        if (view.avatars.size() + 1 > kMaxAvatarInstances) continue;
        const AbilityDef* a = m_content.combat.abilityByHash(pr.ability);
        const u32 c = a ? a->color : 0xFFFFFFFF;
        AvatarInstance inst{};
        inst.posYaw[0] = pos.x;
        inst.posYaw[1] = pos.y - 0.12f;
        inst.posYaw[2] = pos.z;
        inst.posYaw[3] = std::atan2(pr.velocity.x, -pr.velocity.z);
        inst.offset[1] = 0.12f;
        inst.size[0] = inst.size[1] = 0.14f; // the core; the trail effect is the rest (docs/VFX.md)
        inst.size[2] = 0.32f;
        inst.color[0] = static_cast<float>((c >> 24) & 0xFF) / 255.0f * 1.4f;
        inst.color[1] = static_cast<float>((c >> 16) & 0xFF) / 255.0f * 1.4f;
        inst.color[2] = static_cast<float>((c >> 8) & 0xFF) / 255.0f * 1.4f;
        inst.color[3] = 1.0f;
        view.avatars.push_back(inst);
    }
}

// ---- HUD ----------------------------------------------------------------------------------------

void ClientApp::drawCombatHud(const FrameView& view)
{
    if (!m_online || !m_game.haveSelf) return;
    const double now = m_frameTime;
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    // The rings and the target arrow are world marks: hidden by walls and hills in front of them
    // (docs/GAME_UI.md, "World marks").
    ImDrawList* bg = m_marks.list();
    const CombatDatabase& cdb = m_content.combat;

    // Telegraph rings: creature wind-ups and ground AoEs about to land. Each point keeps its own
    // depth, pulled a little towards the camera so the ring isn't lost in bumpy ground.
    auto ring = [&](const glm::vec3& c, float r, ImU32 col, float thick)
    {
        WorldMarks::Point pts[33];
        ImVec2 xy[33];
        int n = 0;
        for (int i = 0; i <= 32; ++i)
        {
            const float a = static_cast<float>(i) / 32.0f * 6.2831853f;
            if (auto p = WorldMarks::project(view.viewProj, view.cameraPos, c + glm::vec3(std::sin(a) * r, 0.08f, std::cos(a) * r), ds, 0.3f))
            {
                pts[n] = *p;
                xy[n++] = p->pos;
            }
            else n = 0;
        }
        if (n <= 2) return;
        bg->AddPolyline(xy, n, col, 0, thick);
        m_marks.fillNearest(pts, n);
    };
    for (const auto& [id, e] : m_remotes.entities())
        if (e.kind == net::EntityKind::Creature && (e.state & net::kStateWindup))
            if (const CreatureDef* d = cdb.creatureByHash(e.archetype)) ring(e.current.position, static_cast<float>(d->attackRange), rgba(teamColour(true, 0xFF4628FF), 1.0f, 220), 3.0f);
    std::erase_if(m_game.telegraphs, [&](const auto& t)
    {
        return now > t.until;
    });
    for (const auto& t : m_game.telegraphs)
    {
        const float k = static_cast<float>((now - t.from) / std::max(0.01, t.until - t.from));
        ring(t.centre, t.radius, rgba(t.color, 1.0f, 220), 2.5f);
        ring(t.centre, t.radius * k, rgba(t.color, 1.2f, 160), 1.5f);
    }

    // Targets: the current one gets a pulsing ground ring (red enemy, green ally) and a marker over
    // its head; whatever is under the cursor gets a thin yellow ring.
    auto footprint = [&](const sim::RemoteEntity& e)
    {
        float r = 0.55f;
        if (e.kind == net::EntityKind::Creature)
            if (const CreatureDef* d = cdb.creatureByHash(e.archetype)) r = std::max(d->size.x, d->size.z) * 0.7f + 0.25f;
        return r;
    };
    auto headTop = [&](const sim::RemoteEntity& e)
    { return entityCentre(e) * 2.0f - e.current.position; };
    if (const auto it = m_remotes.entities().find(m_game.currentTarget); it != m_remotes.entities().end())
    {
        const auto& e = it->second;
        const bool enemy = e.kind == net::EntityKind::Creature;
        const bool dead = e.state & net::kStateDead;
        const float pulse = calm() ? 0.5f : 0.5f + 0.5f * static_cast<float>(std::sin(now * 5.0));
        const ImU32 col = dead ? IM_COL32(150, 150, 150, 200) : rgba(enemy ? teamColour(true, 0xFF3C32FF) : teamColour(false, 0x50E66EFF), 1.0f, 235);
        const float r = footprint(e);
        ring(e.current.position, r, col, 3.5f);
        ring(e.current.position, r + 0.12f + 0.12f * pulse, rgba(enemy ? teamColour(true, 0xFF785AFF) : teamColour(false, 0x8CFFA0FF), 1.0f, static_cast<u8>(90 + 110 * pulse)), 2.0f);
        if (auto p0 = WorldMarks::project(view.viewProj, view.cameraPos, headTop(e) + glm::vec3(0.0f, 0.35f, 0.0f), ds, 0.5f))
        {
            // Above the nameplate (which sits at this point, with a health bar under the name).
            const ImVec2 at{p0->pos.x, p0->pos.y - ImGui::GetFontSize() - 12.0f};
            const ImVec2* p = &at;
            const float bob = 3.0f * pulse;
            bg->AddTriangleFilled({p->x - 10, p->y - 16 - bob}, {p->x + 10, p->y - 16 - bob}, {p->x, p->y - 3 - bob}, col);
            bg->AddTriangle({p->x - 10, p->y - 16 - bob}, {p->x + 10, p->y - 16 - bob}, {p->x, p->y - 3 - bob}, IM_COL32(0, 0, 0, 200), 1.5f);
            m_marks.fill(p0->depth);
        }
    }
    if (m_game.softTarget != m_game.currentTarget)
        if (const auto it = m_remotes.entities().find(m_game.softTarget); it != m_remotes.entities().end())
            ring(it->second.current.position, footprint(it->second), IM_COL32(255, 220, 90, 190), 1.5f);

    // Floating combat text expires after 1.2 s; the game UI draws it.
    std::erase_if(m_game.floats, [&](const auto& f)
    {
        return now - f.born > 1.2;
    });
}

} // namespace bq::client
