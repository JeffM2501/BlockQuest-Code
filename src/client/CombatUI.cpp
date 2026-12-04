// Stage 4 combat on the client (docs/COMBAT.md): combat messages, casting with aim and soft lock,
// and the prototype combat HUD (frames, cast bar, floating text, telegraphs, statuses, death),
// plus the class picker and Character window. Everything here is presentation: the server
// decides every hit.
#include "ClientApp.h"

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

std::optional<ImVec2> project(const FrameView& view, const glm::vec3& p, ImVec2 ds)
{
    const glm::vec4 clip = view.viewProj * glm::vec4(p, 1.0f);
    if (clip.w <= 0.1f) return std::nullopt;
    return ImVec2{(clip.x / clip.w * 0.5f + 0.5f) * ds.x, (1.0f - (clip.y / clip.w * 0.5f + 0.5f)) * ds.y};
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
                    f.color = heal ? 0x70F070FF : toMe ? 0xFF5A4AFF :
                        crit                           ? 0xFFD040FF :
                                                         0xFFFFFFFF;
                    m_game.floats.push_back(f);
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
            if (auto e = net::decodeProjectileEnd(p)) m_game.projectiles.erase(e->id);
            return true;
        case net::MessageType::StatusUpdate:
            if (auto u = net::decodeStatusUpdate(p)) m_game.statuses[u->entity] = {*u, now};
            return true;
        default: return handleDungeonMessage(type, p);
    }
}

