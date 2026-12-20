// Particle effects in the client (docs/VFX.md): the particle system, the sprite atlas, hot reload,
// and the hooks that play effects for casts, projectiles, hits, statuses, fire blocks, animation
// events, level-ups, deaths and broken blocks. Everything here is presentation: the server
// knows nothing about it, and the effect files are outside the content hash.
#include "ClientApp.h"

#include "bq/core/Log.h"
#include "bq/vfx/ParticleAtlas.h"

#include <imgui.h>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <unordered_set>

namespace bq::client
{
namespace
{

constexpr float kBlockFxRange = 40.0f;   // fire blocks closer than this get their effect
constexpr float kBlockFxRelease = 46.0f; // ... and lose it past this (no flicker at the edge)
constexpr double kAnchorTimeout = 0.5;   // an entity not drawn this long has left: its loops stop

struct QualityLevel
{
    const char* name;
    u32 budget;
    float spawnScale;
};
constexpr QualityLevel kQuality[] = {
    {"off", 0, 0.0f},
    {"low", 4096, 0.4f},
    {"medium", 8192, 0.7f},
    {"high", vfx::kMaxParticles, 1.0f},
};

glm::vec3 tintOf(u32 rgba)
{
    return vfx::linearFromSrgb(rgba);
}

u64 cellKey(const glm::vec3& p)
{
    const auto c = [](float v)
    { return static_cast<u64>(static_cast<i64>(std::floor(v)) + (1 << 20)) & 0x1FFFFF; };
    return (c(p.x) << 42) | (c(p.y) << 21) | c(p.z);
}

} // namespace

void ClientApp::initVfx()
{
    int quality = 3;
    if (auto q = m_cli.get("particles"))
    {
        quality = -1;
        for (int i = 0; i < 4; ++i)
            if (*q == kQuality[i].name) quality = i;
        if (quality < 0)
        {
            BQ_LOG_WARN("vfx", "--particles wants off, low, medium or high, not '{}'", *q);
            quality = 3;
        }
    }
    m_vfx = std::make_unique<vfx::ParticleSystem>();
    setVfxQuality(quality);
    reloadVfx(true);
#if !defined(BQ_SHIPPING)
    m_vfxWatch = std::make_unique<vfs::FileWatcher>(m_assets.vfs);
    m_vfxWatch->watchDirectory("assets:/vfx", ".json");
    m_vfxWatch->watchDirectory(std::string(vfx::kParticleTextureDir), ".png");
    m_vfxWatch->startBackground();
#endif
}

void ClientApp::shutdownVfx()
{
    m_vfxWatch.reset();
    m_vfx.reset();
}

void ClientApp::setVfxQuality(int level)
{
    m_vfxQuality = std::clamp(level, 0, 3);
    if (!m_vfx) return;
    m_vfx->setQuality(kQuality[m_vfxQuality].budget, kQuality[m_vfxQuality].spawnScale);
    // Persistent loops were dropped by "off" (or must restart at the new rate): start over.
    m_vfx->clear();
    m_castFx.clear();
    m_projectileFx.clear();
    m_statusFx.clear();
    m_lootFx.clear();
    m_blockFx.clear();
    m_stampFx.clear();
    m_vfxDemo = 0;
}

void ClientApp::reloadVfx(bool initial)
{
    if (!m_vfx) return;
    std::vector<std::string> errors;
    auto defs = std::make_shared<vfx::VfxDefs>(vfx::loadVfxDefs(m_assets.vfs, errors));
    for (const auto& e : errors) BQ_LOG_WARN("vfx", "{}", e);
    for (const auto& s : vfx::checkVfxSprites(m_assets.vfs, *defs)) BQ_LOG_WARN("vfx", "missing sprite '{}' (textures/particles/{}.png): it draws as a soft dot", s, s);
    std::string err;
    auto atlas = vfx::buildParticleAtlas(m_assets.vfs, 2048, &err);
    if (!atlas) BQ_LOG_WARN("vfx", "particle atlas: {}", err);
    else
    {
        for (const auto& w : atlas->warnings) BQ_LOG_WARN("vfx", "{}", w);
        if (!m_renderer.setParticleAtlas(*atlas) && !initial) BQ_LOG_WARN("vfx", "particle atlas upload failed");
        m_vfx->setSprites(atlas->rects);
    }
    m_vfxDefs = defs;
    m_vfx->setDefs(defs);
    BQ_LOG_INFO("vfx", "{} effects, {} sprites{}", defs->effects.size(), atlas ? atlas->rects.size() : 0, initial ? "" : " (reloaded)");
    // Handles to effects that no longer exist are dead; the hooks start them again as needed.
}

vfx::EffectHandle ClientApp::playVfx(std::string_view name, const glm::vec3& at, const glm::vec3& tint, float radius, const glm::vec3& dir)
{
    if (!m_vfx) return 0;
    return m_vfx->play(name, {.pos = at, .dir = dir, .tint = tint, .radius = radius});
}

vfx::EffectHandle ClientApp::playVfx(const vfx::EffectDef* def, const glm::vec3& at, const glm::vec3& tint, float radius, const glm::vec3& dir)
{
    if (!m_vfx || !def) return 0;
    return m_vfx->play(*def, {.pos = at, .dir = dir, .tint = tint, .radius = radius});
}

void ClientApp::noteVfxAnchor(net::NetId id, const glm::vec3& feet, float yaw, float height, const glm::vec3* handR, const glm::vec3* handL)
{
    VfxAnchor& a = m_vfxAnchors[id];
    a.feet = feet;
    a.height = height;
    a.seen = m_frameTime;
    // Without a model's sockets: the hands sit at the avatar boxes' attach points.
    const glm::mat4 m = glm::rotate(glm::translate(glm::mat4(1.0f), feet), -yaw, glm::vec3(0.0f, 1.0f, 0.0f));
    const float s = height / 1.8f;
    a.handR = handR ? *handR : glm::vec3(m * glm::vec4(0.38f * s, 0.95f * s, -0.3f * s, 1.0f));
    a.handL = handL ? *handL : glm::vec3(m * glm::vec4(-0.38f * s, 0.95f * s, -0.3f * s, 1.0f));
}

const ClientApp::VfxAnchor* ClientApp::vfxAnchor(net::NetId id) const
{
    auto it = m_vfxAnchors.find(id);
    return it == m_vfxAnchors.end() ? nullptr : &it->second;
}

glm::vec3 ClientApp::vfxCentre(net::NetId id, const glm::vec3& fallback) const
{
    const VfxAnchor* a = vfxAnchor(id);
    return a ? a->feet + glm::vec3(0.0f, a->height * 0.55f, 0.0f) : fallback;
}

// ---- gameplay hooks -------------------------------------------------------------------------

void ClientApp::vfxCast(const net::CastEvent& e, const AbilityDef* a)
{
    if (!m_vfx || !m_vfxDefs) return;
    const auto stopCast = [&]
    {
        if (auto it = m_castFx.find(e.caster); it != m_castFx.end())
        {
            for (auto h : it->second.handles) m_vfx->stop(h);
            m_castFx.erase(it);
        }
    };
    if (!a)
    {
        stopCast();
        return;
    }
    const glm::vec3 tint = tintOf(a->color);
    const VfxAnchor* anchor = vfxAnchor(e.caster);
    switch (e.phase)
    {
        case net::CastPhase::Start:
        {
            stopCast();
            if (e.duration <= 0.0f || !anchor) break; // instant: only the release
            const vfx::EffectDef* def = vfx::abilityEffect(*m_vfxDefs, a->id, "cast");
            if (!def) break;
            CastFx fx;
            fx.handles[0] = playVfx(def, anchor->handR, tint);
            fx.handles[1] = playVfx(def, anchor->handL, tint);
            m_castFx[e.caster] = fx;
            break;
        }
        case net::CastPhase::Complete:
        {
            stopCast();
            const glm::vec3 at = anchor ? anchor->handR : e.point;
            glm::vec3 dir = e.point - at;
            dir = glm::length(dir) > 0.01f ? glm::normalize(dir) : glm::vec3(0.0f, 1.0f, 0.0f);
            playVfx(vfx::abilityEffect(*m_vfxDefs, a->id, "release"), at, tint, 1.0f, dir);
            if (a->kind == AbilityKind::SelfAoe && anchor)
                playVfx(vfx::abilityEffect(*m_vfxDefs, a->id, "area"), anchor->feet + glm::vec3(0.0f, 0.1f, 0.0f), tint, static_cast<float>(a->radius));
            else if (a->kind == AbilityKind::GroundAoe)
                m_vfxAreas.push_back({m_frameTime + std::max(0.4, a->delay), e.point, a->id, tint, static_cast<float>(a->radius)});
            else if (a->kind == AbilityKind::Dash && anchor)
                playVfx(vfx::abilityEffect(*m_vfxDefs, a->id, "impact"), anchor->feet + glm::vec3(0.0f, 0.9f, 0.0f), tint);
            break;
        }
        case net::CastPhase::Interrupt:
        case net::CastPhase::Rejected: stopCast(); break;
    }
}

void ClientApp::vfxProjectileEnd(u32 id, const glm::vec3& at, net::NetId hit)
{
    if (!m_vfx || !m_vfxDefs) return;
    u32 ability = 0;
    if (auto it = m_projectileFx.find(id); it != m_projectileFx.end())
    {
        m_vfx->stop(it->second.handle);
        ability = it->second.ability;
        m_projectileFx.erase(it);
    }
    else if (auto p = m_game.projectiles.find(id); p != m_game.projectiles.end())
        ability = p->second.ability;
    const AbilityDef* a = m_content.combat.abilityByHash(ability);
    if (!a) return;
    const glm::vec3 where = hit ? vfxCentre(hit, at) : at;
    playVfx(vfx::abilityEffect(*m_vfxDefs, a->id, "impact"), where, tintOf(a->color));
}

void ClientApp::vfxCombatEvent(const net::CombatEvent& ev, bool crit, bool heal)
{
    if (!m_vfx || !m_vfxDefs) return;
    const VfxAnchor* target = vfxAnchor(ev.target);
    if (!target) return;
    const glm::vec3 at = vfxCentre(ev.target, target->feet);
    if (heal) playVfx("combat.heal", at);
    else if (ev.amount > 0.0f) playVfx(crit ? "combat.crit" : "combat.hit", at);
    // Melee and targeted abilities land here (projectiles have their own impact, ground AoEs
    // their area): the ability's impact effect too.
    if (const AbilityDef* a = m_content.combat.abilityByHash(ev.what))
        if (a->kind == AbilityKind::MeleeArc || a->kind == AbilityKind::Targeted)
            playVfx(vfx::abilityEffect(*m_vfxDefs, a->id, "impact"), at, tintOf(a->color));
}

void ClientApp::vfxStatuses(net::NetId entity, const net::StatusUpdate& u)
{
    if (!m_vfx || !m_vfxDefs) return;
    auto& active = m_statusFx[entity];
    // Stop the loops of statuses that ended.
    for (auto it = active.begin(); it != active.end();)
    {
        const bool still = std::any_of(u.statuses.begin(), u.statuses.end(), [&](const net::StatusEntry& s)
        { return s.status == it->first; });
        if (still)
        {
            ++it;
            continue;
        }
        m_vfx->stop(it->second);
        it = active.erase(it);
    }
    const VfxAnchor* anchor = vfxAnchor(entity);
    if (!anchor) return; // not drawn yet: updateVfx starts them when it is
    for (const auto& s : u.statuses)
    {
        if (active.contains(s.status) && m_vfx->alive(active[s.status])) continue;
        const StatusDef* def = m_content.combat.statusByHash(s.status);
        if (!def) continue;
        const vfx::EffectDef* fx = vfx::statusEffect(*m_vfxDefs, def->id, def->harmful);
        if (!fx) continue;
        active[s.status] = playVfx(fx, anchor->feet, tintOf(def->color), anchor->height);
    }
    if (active.empty()) m_statusFx.erase(entity);
}

void ClientApp::vfxBlockBroken(const glm::ivec3& cell, Voxel before)
{
    if (!m_vfx || !m_vfxDefs || before.isEmpty() || before.material() == 0) return;
    const BlockDef& def = m_content.blockRegistry.def(before.material());
    const glm::vec3 at = glm::vec3(cell) + glm::vec3(0.5f);
    const glm::vec3 tint = tintOf(def.debugColor);
    if (const vfx::EffectDef* e = m_vfxDefs->find("block.break." + def.name, "block.break")) playVfx(e, at, tint);
}

void ClientApp::vfxAnimEvent(const model::ClipEvent& e, const glm::vec3& at)
{
    if (e.name == "vfx" && !e.tag.empty()) playVfx("vfx." + e.tag, at);
}

// ---- per frame ------------------------------------------------------------------------------

void ClientApp::updateVfx(FrameView& view, double now, float dt)
{
    if (!m_vfx) return;
    if (m_vfxWatch && now >= m_nextVfxPoll)
    {
        m_nextVfxPoll = now + 0.5;
        if (!m_vfxWatch->poll().empty())
        {
            BQ_LOG_INFO("vfx", "effect files changed: reloading");
            reloadVfx(false);
        }
    }
    if (!m_vfxDefs) return;

    // Our own body: online it has a net id; offline the anchor is 0 (no casts, but --vfx and
    // blocks don't need it).
    const net::NetId me = m_online && m_net.welcome() ? m_net.welcome()->entityId : 0;
    // buildAvatars notes it when the body is drawn (third person, with the hands' sockets).
    if (m_spawned)
        if (auto it = m_vfxAnchors.find(me); it == m_vfxAnchors.end() || now - it->second.seen > 0.05)
            noteVfxAnchor(me, eyePosition() - glm::vec3(0.0f, m_params.eyeHeight, 0.0f), m_yaw, 1.8f);

    // Cast glows follow the hands.
    for (auto it = m_castFx.begin(); it != m_castFx.end();)
    {
        const VfxAnchor* a = vfxAnchor(it->first);
        if (!a || now - a->seen > kAnchorTimeout)
        {
            for (auto h : it->second.handles) m_vfx->stop(h);
            it = m_castFx.erase(it);
            continue;
        }
        m_vfx->setTransform(it->second.handles[0], a->handR);
        m_vfx->setTransform(it->second.handles[1], a->handL);
        ++it;
    }

    // Projectile trails follow the same path addCombatAvatars draws.
    for (const auto& [id, pr] : m_game.projectiles)
    {
        const float t = static_cast<float>(now - pr.start);
        const glm::vec3 pos = pr.origin + pr.velocity * t - glm::vec3(0.0f, 0.5f * pr.gravity * t * t, 0.0f);
        const glm::vec3 vel = pr.velocity - glm::vec3(0.0f, pr.gravity * t, 0.0f);
        auto it = m_projectileFx.find(id);
        if (it == m_projectileFx.end())
        {
            const AbilityDef* a = m_content.combat.abilityByHash(pr.ability);
            const vfx::EffectDef* def = a ? vfx::abilityEffect(*m_vfxDefs, a->id, "projectile") : nullptr;
            it = m_projectileFx.emplace(id, ProjectileFx{def ? playVfx(def, pos, tintOf(a->color), 1.0f, -vel) : 0, pr.ability}).first;
        }
        m_vfx->setTransform(it->second.handle, pos, -vel);
    }
    for (auto it = m_projectileFx.begin(); it != m_projectileFx.end();)
    {
        if (m_game.projectiles.contains(it->first)) ++it;
        else
        { // timed out without an end message
            m_vfx->stop(it->second.handle);
            it = m_projectileFx.erase(it);
        }
    }

    // Ground AoEs land when their telegraph runs out.
    for (auto it = m_vfxAreas.begin(); it != m_vfxAreas.end();)
    {
        if (now < it->at)
        {
            ++it;
            continue;
        }
        playVfx(vfx::abilityEffect(*m_vfxDefs, it->ability, "area"), it->point + glm::vec3(0.0f, 0.1f, 0.0f), it->tint, it->radius);
        it = m_vfxAreas.erase(it);
    }

    // Status loops follow their entity; ones whose entity left stop. Entities that came into view
    // with statuses already on get their loops now.
    for (auto it = m_statusFx.begin(); it != m_statusFx.end();)
    {
        const VfxAnchor* a = vfxAnchor(it->first);
        if (!a || now - a->seen > kAnchorTimeout)
        {
            for (auto& [_, h] : it->second) m_vfx->stop(h);
            it = m_statusFx.erase(it);
            continue;
        }
        for (auto& [_, h] : it->second) m_vfx->setTransform(h, a->feet);
        ++it;
    }
    for (const auto& [id, sv] : m_game.statuses)
        if (!sv.update.statuses.empty() && !m_statusFx.contains(id))
            if (const VfxAnchor* a = vfxAnchor(id); a && now - a->seen <= kAnchorTimeout) vfxStatuses(id, sv.update);

    // Deaths: a puff when an entity's dead bit appears.
    // Loot shimmer: looping sparkle on dead mobs that still hold loot.
    if (m_online)
    {
        std::unordered_set<net::NetId> lootNow;
        for (const auto& [id, e] : m_remotes.entities())
        {
            const bool dead = e.state & net::kStateDead;
            if (dead && m_vfxDead.insert(id).second)
                if (const VfxAnchor* a = vfxAnchor(id)) playVfx("entity.death", a->feet + glm::vec3(0.0f, 0.5f, 0.0f));
            if (!dead) m_vfxDead.erase(id);

            const bool lootable = dead && (e.current.flags & net::kEntityLootable);
            if (!lootable) continue;
            const VfxAnchor* a = vfxAnchor(id);
            const glm::vec3 pos = a ? a->feet : e.current.position;
            auto it = m_lootFx.find(id);
            if (it == m_lootFx.end() || !m_vfx->alive(it->second))
            {
                const vfx::EffectHandle h = playVfx("entity.loot", pos);
                if (h) m_lootFx[id] = h;
            }
            else
            {
                m_vfx->setTransform(it->second, pos);
            }
            lootNow.insert(id);
        }
        for (auto it = m_lootFx.begin(); it != m_lootFx.end();)
        {
            if (lootNow.contains(it->first)) ++it;
            else
            {
                m_vfx->stop(it->second);
                it = m_lootFx.erase(it);
            }
        }
    }
    else if (!m_lootFx.empty())
    {
        for (auto& [_, h] : m_lootFx) m_vfx->stop(h);
        m_lootFx.clear();
    }

    // Blocks with particle effects near the camera.
    if (m_world && now >= m_nextBlockFxScan)
    {
        m_nextBlockFxScan = now + 0.25;
        const glm::vec3 eye = view.cameraPos;
        std::unordered_set<u64> present;
        for (const auto& [coord, particles] : m_world->particles())
        {
            const glm::vec3 centre(static_cast<float>(coord.x * kChunkSize + 16), static_cast<float>(coord.y * kChunkSize + 16),
                static_cast<float>(coord.z * kChunkSize + 16));
            if (glm::length(centre - eye) > kBlockFxRelease + 28.0f) continue;
            for (const auto& p : particles)
            {
                const float d = glm::length(p.position - eye);
                if (d > kBlockFxRelease) continue;
                const u64 key = cellKey(p.position);
                auto it = m_blockFx.find(key);
                if (it != m_blockFx.end())
                {
                    if (m_vfx->alive(it->second)) present.insert(key);
                    continue;
                }
                if (d > kBlockFxRange) continue;
                const BlockDef& def = m_content.blockRegistry.def(p.material);
                if (!def.particles) continue;
                const vfx::EffectDef* fx = m_vfxDefs->effect(def.particles->effect);
                if (!fx) continue;
                const glm::vec3 tint = def.light ? glm::vec3(def.light->color[0], def.light->color[1], def.light->color[2]) : glm::vec3(1.0f);
                const vfx::EffectHandle h = playVfx(fx, p.position, tint);
                if (h)
                {
                    m_blockFx[key] = h;
                    present.insert(key);
                }
            }
        }
        for (auto it = m_blockFx.begin(); it != m_blockFx.end();)
        {
            if (present.contains(it->first)) ++it;
            else
            {
                m_vfx->stop(it->second);
                it = m_blockFx.erase(it);
            }
        }

        // Stamp standalone VFX and decoration-attached VFX near the camera.
        refreshNearbyStamps(eye);
        std::unordered_set<u64> stampPresent;
        auto stampKey = [](u64 poiKey, u32 kindBit, u32 idx) -> u64
        {
            u64 h = poiKey * 0x9E3779B97F4A7C15ull ^ (static_cast<u64>(kindBit) << 32) ^ static_cast<u64>(idx);
            h ^= h >> 30;
            h *= 0xBF58476D1CE4E5B9ull;
            h ^= h >> 27;
            return h;
        };
        auto tryStampLoop = [&](u64 key, std::string_view effectName, const glm::vec3& pos, float yawDeg, u32 tintRgba, float radius)
        {
            const vfx::EffectDef* fx = m_vfxDefs->effect(effectName);
            if (!fx) return;
            const float range = fx->cullDistance > 0.0f ? fx->cullDistance : kBlockFxRange;
            const float release = range + 6.0f;
            const float d = glm::length(pos - eye);
            if (d > release) return;
            auto it = m_stampFx.find(key);
            if (it != m_stampFx.end())
            {
                if (m_vfx->alive(it->second)) stampPresent.insert(key);
                return;
            }
            if (d > range) return;
            const float rad = -glm::radians(yawDeg);
            const glm::vec3 dir{std::sin(-rad), 0.0f, -std::cos(-rad)};
            const vfx::EffectHandle h = playVfx(fx, pos, tintOf(tintRgba), radius, dir);
            if (h)
            {
                m_stampFx[key] = h;
                stampPresent.insert(key);
            }
        };
        for (const auto& p : m_nearbyStamps)
        {
            if (!p.stamp) continue;
            if (!p.stamp->meta.vfx.empty())
            {
                const auto vfxs = p.vfx();
                for (u32 i = 0; i < static_cast<u32>(vfxs.size()); ++i)
                    tryStampLoop(stampKey(p.poiKey(), 0u, i), vfxs[i].effect, vfxs[i].pos, vfxs[i].yaw, vfxs[i].tint, vfxs[i].radius);
            }
            if (!p.stamp->meta.decorations.empty())
            {
                const auto decs = p.decorations();
                for (u32 i = 0; i < static_cast<u32>(decs.size()); ++i)
                {
                    const auto& d = decs[i];
                    if (d.vfx.empty()) continue;
                    glm::vec3 fxPos = d.pos;
                    const glm::mat4& world = d.worldMatrix;
                    bool usedSocket = false;
                    if (!d.vfxSocket.empty() && m_models)
                    {
                        if (const model::Model* m = m_models->model(d.model))
                        {
                            if (const model::Socket* sock = m->findSocket(d.vfxSocket))
                            {
                                auto [it, fresh] = m_partMats.try_emplace(m);
                                if (fresh) model::evaluate(*m, nullptr, it->second);
                                const glm::mat4 sm = world * model::socketMatrix(*sock, it->second);
                                fxPos = glm::vec3(sm[3]);
                                usedSocket = true;
                            }
                        }
                    }
                    if (!usedSocket) fxPos = glm::vec3(world * glm::vec4(d.vfxOffset, 1.0f));
                    tryStampLoop(stampKey(p.poiKey(), 1u, i), d.vfx, fxPos, d.yaw, d.tint, d.scale);
                }
            }
        }
        for (auto it = m_stampFx.begin(); it != m_stampFx.end();)
        {
            if (stampPresent.contains(it->first)) ++it;
            else
            {
                m_vfx->stop(it->second);
                it = m_stampFx.erase(it);
            }
        }
    }

    // --vfx NAME: the effect on the ground a few metres in front of the player. A looping effect
    // plays once and follows; a one-shot plays again every --vfx-every seconds (default 2).
    if (!m_vfxDemoName.empty() && m_spawned)
    {
        glm::vec3 fwd = viewForward();
        fwd.y = 0.0f;
        fwd = glm::length(fwd) > 1e-3f ? glm::normalize(fwd) : glm::vec3(0.0f, 0.0f, -1.0f);
        const glm::vec3 at = eyePosition() - glm::vec3(0.0f, m_params.eyeHeight, 0.0f) + fwd * m_vfxDemoAhead;
        const vfx::EffectDef* def = m_vfxDefs->effect(m_vfxDemoName);
        if (def && def->looping)
        {
            if (!m_vfx->alive(m_vfxDemo)) m_vfxDemo = playVfx(def, at, tintOf(m_vfxDemoTint), m_vfxDemoRadius);
            else m_vfx->setTransform(m_vfxDemo, at);
        }
        else if (def && now >= m_vfxDemoNext)
        {
            m_vfxDemoNext = now + m_vfxDemoEvery;
            m_vfxDemo = playVfx(def, at, tintOf(m_vfxDemoTint), m_vfxDemoRadius);
        }
    }

    // Forget anchors of entities long gone.
    std::erase_if(m_vfxAnchors, [&](const auto& kv)
    { return now - kv.second.seen > 5.0; });

    m_vfx->update(dt, view.cameraPos);
    m_vfx->build(m_particleDraw, view.cameraPos);
    view.particles = &m_particleDraw;
    // Effect lights join the block and player lights; the nearest 64 win.
    m_vfxLights.clear();
    m_vfx->lights(m_vfxLights, view.cameraPos);
    if (!m_vfxLights.empty())
    {
        for (const auto& l : m_vfxLights)
        {
            GpuPointLight g{};
            g.posRadius[0] = l.pos.x;
            g.posRadius[1] = l.pos.y;
            g.posRadius[2] = l.pos.z;
            g.posRadius[3] = l.radius;
            g.colorIntensity[0] = l.color.r;
            g.colorIntensity[1] = l.color.g;
            g.colorIntensity[2] = l.color.b;
            g.colorIntensity[3] = l.intensity;
            view.lights.push_back(g);
        }
        const glm::vec3 eye = view.cameraPos;
        const auto d2 = [&](const GpuPointLight& g)
        {
            const glm::vec3 d = glm::vec3(g.posRadius[0], g.posRadius[1], g.posRadius[2]) - eye;
            return glm::dot(d, d);
        };
        std::sort(view.lights.begin(), view.lights.end(), [&](const GpuPointLight& a, const GpuPointLight& b)
        { return d2(a) < d2(b); });
        if (view.lights.size() > kMaxPointLights) view.lights.resize(kMaxPointLights);
    }
}

void ClientApp::drawVfxDebug()
{
    if (!ImGui::CollapsingHeader("Particles")) return;
    if (!m_vfx)
    {
        ImGui::TextDisabled("particles off");
        return;
    }
    const vfx::ParticleStats& s = m_vfx->stats();
    ImGui::Text("%u particles, %u effects (%u culled), %u starved", s.particles, s.effects, s.culled, s.starved);
    ImGui::Text("update %.2f ms  build %.2f ms  drawn %u", s.updateMs, s.buildMs, m_renderer.stats().particles);
    ImGui::Text("%zu effect defs; loops: %zu casts, %zu trails, %zu statuses, %zu blocks", m_vfxDefs ? m_vfxDefs->effects.size() : 0,
        m_castFx.size(), m_projectileFx.size(), m_statusFx.size(), m_blockFx.size());
    int q = m_vfxQuality;
    if (ImGui::Combo("Quality", &q, "Off\0Low\0Medium\0High\0")) setVfxQuality(q);
    if (ImGui::Button("Reload effects")) reloadVfx(false);
    static char name[96] = "combat.crit";
    ImGui::SetNextItemWidth(200.0f);
    ImGui::InputText("##vfxname", name, sizeof(name));
    ImGui::SameLine();
    if (ImGui::Button("Play in front")) playVfx(name, cameraPosition() + viewForward() * 4.0f, glm::vec3(1.0f, 0.5f, 0.2f), 3.0f);
}

} // namespace bq::client
