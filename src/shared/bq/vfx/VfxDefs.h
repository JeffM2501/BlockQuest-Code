#pragma once
// Particle effect definitions (client presentation only: outside the content hash, like audio):
//
//   assets:/vfx/*.json                   effects: a name the game plays ("ability.meteor.area",
//                                        "status.burning", "block.campfire") -> emitters
//   assets:/textures/particles/*.png     the sprites emitters draw (packed into one atlas)
//
// Names follow the sound events (docs/AUDIO.md) so one moment can have both. See docs/VFX.md.
#include "bq/core/Types.h"
#include "bq/vfs/Vfs.h"

#include <glm/vec3.hpp>

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bq::vfx
{

// A number or a [min, max] pair; pick(u) with u in [0, 1].
struct Range
{
    float lo = 0.0f, hi = 0.0f;
    float pick(float u) const { return lo + (hi - lo) * u; }
};

// Value over a particle's life: keys (t in [0, 1], value), linear between them.
struct Curve
{
    std::vector<std::pair<float, float>> keys{{0.0f, 1.0f}};
    float eval(float t) const;
};

// Colour over life (linear RGB). A key can be "tint": the colour the effect was played with
// (an ability's or status's colour).
struct Gradient
{
    struct Key
    {
        float t = 0.0f;
        glm::vec3 color{1.0f};
        bool tint = false;
    };
    std::vector<Key> keys{{0.0f, glm::vec3(1.0f), false}};
    glm::vec3 eval(float t, const glm::vec3& tint) const;
    bool usesTint() const;
};

enum class Shape : u8 { Point, Sphere, Box, Ring, Cone, Disc };
enum class Blend : u8 { Add, Alpha, Emit };
enum class Align : u8 { Camera, Velocity };

struct EmitterDef
{
    std::string name;
    // Spawning. A burst-only emitter fires once; a rate emitter runs for `duration` seconds
    // (0 = until the effect is stopped).
    float rate = 0.0f;
    Range burst{0.0f, 0.0f};
    float duration = 0.0f;
    float delay = 0.0f;
    // Where particles start and which way they go. `dir` is the direction the effect was played
    // with (up by default). Point / box / disc / cone: within `angle` degrees of dir; sphere:
    // outward; ring: outward in the plane across dir.
    Shape shape = Shape::Point;
    float radius = 0.0f;
    glm::vec3 size{0.0f}; // box
    float angle = 180.0f;
    bool surface = false;         // sphere / disc / box: from the surface, not the volume
    bool scaleWithRadius = false; // shape and offset (not particles) scaled by the played radius
    glm::vec3 offset{0.0f};
    // Motion.
    Range life{1.0f, 1.0f};
    Range speed{0.0f, 0.0f};
    glm::vec3 velocity{0.0f}; // added to every particle
    float gravity = 0.0f;     // m/s^2 down (negative rises)
    float drag = 0.0f;        // 1/s
    Range rotation{0.0f, 0.0f}; // degrees at birth
    Range spin{0.0f, 0.0f};     // degrees per second
    // Look.
    Curve sizeOverLife{};     // metres over life
    Range sizeScale{1.0f, 1.0f}; // per-particle multiplier
    Gradient color;
    Curve alpha{};
    float intensity = 1.0f; // HDR multiplier (add blend: > 1 glows)
    std::string sprite;     // file name under textures/particles, no extension ("" = soft dot)
    u32 frames = 1;         // flipbook: frames side by side in the sprite
    float fps = 0.0f;       // 0 = the frames play once over the particle's life
    Blend blend = Blend::Add;
    Align align = Align::Camera;
    float stretch = 0.0f; // velocity align: extra length per m/s
    bool local = false;   // particles move with the effect (auras) instead of staying put
    u32 maxParticles = 256;
};

struct LightDef
{
    glm::vec3 color{1.0f};
    bool tint = false;
    float radius = 6.0f;
    float intensity = 1.0f;
    float flicker = 0.0f;
    float fadeIn = 0.0f, fadeOut = 0.3f;
    glm::vec3 offset{0.0f};
};

struct EffectDef
{
    std::string id;
    std::vector<EmitterDef> emitters;
    std::optional<LightDef> light;
    float cullDistance = 60.0f;
    // Derived: true when some emitter runs until stopped; else the effect ends by itself.
    bool looping = false;
};

struct VfxDefs
{
    std::map<std::string, EffectDef, std::less<>> effects;
    const EffectDef* effect(std::string_view id) const;
    // `id`, else `fallback` (may be empty), else nullptr.
    const EffectDef* find(std::string_view id, std::string_view fallback = {}) const;
    // Every sprite name an emitter uses.
    std::vector<std::string> spriteNames() const;
};

// "ability.<id>.<phase>" with "ability.default.<phase>" as the fallback, and the same for statuses
// ("status.<id>", "status.default.harmful" / "status.default.helpful").
const EffectDef* abilityEffect(const VfxDefs& defs, std::string_view abilityId, std::string_view phase);
const EffectDef* statusEffect(const VfxDefs& defs, std::string_view statusId, bool harmful);

// "#RRGGBB" -> linear RGB; 0xRRGGBBAA -> linear RGB.
glm::vec3 linearFromSrgb(u32 rgba);

// Parse one file into `out`. Errors name the file, the effect and the emitter.
bool parseVfxDefs(std::string_view json, std::string_view file, VfxDefs& out, std::vector<std::string>& errors);
// Every assets:/vfx/*.json. Bad effects are reported in `errors` and skipped; the rest still load.
VfxDefs loadVfxDefs(const vfs::Vfs& vfs, std::vector<std::string>& errors);
// Sprites the effects name that have no assets:/textures/particles/<name>.png.
std::vector<std::string> checkVfxSprites(const vfs::Vfs& vfs, const VfxDefs& defs);

inline constexpr std::string_view kParticleTextureDir = "assets:/textures/particles";

} // namespace bq::vfx