// ---- casting ----------------------------------------------------------------------------------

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
    // Soft lock: the entity under the cursor if it's the right kind for this ability, else the
    // current target - then aim at it, so the server's cone check passes even though the cursor is
    // elsewhere (range and line of sight are still the server's call).
    const bool wantEnemy = a.targets == TargetFilter::Enemy;
    auto fits = [&](net::NetId id) -> const sim::RemoteEntity*
    {
        const auto it = m_remotes.entities().find(id);
        if (it == m_remotes.entities().end() || (it->second.state & net::kStateDead)) return nullptr;
        return (it->second.kind == net::EntityKind::Creature) == wantEnemy ? &it->second : nullptr;
    };
    if (fits(m_game.softTarget))
    {
        r.hint = m_game.softTarget;
        if (wantEnemy) m_game.currentTarget = m_game.softTarget;
    }
    else if (const sim::RemoteEntity* t = fits(m_game.currentTarget))
    {
        const glm::vec3 c = entityCentre(*t);
        if (glm::length(c - eyePosition()) <= static_cast<float>(a.range) + 2.0f)
        {
            r.hint = m_game.currentTarget;
            if (a.kind != AbilityKind::GroundAoe && a.kind != AbilityKind::Dash) r.dir = glm::normalize(c - r.origin);
        }
    }
    m_net.send(net::Channel::Control, net::encode(r), true);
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
        if (e.state & net::kStateDead) continue;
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
        inst.size[0] = inst.size[1] = 0.22f;
        inst.size[2] = 0.5f;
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
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    ImDrawList* fg = ImGui::GetForegroundDrawList();
    const CombatDatabase& cdb = m_content.combat;
    const net::NetId me = m_net.welcome() ? m_net.welcome()->entityId : 0;
    updateSoftTarget();

    // Telegraph rings: creature wind-ups and ground AoEs about to land.
    auto ring = [&](const glm::vec3& c, float r, ImU32 col, float thick)
    {
        ImVec2 pts[33];
        int n = 0;
        for (int i = 0; i <= 32; ++i)
        {
            const float a = static_cast<float>(i) / 32.0f * 6.2831853f;
            if (auto p = project(view, c + glm::vec3(std::sin(a) * r, 0.08f, std::cos(a) * r), ds)) pts[n++] = *p;
            else n = 0;
        }
        if (n > 2) bg->AddPolyline(pts, n, col, 0, thick);
    };
    for (const auto& [id, e] : m_remotes.entities())
        if (e.kind == net::EntityKind::Creature && (e.state & net::kStateWindup))
            if (const CreatureDef* d = cdb.creatureByHash(e.archetype)) ring(e.current.position, static_cast<float>(d->attackRange), IM_COL32(255, 70, 40, 220), 3.0f);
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
        const float pulse = 0.5f + 0.5f * static_cast<float>(std::sin(now * 5.0));
        const ImU32 col = dead ? IM_COL32(150, 150, 150, 200) : enemy ? IM_COL32(255, 60, 50, 235) :
                                                                        IM_COL32(80, 230, 110, 235);
        const float r = footprint(e);
        ring(e.current.position, r, col, 3.5f);
        ring(e.current.position, r + 0.12f + 0.12f * pulse, enemy ? IM_COL32(255, 120, 90, static_cast<int>(90 + 110 * pulse)) : IM_COL32(140, 255, 160, static_cast<int>(90 + 110 * pulse)), 2.0f);
        if (auto p0 = project(view, headTop(e) + glm::vec3(0.0f, 0.35f, 0.0f), ds))
        {
            // Above the nameplate (which sits at this point, with a health bar under the name).
            const ImVec2 at{p0->x, p0->y - ImGui::GetFontSize() - 12.0f};
            const ImVec2* p = &at;
            const float bob = 3.0f * pulse;
            bg->AddTriangleFilled({p->x - 10, p->y - 16 - bob}, {p->x + 10, p->y - 16 - bob}, {p->x, p->y - 3 - bob}, col);
            bg->AddTriangle({p->x - 10, p->y - 16 - bob}, {p->x + 10, p->y - 16 - bob}, {p->x, p->y - 3 - bob}, IM_COL32(0, 0, 0, 200), 1.5f);
        }
    }
    if (m_game.softTarget != m_game.currentTarget)
        if (const auto it = m_remotes.entities().find(m_game.softTarget); it != m_remotes.entities().end())
            ring(it->second.current.position, footprint(it->second), IM_COL32(255, 220, 90, 190), 1.5f);

    // Floating combat text: rises and fades over 1.2 s (drawn by the game UI unless --imgui-ui).
    std::erase_if(m_game.floats, [&](const auto& f)
    {
        return now - f.born > 1.2;
    });
    if (!m_legacyUi) return; // the rest of the HUD is in the game UI (Stage 6B)
    for (const auto& f : m_game.floats)
    {
        glm::vec3 at = f.at;
        if (f.on == me) at = eyePosition() + glm::vec3(0.0f, 0.6f, 0.0f);
        else if (const auto it = m_remotes.entities().find(f.on); it != m_remotes.entities().end()) at = it->second.current.position + glm::vec3(0.0f, 2.2f, 0.0f);
        const float age = static_cast<float>(now - f.born);
        if (auto p = project(view, at + glm::vec3(f.drift, age * 0.9f, 0.0f), ds))
        {
            const float fade = std::clamp(1.0f - (age - 0.7f) / 0.5f, 0.0f, 1.0f);
            ImFont* font = ImGui::GetFont();
            const float size = ImGui::GetFontSize() * f.scale * 1.25f;
            const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, f.text.c_str());
            const ImVec2 pos{p->x - ts.x * 0.5f, p->y - ts.y * 0.5f};
            bg->AddText(font, size, {pos.x + 1, pos.y + 1}, IM_COL32(0, 0, 0, static_cast<int>(200 * fade)), f.text.c_str());
            bg->AddText(font, size, pos, rgba(f.color, 1.0f, static_cast<u8>(255 * fade)), f.text.c_str());
        }
    }

    // ---- player frame (above the action bar) ----
    const auto& s = m_game.self;
    const float fw = 330.0f, fx = ds.x * 0.5f - fw * 0.5f, fy = ds.y - 44.0f - 12.0f - 12.0f - 52.0f;
    char buf[96];
    std::snprintf(buf, sizeof buf, "%u / %u", s.health, s.maxHealth);
    bar(fg, {fx, fy}, {fw, 16.0f}, s.maxHealth ? static_cast<float>(s.health) / s.maxHealth : 0.0f, IM_COL32(190, 45, 40, 235), buf);
    const float half = fw * 0.5f - 2.0f;
    std::snprintf(buf, sizeof buf, "%u", s.stamina);
    bar(fg, {fx, fy + 19.0f}, {half, 10.0f}, s.maxStamina ? static_cast<float>(s.stamina) / s.maxStamina : 0.0f, IM_COL32(220, 180, 60, 235), "");
    bar(fg, {fx + half + 4.0f, fy + 19.0f}, {half, 10.0f}, s.maxMana ? static_cast<float>(s.mana) / s.maxMana : 0.0f, IM_COL32(60, 110, 230, 235), "");
    if (m_game.character)
    {
        const ClassDef* c = cdb.classByHash(m_game.character->spec ? m_game.character->spec : m_game.character->cls);
        std::snprintf(buf, sizeof buf, "Lv %u %s", m_game.character->level, c ? c->name.c_str() : "(no class)");
        fg->AddText({fx, fy - 17.0f}, IM_COL32(230, 230, 230, 230), buf);
        if (m_game.character->xpToNext > 0)
        {
            const float xf = static_cast<float>(m_game.character->xp) / static_cast<float>(m_game.character->xpToNext);
            fg->AddRectFilled({fx + 120.0f, fy - 10.0f}, {fx + fw, fy - 6.0f}, IM_COL32(20, 20, 30, 200), 2.0f);
            fg->AddRectFilled({fx + 120.0f, fy - 10.0f}, {fx + 120.0f + (fw - 120.0f) * xf, fy - 6.0f}, IM_COL32(170, 110, 230, 230), 2.0f);
        }
    }
    // Own statuses, left of the player frame.
    if (const auto it = m_game.statuses.find(me); it != m_game.statuses.end())
    {
        float x = fx - 4.0f;
        for (const auto& st : it->second.update.statuses)
        {
            const StatusDef* d = cdb.statusByHash(st.status);
            if (!d) continue;
            const float left = st.remaining - static_cast<float>(now - it->second.at);
            if (left <= 0.0f) continue;
            x -= 30.0f;
            const ImVec2 a{x, fy}, b{x + 26.0f, fy + 26.0f};
            fg->AddRectFilled(a, b, rgba(d->color, 0.8f, 230), 4.0f);
            fg->AddRect(a, b, d->harmful ? IM_COL32(255, 80, 60, 255) : IM_COL32(120, 230, 120, 255), 4.0f, 0, 1.5f);
            std::snprintf(buf, sizeof buf, "%.0f", std::ceil(left));
            fg->AddText({a.x + 3, a.y + 7}, IM_COL32(0, 0, 0, 230), buf);
            if (st.stacks > 1)
            {
                std::snprintf(buf, sizeof buf, "%u", st.stacks);
                fg->AddText({b.x - 8, b.y - 13}, IM_COL32(255, 255, 255, 255), buf);
            }
            if (ImGui::IsMouseHoveringRect(a, b)) ImGui::SetTooltip("%s\n%s", d->name.c_str(), d->description.c_str());
        }
    }

    // ---- cast bar ----
    if (m_game.cast)
    {
        const auto& c = *m_game.cast;
        const AbilityDef* a = cdb.abilityByHash(c.ability);
        const float k = static_cast<float>((now - c.start) / std::max(0.01, c.end - c.start));
        if (k > 1.6f) m_game.cast.reset();
        else
        {
            std::snprintf(buf, sizeof buf, "%s  %.1f", a ? a->name.c_str() : "?", std::max(0.0, c.end - now));
            bar(fg, {ds.x * 0.5f - 130.0f, fy - 44.0f}, {260.0f, 14.0f}, c.channel ? 1.0f - k : k, a ? rgba(a->color, 1.0f, 235) : IM_COL32(200, 200, 200, 235), buf);
        }
    }

    // ---- target frame: the current target (else what's under the cursor, marked as hover) ----
    const bool hoverOnly = !m_game.currentTarget;
    net::NetId tid = m_game.currentTarget ? m_game.currentTarget : m_game.softTarget;
    if (const auto it = m_remotes.entities().find(tid); it != m_remotes.entities().end())
    {
        const auto& e = it->second;
        const float tw = 260.0f, tx = ds.x * 0.5f - tw * 0.5f, ty = 18.0f;
        const bool creature = e.kind == net::EntityKind::Creature;
        std::snprintf(buf, sizeof buf, "%s  (%u)%s%s", e.name.c_str(), e.level, (e.state & net::kStateDead) ? "  dead" : "", hoverOnly ? "   (hover - click or Tab to target)" : "");
        if (!hoverOnly) fg->AddRect({tx - 6.0f, ty - 4.0f}, {tx + tw + 6.0f, ty + 34.0f}, creature ? IM_COL32(255, 70, 50, 200) : IM_COL32(80, 230, 110, 200), 4.0f, 0, 2.0f);
        fg->AddText({tx, ty}, creature ? IM_COL32(255, 190, 150, 255) : IM_COL32(220, 240, 255, 255), buf);
        bar(fg, {tx, ty + 18.0f}, {tw, 12.0f}, static_cast<float>(e.health) / 255.0f, creature ? IM_COL32(200, 60, 50, 235) : IM_COL32(70, 190, 80, 235),
            (std::to_string(static_cast<int>(std::lround(e.health / 2.55))) + "%").c_str());
        if (const auto cit = m_game.remoteCasts.find(tid); cit != m_game.remoteCasts.end() && now < cit->second.end)
        {
            const AbilityDef* a = cdb.abilityByHash(cit->second.ability);
            const float k = static_cast<float>((now - cit->second.start) / std::max(0.01, cit->second.end - cit->second.start));
            bar(fg, {tx, ty + 33.0f}, {tw, 8.0f}, k, IM_COL32(230, 200, 90, 220), "");
            fg->AddText({tx + tw + 6.0f, ty + 29.0f}, IM_COL32(230, 200, 90, 230), a ? a->name.c_str() : "casting");
        }
        float sx = tx;
        if (const auto sit = m_game.statuses.find(tid); sit != m_game.statuses.end())
            for (const auto& st : sit->second.update.statuses)
            {
                const StatusDef* d = cdb.statusByHash(st.status);
                if (!d || st.remaining - static_cast<float>(now - sit->second.at) <= 0.0f) continue;
                fg->AddRectFilled({sx, ty + 44.0f}, {sx + 16.0f, ty + 60.0f}, rgba(d->color, 0.8f, 230), 3.0f);
                fg->AddRect({sx, ty + 44.0f}, {sx + 16.0f, ty + 60.0f}, d->harmful ? IM_COL32(255, 80, 60, 255) : IM_COL32(120, 230, 120, 255), 3.0f);
                if (ImGui::IsMouseHoveringRect({sx, ty + 44.0f}, {sx + 16.0f, ty + 60.0f})) ImGui::SetTooltip("%s", d->name.c_str());
                sx += 19.0f;
            }
        if (const auto dit = m_game.dps.find(tid); dit != m_game.dps.end() && now - dit->second.last < 8.0)
        {
            const double span = std::max(1.0, dit->second.last - dit->second.start);
            std::snprintf(buf, sizeof buf, "your DPS %.1f  (%.0f in %.0f s)", dit->second.total / span, dit->second.total, span);
            fg->AddText({tx, ty + 62.0f}, IM_COL32(200, 200, 200, 220), buf);
        }
    }

    // ---- death ----
    if (s.state & net::kStateDead)
    {
        fg->AddRectFilled({0, 0}, ds, IM_COL32(60, 0, 0, 70));
        const char* t = "You died";
        ImFont* font = ImGui::GetFont();
        const float size = ImGui::GetFontSize() * 2.5f;
        const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, t);
        fg->AddText(font, size, {ds.x * 0.5f - ts.x * 0.5f, ds.y * 0.35f}, IM_COL32(255, 220, 220, 255), t);
        ImGui::SetNextWindowPos({ds.x * 0.5f, ds.y * 0.35f + ts.y + 16.0f}, ImGuiCond_Always, {0.5f, 0.0f});
        if (ImGui::Begin("##respawn", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
        {
            ImGui::TextUnformatted("You'll respawn at the spawn point in a few seconds.");
            if (ImGui::Button("Respawn now", {200, 30})) sendAction(net::ActionKind::Respawn);
        }
        ImGui::End();
    }
}

