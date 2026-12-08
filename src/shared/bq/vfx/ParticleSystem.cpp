#include "bq/vfx/ParticleSystem.h"

#include "bq/core/Clock.h"

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace bq::vfx
{
namespace
{

// xorshift32: small, fast, deterministic per effect.
float rnd(u32& s)
{
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return static_cast<float>(s >> 8) * (1.0f / 16777216.0f);
}

u32 mixSeed(u32 x)
{
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x ? x : 1u;
}

void basis(const glm::vec3& d, glm::vec3& t1, glm::vec3& t2)
{
    const glm::vec3 up = std::abs(d.y) < 0.95f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
    t1 = glm::normalize(glm::cross(up, d));
    t2 = glm::cross(d, t1);
}

glm::vec3 inCone(const glm::vec3& d, const glm::vec3& t1, const glm::vec3& t2, float angleDeg, u32& s)
{
    const float cosMax = std::cos(glm::radians(angleDeg));
    const float c = 1.0f - rnd(s) * (1.0f - cosMax);
    const float sn = std::sqrt(std::max(0.0f, 1.0f - c * c));
    const float phi = glm::two_pi<float>() * rnd(s);
    return t1 * (sn * std::cos(phi)) + t2 * (sn * std::sin(phi)) + d * c;
}

glm::vec3 unitVector(u32& s)
{
    const float z = rnd(s) * 2.0f - 1.0f;
    const float r = std::sqrt(std::max(0.0f, 1.0f - z * z));
    const float phi = glm::two_pi<float>() * rnd(s);
    return {r * std::cos(phi), z, r * std::sin(phi)};
}

// Stochastic rounding, so 0.3 spawns per frame averages out.
u32 roundCount(float v, u32& s)
{
    const float f = std::floor(v);
    return static_cast<u32>(f) + (rnd(s) < v - f ? 1u : 0u);
}

constexpr u32 kSlotBits = 16;
constexpr u32 kSlotMask = (1u << kSlotBits) - 1;

} // namespace

void ParticleSystem::Particles::push(const glm::vec3& p, const glm::vec3& v, float l, float r, float sp, float sc, u32 fx, u16 em)
{
    pos.push_back(p);
    vel.push_back(v);
    age.push_back(0.0f);
    life.push_back(l);
    rot.push_back(r);
    spin.push_back(sp);
    scale.push_back(sc);
    effect.push_back(fx);
    emitter.push_back(em);
}

void ParticleSystem::Particles::swapRemove(size_t i)
{
    const size_t last = size() - 1;
    if (i != last)
    {
        pos[i] = pos[last];
        vel[i] = vel[last];
        age[i] = age[last];
        life[i] = life[last];
        rot[i] = rot[last];
        spin[i] = spin[last];
        scale[i] = scale[last];
        effect[i] = effect[last];
        emitter[i] = emitter[last];
    }
    pos.pop_back();
    vel.pop_back();
    age.pop_back();
    life.pop_back();
    rot.pop_back();
    spin.pop_back();
    scale.pop_back();
    effect.pop_back();
    emitter.pop_back();
}

void ParticleSystem::Particles::clear()
{
    pos.clear();
    vel.clear();
    age.clear();
    life.clear();
    rot.clear();
    spin.clear();
    scale.clear();
    effect.clear();
    emitter.clear();
}

ParticleSystem::ParticleSystem() = default;
ParticleSystem::~ParticleSystem() = default;

void ParticleSystem::setDefs(std::shared_ptr<const VfxDefs> defs)
{
    m_p.clear();
    m_defs = std::move(defs);
    for (u32 i = 0; i < m_effects.size(); ++i)
    {
        Effect& fx = m_effects[i];
        if (!fx.used) continue;
        fx.def = m_defs ? m_defs->effect(fx.name) : nullptr;
        fx.live = 0;
        if (!fx.def)
        {
            fx.used = false;
            ++fx.generation;
            m_free.push_back(i);
            continue;
        }
        restartEmitters(fx);
    }
}

void ParticleSystem::setSprites(std::unordered_map<std::string, glm::vec4> rects)
{
    m_sprites = std::move(rects);
    for (auto& fx : m_effects)
        if (fx.used)
            for (auto& em : fx.emitters)
            {
                auto it = m_sprites.find(em.def->sprite);
                em.uv = it == m_sprites.end() ? glm::vec4(0.0f) : it->second;
            }
}

void ParticleSystem::setQuality(u32 budget, float spawnScale)
{
    m_budget = std::min(budget, kMaxParticles);
    m_spawnScale = std::max(0.0f, spawnScale);
    if (m_budget == 0) clear();
}

void ParticleSystem::restartEmitters(Effect& fx)
{
    fx.emitters.clear();
    for (const auto& d : fx.def->emitters)
    {
        Emitter em;
        em.def = &d;
        auto it = m_sprites.find(d.sprite);
        if (it != m_sprites.end()) em.uv = it->second;
        fx.emitters.push_back(em);
    }
}

EffectHandle ParticleSystem::play(std::string_view name, const SpawnParams& p)
{
    if (!m_defs) return 0;
    const EffectDef* def = m_defs->effect(name);
    return def ? play(*def, p) : 0;
}

EffectHandle ParticleSystem::play(const EffectDef& def, const SpawnParams& p)
{
    if (m_budget == 0 || def.emitters.empty()) return 0;
    u32 slot;
    if (!m_free.empty())
    {
        slot = m_free.back();
        m_free.pop_back();
    }
    else
    {
        if (m_effects.size() >= kSlotMask) return 0;
        slot = static_cast<u32>(m_effects.size());
        m_effects.emplace_back();
    }
    Effect& fx = m_effects[slot];
    const u32 gen = fx.generation;
    fx = Effect{};
    fx.generation = gen;
    fx.used = true;
    fx.def = &def;
    fx.name = def.id;
    fx.pos = fx.prevPos = p.pos;
    const float len = glm::length(p.dir);
    fx.dir = len > 1e-5f ? p.dir / len : glm::vec3(0.0f, 1.0f, 0.0f);
    fx.tint = p.tint;
    fx.radius = p.radius;
    fx.rng = mixSeed(p.seed ? p.seed : (m_seed += 0x9E3779B9u));
    restartEmitters(fx);
    return (gen << kSlotBits) | (slot + 1);
}

ParticleSystem::Effect* ParticleSystem::get(EffectHandle h)
{
    const u32 slot = (h & kSlotMask);
    if (slot == 0 || slot > m_effects.size()) return nullptr;
    Effect& fx = m_effects[slot - 1];
    return fx.used && (fx.generation & ((1u << (32 - kSlotBits)) - 1)) == (h >> kSlotBits) ? &fx : nullptr;
}

const ParticleSystem::Effect* ParticleSystem::get(EffectHandle h) const
{
    return const_cast<ParticleSystem*>(this)->get(h);
}

bool ParticleSystem::alive(EffectHandle h) const
{
    return get(h) != nullptr;
}

void ParticleSystem::setTransform(EffectHandle h, const glm::vec3& pos)
{
    if (Effect* fx = get(h)) fx->pos = pos;
}

void ParticleSystem::setTransform(EffectHandle h, const glm::vec3& pos, const glm::vec3& dir)
{
    if (Effect* fx = get(h))
    {
        fx->pos = pos;
        const float len = glm::length(dir);
        if (len > 1e-5f) fx->dir = dir / len;
    }
}

void ParticleSystem::stop(EffectHandle h)
{
    if (Effect* fx = get(h); fx && !fx->stopped)
    {
        fx->stopped = true;
        fx->stopTime = fx->time;
    }
}

void ParticleSystem::kill(EffectHandle h)
{
    Effect* fx = get(h);
    if (!fx) return;
    const u32 slot = (h & kSlotMask) - 1;
    for (size_t i = m_p.size(); i-- > 0;)
        if (m_p.effect[i] == slot) m_p.swapRemove(i);
    fx->used = false;
    fx->generation = (fx->generation + 1) & ((1u << (32 - kSlotBits)) - 1);
    if (fx->generation == 0) fx->generation = 1;
    m_free.push_back(slot);
}

void ParticleSystem::clear()
{
    m_p.clear();
    for (u32 i = 0; i < m_effects.size(); ++i)
    {
        Effect& fx = m_effects[i];
        if (!fx.used) continue;
        fx.used = false;
        fx.generation = (fx.generation + 1) & ((1u << (32 - kSlotBits)) - 1);
        if (fx.generation == 0) fx.generation = 1;
        m_free.push_back(i);
    }
}

u32 ParticleSystem::effectCount() const
{
    return static_cast<u32>(std::count_if(m_effects.begin(), m_effects.end(), [](const Effect& e)
    { return e.used; }));
}

u32 ParticleSystem::particlesOf(EffectHandle h) const
{
    const Effect* fx = get(h);
    return fx ? fx->live : 0;
}

bool ParticleSystem::finished(const Effect& fx) const
{
    // Done spawning: stopped, or every emitter has fired its burst and run its duration.
    bool spawning = false;
    if (!fx.stopped)
    {
        for (const auto& em : fx.emitters)
        {
            const EmitterDef& d = *em.def;
            const float t = fx.time - d.delay;
            if (d.burst.hi > 0.0f && !em.burstDone) spawning = true;
            if (d.rate > 0.0f && (d.duration <= 0.0f || t < d.duration)) spawning = true;
        }
    }
    if (spawning || fx.live > 0) return false;
    const float fade = fx.def->light ? fx.def->light->fadeOut : 0.0f;
    const float endedAt = fx.stopped ? fx.stopTime : fx.time;
    return fx.time - endedAt >= fade || !fx.def->light;
}

void ParticleSystem::spawn(Effect& fx, u32 slot, u16 emitterIndex, u32 count)
{
    Emitter& em = fx.emitters[emitterIndex];
    const EmitterDef& d = *em.def;
    glm::vec3 t1, t2;
    basis(fx.dir, t1, t2);
    const float shapeScale = d.scaleWithRadius ? fx.radius : 1.0f;
    const float radius = d.radius * shapeScale;
    for (u32 n = 0; n < count; ++n)
    {
        u32& s = fx.rng;
        glm::vec3 p{0.0f}, dir = fx.dir;
        switch (d.shape)
        {
            case Shape::Point: dir = inCone(fx.dir, t1, t2, d.angle, s); break;
            case Shape::Sphere:
            {
                const glm::vec3 nrm = unitVector(s);
                p = nrm * (radius * (d.surface ? 1.0f : std::cbrt(rnd(s))));
                dir = nrm;
                break;
            }
            case Shape::Box:
            {
                const glm::vec3 sz = d.size * shapeScale;
                glm::vec3 u{rnd(s) - 0.5f, rnd(s) - 0.5f, rnd(s) - 0.5f};
                if (d.surface)
                {
                    const int axis = static_cast<int>(rnd(s) * 3.0f) % 3;
                    u[axis] = u[axis] < 0.0f ? -0.5f : 0.5f;
                }
                p = u * sz;
                dir = inCone(fx.dir, t1, t2, d.angle, s);
                break;
            }
            case Shape::Ring:
            {
                const float th = glm::two_pi<float>() * rnd(s);
                const glm::vec3 nrm = t1 * std::cos(th) + t2 * std::sin(th);
                p = nrm * radius;
                dir = nrm;
                break;
            }
            case Shape::Cone:
            {
                dir = inCone(fx.dir, t1, t2, d.angle, s);
                if (radius > 0.0f)
                {
                    const float th = glm::two_pi<float>() * rnd(s);
                    p = (t1 * std::cos(th) + t2 * std::sin(th)) * (radius * std::sqrt(rnd(s)));
                }
                break;
            }
            case Shape::Disc:
            {
                const float th = glm::two_pi<float>() * rnd(s);
                const float r = radius * (d.surface ? 1.0f : std::sqrt(rnd(s)));
                p = (t1 * std::cos(th) + t2 * std::sin(th)) * r;
                dir = inCone(fx.dir, t1, t2, d.angle, s);
                break;
            }
        }
        // Spread births over the frame along the effect's path, so trails stay continuous.
        const float u = rnd(s);
        const glm::vec3 origin = d.local ? glm::vec3(0.0f) : glm::mix(fx.pos, fx.prevPos, u);
        const glm::vec3 vel = dir * d.speed.pick(rnd(s)) + d.velocity;
        const float life = d.life.pick(rnd(s));
        const float rot = glm::radians(d.rotation.pick(rnd(s)));
        const float spin = glm::radians(d.spin.pick(rnd(s)));
        const float scale = d.sizeScale.pick(rnd(s));
        m_p.push(origin + d.offset * shapeScale + p, vel, life, rot, spin, scale, slot, emitterIndex);
        ++em.live;
        ++fx.live;
    }
}

void ParticleSystem::update(float dt, const glm::vec3& camera)
{
    const auto start = Clock::now();
    dt = std::clamp(dt, 0.0f, 0.25f);
    m_clock += dt;
    m_stats.culled = 0;
    m_stats.starved = 0;

    // 1. Age and move particles (not those of culled effects).
    for (auto& fx : m_effects)
    {
        if (!fx.used) continue;
        fx.time += dt;
        const float cull = fx.def->cullDistance;
        const glm::vec3 d = fx.pos - camera;
        fx.culled = glm::dot(d, d) > cull * cull;
        if (fx.culled) ++m_stats.culled;
    }
    for (size_t i = m_p.size(); i-- > 0;)
    {
        Effect& fx = m_effects[m_p.effect[i]];
        if (fx.culled) continue;
        m_p.age[i] += dt;
        if (m_p.age[i] >= m_p.life[i])
        {
            --fx.emitters[m_p.emitter[i]].live;
            --fx.live;
            m_p.swapRemove(i);
            continue;
        }
        const EmitterDef& d = *fx.emitters[m_p.emitter[i]].def;
        glm::vec3& v = m_p.vel[i];
        v.y -= d.gravity * dt;
        if (d.drag > 0.0f) v *= std::exp(-d.drag * dt);
        m_p.pos[i] += v * dt;
        m_p.rot[i] += m_p.spin[i] * dt;
    }

    // 2. What each emitter wants to spawn this frame.
    struct Request
    {
        u32 slot;
        u16 emitter;
        u32 count;
        float dist2;
    };
    std::vector<Request> requests;
    u32 wanted = 0;
    for (u32 slot = 0; slot < m_effects.size(); ++slot)
    {
        Effect& fx = m_effects[slot];
        if (!fx.used || fx.stopped) continue;
        for (u16 ei = 0; ei < fx.emitters.size(); ++ei)
        {
            Emitter& em = fx.emitters[ei];
            const EmitterDef& d = *em.def;
            const float t = fx.time - d.delay;
            if (t < 0.0f) continue;
            u32 count = 0;
            if (!em.burstDone && d.burst.hi > 0.0f)
            {
                em.burstDone = true;
                if (!fx.culled) count += roundCount(d.burst.pick(rnd(fx.rng)) * m_spawnScale, fx.rng);
            }
            if (d.rate > 0.0f && (d.duration <= 0.0f || t - dt < d.duration))
            {
                const float active = std::min(dt, t) - (d.duration > 0.0f ? std::max(0.0f, t - d.duration) : 0.0f);
                em.accum += d.rate * m_spawnScale * std::max(0.0f, active);
                const float whole = std::floor(em.accum);
                em.accum -= whole;
                if (!fx.culled) count += static_cast<u32>(whole);
            }
            count = std::min(count, d.maxParticles > em.live ? d.maxParticles - em.live : 0u);
            if (count == 0) continue;
            const glm::vec3 dv = fx.pos - camera;
            requests.push_back({slot, ei, count, glm::dot(dv, dv)});
            wanted += count;
        }
    }

    // 3. Spawn, nearest first when the budget can't take everything.
    const u32 room = m_budget > m_p.size() ? m_budget - static_cast<u32>(m_p.size()) : 0u;
    if (wanted > room) std::sort(requests.begin(), requests.end(), [](const Request& a, const Request& b)
    { return a.dist2 < b.dist2; });
    u32 left = room;
    for (const auto& r : requests)
    {
        const u32 n = std::min(r.count, left);
        m_stats.starved += r.count - n;
        if (n > 0) spawn(m_effects[r.slot], r.slot, r.emitter, n);
        left -= n;
    }

    // 4. Retire finished effects.
    for (u32 slot = 0; slot < m_effects.size(); ++slot)
    {
        Effect& fx = m_effects[slot];
        if (!fx.used) continue;
        fx.prevPos = fx.pos;
        if (!fx.stopped)
        {
            // An effect that has fired everything counts as stopped (its light starts fading).
            bool spawning = false;
            for (const auto& em : fx.emitters)
            {
                const EmitterDef& d = *em.def;
                if ((d.burst.hi > 0.0f && !em.burstDone) || (d.rate > 0.0f && (d.duration <= 0.0f || fx.time - d.delay < d.duration)))
                    spawning = true;
            }
            if (!spawning)
            {
                fx.stopped = true;
                fx.stopTime = fx.time;
            }
        }
        if (finished(fx))
        {
            fx.used = false;
            fx.generation = (fx.generation + 1) & ((1u << (32 - kSlotBits)) - 1);
            if (fx.generation == 0) fx.generation = 1;
            m_free.push_back(slot);
        }
    }

    m_stats.particles = static_cast<u32>(m_p.size());
    m_stats.effects = effectCount();
    m_stats.updateMs = secondsSince(start) * 1000.0;
}

void ParticleSystem::build(ParticleDrawList& out, const glm::vec3& camera) const
{
    const auto start = Clock::now();
    out.clear();
    out.additive.reserve(m_p.size());
    std::vector<float> alphaDist;
    for (size_t i = 0; i < m_p.size(); ++i)
    {
        const Effect& fx = m_effects[m_p.effect[i]];
        if (fx.culled) continue;
        const Emitter& em = fx.emitters[m_p.emitter[i]];
        const EmitterDef& d = *em.def;
        const float t = std::clamp(m_p.age[i] / m_p.life[i], 0.0f, 1.0f);
        const float a = d.alpha.eval(t);
        const float size = d.sizeOverLife.eval(t) * m_p.scale[i];
        if (a <= 0.002f || size <= 0.0f) continue;
        const glm::vec3 pos = d.local ? fx.pos + m_p.pos[i] : m_p.pos[i];
        const glm::vec3 c = d.color.eval(t, fx.tint) * d.intensity;
        ParticleInstance inst{};
        inst.posSize[0] = pos.x;
        inst.posSize[1] = pos.y;
        inst.posSize[2] = pos.z;
        inst.posSize[3] = size;
        inst.color[0] = c.r;
        inst.color[1] = c.g;
        inst.color[2] = c.b;
        inst.color[3] = d.blend == Blend::Emit ? -a : a; // emit: drawn "over" like smoke, but unlit
        glm::vec4 uv = em.uv;
        if (d.frames > 1 && uv.z > 0.0f)
        {
            const u32 frame = d.fps > 0.0f ? static_cast<u32>(m_p.age[i] * d.fps) % d.frames : std::min(d.frames - 1, static_cast<u32>(t * static_cast<float>(d.frames)));
            const float w = (uv.z - uv.x) / static_cast<float>(d.frames);
            uv.x += w * static_cast<float>(frame);
            uv.z = uv.x + w;
        }
        inst.uv[0] = uv.x;
        inst.uv[1] = uv.y;
        inst.uv[2] = uv.z;
        inst.uv[3] = uv.w;
        inst.axisRot[3] = m_p.rot[i];
        if (d.align == Align::Velocity)
        {
            const glm::vec3& v = m_p.vel[i];
            const float speed = glm::length(v);
            if (speed > 1e-3f)
            {
                const glm::vec3 axis = v / speed * (size + d.stretch * speed);
                inst.axisRot[0] = axis.x;
                inst.axisRot[1] = axis.y;
                inst.axisRot[2] = axis.z;
            }
        }
        if (d.blend == Blend::Add) out.additive.push_back(inst);
        else
        {
            out.alpha.push_back(inst);
            const glm::vec3 dv = pos - camera;
            alphaDist.push_back(glm::dot(dv, dv));
        }
    }
    if (out.alpha.size() > 1)
    {
        std::vector<u32> order(out.alpha.size());
        std::iota(order.begin(), order.end(), 0u);
        std::sort(order.begin(), order.end(), [&](u32 x, u32 y)
        { return alphaDist[x] > alphaDist[y]; });
        std::vector<ParticleInstance> sorted;
        sorted.reserve(order.size());
        for (u32 k : order) sorted.push_back(out.alpha[k]);
        out.alpha.swap(sorted);
    }
    m_stats.buildMs = secondsSince(start) * 1000.0;
}

void ParticleSystem::lights(std::vector<EffectLight>& out, const glm::vec3& camera) const
{
    (void)camera;
    for (u32 slot = 0; slot < m_effects.size(); ++slot)
    {
        const Effect& fx = m_effects[slot];
        if (!fx.used || fx.culled || !fx.def->light) continue;
        const LightDef& l = *fx.def->light;
        float k = l.fadeIn > 0.0f ? std::min(1.0f, fx.time / l.fadeIn) : 1.0f;
        if (fx.stopped) k *= l.fadeOut > 0.0f ? std::max(0.0f, 1.0f - (fx.time - fx.stopTime) / l.fadeOut) : 0.0f;
        if (l.flicker > 0.0f)
        {
            const float ph = static_cast<float>(slot) * 1.7f;
            const float n = 0.5f + 0.25f * std::sin(fx.time * 13.0f + ph) + 0.25f * std::sin(fx.time * 23.7f + ph * 2.3f);
            k *= 1.0f - l.flicker * n;
        }
        if (k <= 0.001f) continue;
        out.push_back({fx.pos + l.offset, l.tint ? fx.tint : l.color, l.radius, l.intensity * k});
    }
}

} // namespace bq::vfx
