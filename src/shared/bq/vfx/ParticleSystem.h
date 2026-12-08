#pragma once
// CPU particle simulation (headless: the client draws its output, the tests check it).
//
//   ParticleSystem ps;
//   ps.setDefs(defs);
//   EffectHandle h = ps.play("status.burning", {.pos = feet, .tint = colour});
//   ps.setTransform(h, newFeet);          // looping / attached effects follow their owner
//   ps.stop(h);                           // stop spawning; live particles finish
//   ps.update(dt, cameraPos);
//   ps.build(drawList, cameraPos);        // instances for the renderer
//
// One global particle budget; when it's full the farthest emitters stop spawning first.
// Effects farther than their cull distance don't spawn or move (their clock keeps running).
// See docs/VFX.md.
#include "bq/vfx/VfxDefs.h"

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace bq::vfx
{

using EffectHandle = u32; // 0 = none

inline constexpr u32 kMaxParticles = 16384;

struct SpawnParams
{
    glm::vec3 pos{0.0f};
    glm::vec3 dir{0.0f, 1.0f, 0.0f};
    glm::vec3 tint{1.0f}; // linear RGB, for "tint" colour keys and lights
    float radius = 1.0f;  // emitters with scale_with_radius scale their shape by this
    u32 seed = 0;         // 0 = next from the system's counter
};

// One particle quad for the GPU (shaders/particle.*.hlsl). 64 bytes.
struct ParticleInstance
{
    float posSize[4];  // centre, size (m)
    float color[4];    // linear RGB x intensity, alpha (negative: unlit, the "emit" blend)
    float uv[4];       // atlas rect (u0, v0, u1, v1); u1 == 0: procedural soft dot
    float axisRot[4];  // velocity align: world axis x length (m) in xyz; rotation (radians) in w
};

struct ParticleDrawList
{
    std::vector<ParticleInstance> additive; // any order
    std::vector<ParticleInstance> alpha;    // far to near ("alpha" lit and "emit" unlit, together)
    void clear()
    {
        additive.clear();
        alpha.clear();
    }
    size_t size() const { return additive.size() + alpha.size(); }
};

struct EffectLight
{
    glm::vec3 pos{0.0f};
    glm::vec3 color{1.0f};
    float radius = 1.0f;
    float intensity = 1.0f;
};

struct ParticleStats
{
    u32 particles = 0;
    u32 effects = 0;
    u32 culled = 0;  // effects past their cull distance
    u32 starved = 0; // spawns refused by the budget last update
    double updateMs = 0.0, buildMs = 0.0;
};

class ParticleSystem
{
public:
    ParticleSystem();
    ~ParticleSystem();
    ParticleSystem(const ParticleSystem&) = delete;
    ParticleSystem& operator=(const ParticleSystem&) = delete;

    // Replaces the definitions (hot reload). Live effects are looked up again by name and restart
    // their emitters; effects whose name is gone end. Particles are cleared.
    void setDefs(std::shared_ptr<const VfxDefs> defs);
    const VfxDefs* defs() const { return m_defs.get(); }
    // Atlas rects by sprite name (u0, v0, u1, v1). Unknown sprites draw the soft dot.
    void setSprites(std::unordered_map<std::string, glm::vec4> rects);
    // Budget (<= kMaxParticles) and a multiplier on spawn counts, for the quality setting.
    // budget 0 = particles off: play() returns 0.
    void setQuality(u32 budget, float spawnScale);
    u32 budget() const { return m_budget; }

    EffectHandle play(std::string_view name, const SpawnParams& p);
    EffectHandle play(const EffectDef& def, const SpawnParams& p);
    bool alive(EffectHandle h) const;
    void setTransform(EffectHandle h, const glm::vec3& pos);
    void setTransform(EffectHandle h, const glm::vec3& pos, const glm::vec3& dir);
    void stop(EffectHandle h); // no more spawning; ends when the last particle dies
    void kill(EffectHandle h); // gone now, particles too
    void clear();

    void update(float dt, const glm::vec3& camera);
    void build(ParticleDrawList& out, const glm::vec3& camera) const;
    void lights(std::vector<EffectLight>& out, const glm::vec3& camera) const;

    const ParticleStats& stats() const { return m_stats; }
    u32 particleCount() const { return static_cast<u32>(m_p.size()); }
    u32 effectCount() const;
    // Live particles of one effect (tests).
    u32 particlesOf(EffectHandle h) const;

private:
    struct Emitter
    {
        const EmitterDef* def = nullptr;
        float accum = 0.0f;  // fractional spawns carried over
        bool burstDone = false;
        u32 live = 0;
        glm::vec4 uv{0.0f}; // sprite rect
    };
    struct Effect
    {
        const EffectDef* def = nullptr;
        std::string name;
        u32 generation = 1;
        bool used = false;
        bool stopped = false;
        bool culled = false;
        float time = 0.0f;
        float stopTime = 0.0f;
        glm::vec3 pos{0.0f}, prevPos{0.0f}, dir{0.0f, 1.0f, 0.0f}, tint{1.0f};
        float radius = 1.0f;
        u32 rng = 1;
        u32 live = 0;
        std::vector<Emitter> emitters;
    };
    struct Particles
    {
        std::vector<glm::vec3> pos, vel;
        std::vector<float> age, life, rot, spin, scale;
        std::vector<u32> effect;  // slot index
        std::vector<u16> emitter; // index in the effect
        size_t size() const { return age.size(); }
        void push(const glm::vec3& p, const glm::vec3& v, float life, float rot, float spin, float scale, u32 fx, u16 em);
        void swapRemove(size_t i);
        void clear();
    };
    Effect* get(EffectHandle h);
    const Effect* get(EffectHandle h) const;
    bool finished(const Effect& e) const;
    void spawn(Effect& fx, u32 slot, u16 emitterIndex, u32 count);
    void restartEmitters(Effect& fx);

    std::shared_ptr<const VfxDefs> m_defs;
    std::vector<Effect> m_effects;
    std::vector<u32> m_free;
    Particles m_p;
    std::unordered_map<std::string, glm::vec4> m_sprites;
    u32 m_budget = kMaxParticles;
    float m_spawnScale = 1.0f;
    u32 m_seed = 0x9E3779B9u;
    float m_clock = 0.0f;
    mutable ParticleStats m_stats; // build() records its time
};

} // namespace bq::vfx