// ---- windows ------------------------------------------------------------------------------------

void ClientApp::drawClassPicker()
{
    if (!m_online || !m_game.character || !(m_game.character->flags & net::kCharNeedsClass) || m_game.classPickerDismissed || m_bench.observe) return;
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({ds.x * 0.5f, ds.y * 0.4f}, ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({620, 0});
    bool open = true;
    if (ImGui::Begin("Choose your class", &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize))
    {
        ImGui::TextWrapped("Pick a starter class. At level %d you'll choose one of its three specializations.", m_content.combat.progression().specLevel);
        ImGui::Spacing();
        for (const ClassDef* c : m_content.combat.starters())
        {
            ImGui::PushID(c->id.c_str());
            ImGui::PushStyleColor(ImGuiCol_Button, rgba(c->color, 0.8f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, rgba(c->color, 1.05f));
            if (ImGui::Button(c->name.c_str(), {140, 44})) sendAction(net::ActionKind::ChooseClass, {}, {c->id});
            ImGui::PopStyleColor(2);
            ImGui::SameLine();
            ImGui::BeginGroup();
            ImGui::TextWrapped("%s", c->description.c_str());
            std::string specs = "Becomes: ";
            for (const ClassDef* sp : m_content.combat.specializations(c->id)) specs += sp->name + "  ";
            ImGui::TextDisabled("%s", specs.c_str());
            ImGui::EndGroup();
            ImGui::PopID();
            ImGui::Spacing();
        }
        ImGui::TextDisabled("(Close to decide later: weapon attacks work without a class. P opens the Character window.)");
    }
    ImGui::End();
    if (!open) m_game.classPickerDismissed = true;
}

void ClientApp::drawCharacterWindow()
{
    if (!m_game.showCharacter) return;
    const CombatDatabase& cdb = m_content.combat;
    ImGui::SetNextWindowPos({ImGui::GetIO().DisplaySize.x * 0.5f - 260.0f, 90.0f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({520, 0}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Character (P)", &m_game.showCharacter))
    {
        ImGui::End();
        return;
    }
    if (!m_game.character)
    {
        ImGui::TextDisabled("Waiting for the server...");
        ImGui::End();
        return;
    }
    const auto& ch = *m_game.character;
    const ClassDef* cls = cdb.classByHash(ch.cls);
    const ClassDef* spec = cdb.classByHash(ch.spec);
    ImGui::Text("%s  -  level %u%s", cls ? cls->name.c_str() : "No class yet", ch.level, spec ? ("  -  " + spec->name).c_str() : "");
    if (ch.xpToNext > 0)
    {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%u / %u XP", ch.xp, ch.xpToNext);
        ImGui::ProgressBar(static_cast<float>(ch.xp) / static_cast<float>(ch.xpToNext), {-1, 0}, buf);
    }
    else
    {
        ImGui::TextDisabled("Maximum level");
    }
    if (!cls)
    {
        if (ImGui::Button("Choose a class...")) m_game.classPickerDismissed = false;
    }
    if (ch.flags & net::kCharCanSpecialize)
    {
        ImGui::SeparatorText("Choose a specialization");
        for (const ClassDef* sp : cdb.specializations(cls ? cls->id : std::string()))
        {
            ImGui::PushID(sp->id.c_str());
            ImGui::PushStyleColor(ImGuiCol_Button, rgba(sp->color, 0.8f));
            if (ImGui::Button(sp->name.c_str(), {130, 36})) sendAction(net::ActionKind::ChooseSpec, {}, {sp->id});
            ImGui::PopStyleColor();
            ImGui::SameLine();
            ImGui::TextWrapped("%s", sp->description.c_str());
            ImGui::PopID();
        }
    }
    ImGui::SeparatorText("Abilities");
    for (u32 h : ch.abilities)
        if (const AbilityDef* a = cdb.abilityByHash(h))
        {
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(rgba(a->color, 1.2f)), "%s", a->name.c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", a->description.c_str());
            ImGui::SameLine(160);
            ImGui::TextDisabled("%s", a->description.c_str());
        }
    if (cls)
    {
        ImGui::SeparatorText("Coming up");
        int shown = 0;
        for (const ClassDef* c : {cls, spec})
            if (c)
                for (const auto& g : c->abilities)
                    if (g.level > ch.level && shown < 6)
                        if (const AbilityDef* a = cdb.ability(g.ability))
                        {
                            ImGui::TextDisabled("Level %d: %s", g.level, a->name.c_str());
                            ++shown;
                        }
        if (!spec && ch.level < cdb.progression().specLevel) ImGui::TextDisabled("Level %d: choose a specialization", cdb.progression().specLevel);
    }
    if (ch.flags & net::kCharDevCommands)
    {
        ImGui::SeparatorText("Dev");
        if (ImGui::Button("+1 level")) sendAction(net::ActionKind::SetLevel, {ch.level + 1});
        ImGui::SameLine();
        if (ImGui::Button("Level 10")) sendAction(net::ActionKind::SetLevel, {10});
        ImGui::SameLine();
        if (ImGui::Button("Level 20")) sendAction(net::ActionKind::SetLevel, {20});
        ImGui::SameLine();
        if (ImGui::Button("Return to spawn")) sendAction(net::ActionKind::ReturnToSpawn);
        ImGui::SameLine();
        if (ImGui::Button("Reset class"))
        {
            sendAction(net::ActionKind::ResetClass);
            m_game.classPickerDismissed = false;
        }
        ImGui::TextUnformatted("Spawn in front of you:");
        for (const auto& c : cdb.creatures())
        {
            ImGui::SameLine();
            if (ImGui::SmallButton(c.name.c_str())) sendAction(net::ActionKind::SpawnCreature, {}, {c.id});
        }
    }
    ImGui::End();
}

} // namespace bq::client
