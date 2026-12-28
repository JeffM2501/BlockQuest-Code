#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/CommandLine.h"
#include "bq/game/GameContent.h"
#include "bq/vfs/AssetSystem.h"
#include "bq/vfx/ParticleAtlas.h"
#include "bq/vfx/ParticleSystem.h"

#include <glm/geometric.hpp>

#include <cmath>
#include <memory>

using namespace bq;
using namespace bq::vfx;

namespace
{

std::shared_ptr<VfxDefs> parse(std::string_view json)
{
    auto defs = std::make_shared<VfxDefs>();
    std::vector<std::string> errors;
    const bool ok = parseVfxDefs(json, "test.json", *defs, errors);
    for (const auto& e : errors) INFO(e);
    REQUIRE(ok);
    return defs;
}

std::vector<std::string> parseErrors(std::string_view json)
{
    VfxDefs defs;
    std::vector<std::string> errors;
    parseVfxDefs(json, "bad.json", defs, errors);
    return errors;
}

void run(ParticleSystem& ps, float seconds, float dt = 1.0f / 60.0f, glm::vec3 camera = glm::vec3(0.0f))
{
    for (float t = 0.0f; t < seconds - 1e-4f; t += dt) ps.update(dt, camera);
}

constexpr std::string_view kBasic = R"({
  "effects": {
    "burst10": { "emitters": [ { "burst": 10, "life": 1.0, "speed": 2, "blend": "alpha" } ] },
    "rate20": { "emitters": [ { "rate": 20, "life": 0.5 } ] },
    "timed": { "emitters": [ { "rate": 10, "duration": 1.0, "life": 0.2 } ] },
    "fall": { "emitters": [ { "burst": 1, "life": 5, "gravity": 10, "angle": 0 } ] },
    "drag": { "emitters": [ { "burst": 1, "life": 5, "speed": 10, "drag": 2, "angle": 0 } ] },
    "aura": { "emitters": [ { "burst": 1, "life": 5, "local": true } ] },
    "trail": { "emitters": [ { "burst": 1, "life": 5 } ] },
    "tinted": { "emitters": [ { "burst": 1, "life": 1, "color": "tint", "intensity": 2 } ] },
    "lit": { "light": { "color": "tint", "radius": 5, "intensity": 2, "fade_out": 0.5 },
             "emitters": [ { "burst": 1, "life": 0.1 } ] },
    "far": { "cull_distance": 10, "emitters": [ { "rate": 50, "life": 1 } ] },
    "ability.default.impact": { "emitters": [ { "burst": 1 } ] },
    "ability.arcane_bolt.impact": { "emitters": [ { "burst": 2 } ] },
    "status.default.harmful": { "emitters": [ { "rate": 1 } ] },
    "status.default.helpful": { "emitters": [ { "rate": 2 } ] }
  }
})";

} // namespace

TEST_CASE("VFX definitions parse curves, gradients and shapes")
{
    auto defs = parse(R"({ "effects": { "fire": {
        "light": { "color": "#FF8040", "radius": 8, "flicker": 0.4 },
        "emitters": [
          { "name": "flames", "rate": 30, "shape": "disc", "radius": 0.2, "life": [0.4, 0.8], "speed": [1, 2],
            "size": [[0, 0.1], [0.5, 0.4], [1, 0]], "color": [[0, "#FFFFFF"], [0.5, "tint"], [1, [0.1, 0.0, 0.0]]],
            "alpha": [[0, 0], [0.2, 1], [1, 0]], "intensity": 3, "sprite": "flame", "frames": 4, "blend": "add" },
          { "name": "smoke", "rate": 5, "duration": 2, "delay": 0.5, "blend": "alpha", "align": "velocity", "stretch": 0.1 }
        ] } } })");
    const EffectDef* fire = defs->effect("fire");
    REQUIRE(fire);
    CHECK(fire->looping); // the flames have a rate and no duration
    REQUIRE(fire->emitters.size() == 2);
    const EmitterDef& f = fire->emitters[0];
    CHECK(f.shape == Shape::Disc);
    CHECK(f.life.lo == doctest::Approx(0.4f));
    CHECK(f.life.hi == doctest::Approx(0.8f));
    CHECK(f.sizeOverLife.eval(0.0f) == doctest::Approx(0.1f));
    CHECK(f.sizeOverLife.eval(0.25f) == doctest::Approx(0.25f));
    CHECK(f.sizeOverLife.eval(1.0f) == doctest::Approx(0.0f));
    CHECK(f.alpha.eval(0.1f) == doctest::Approx(0.5f));
    CHECK(f.color.usesTint());
    const glm::vec3 tint{0.0f, 1.0f, 0.0f};
    CHECK(f.color.eval(0.5f, tint).g == doctest::Approx(1.0f));
    CHECK(f.color.eval(0.0f, tint).r == doctest::Approx(1.0f));
    CHECK(f.color.eval(1.0f, tint).r == doctest::Approx(0.1f));
    CHECK(f.frames == 4);
    CHECK(fire->emitters[1].blend == Blend::Alpha);
    CHECK(fire->emitters[1].align == Align::Velocity);
    REQUIRE(fire->light);
    CHECK(fire->light->radius == doctest::Approx(8.0f));
    // sRGB hex is converted to linear light.
    CHECK(fire->light->color.r == doctest::Approx(1.0f));
    CHECK(fire->light->color.g == doctest::Approx(linearFromSrgb(0x808080FF).r).epsilon(0.01));
    CHECK(defs->spriteNames() == std::vector<std::string>{"flame"});
}

TEST_CASE("VFX definitions report errors with the file, effect and emitter")
{
    const auto has = [](const std::vector<std::string>& errs, std::string_view text)
    {
        for (const auto& e : errs)
            if (e.find(text) != std::string::npos) return true;
        return false;
    };
    CHECK(has(parseErrors("[]"), "bad.json: expected"));
    CHECK(has(parseErrors(R"({"effects":{"a":{}}})"), "effect 'a': needs \"emitters\""));
    CHECK(has(parseErrors(R"({"effects":{"a":{"emitters":[{"life":1}]}}})"), "emitter #1: needs \"rate\" or \"burst\""));
    CHECK(has(parseErrors(R"({"effects":{"a":{"emitters":[{"name":"x","burst":1,"shape":"blob"}]}}})"), "emitter 'x': unknown shape 'blob'"));
    CHECK(has(parseErrors(R"({"effects":{"a":{"emitters":[{"burst":1,"colour":"#FFF"}]}}})"), "unknown key 'colour'"));
    CHECK(has(parseErrors(R"({"effects":{"a":{"emitters":[{"burst":1,"alpha":[[0.5,1],[0.2,0]]}]}}})"), "must increase"));
    CHECK(has(parseErrors(R"({"effects":{"a":{"emitters":[{"burst":1,"alpha":2}]}}})"), "'alpha' values must be 0 to 1"));
    CHECK(has(parseErrors(R"({"effects":{"a":{"emitters":[{"burst":1,"sprite":"x/y.png"}]}}})"), "without folder"));
    CHECK(has(parseErrors(R"({"effects":{"a":{"light":{"radius":1,"hue":3},"emitters":[{"burst":1}]}}})"), "light: unknown key 'hue'"));
    CHECK(has(parseErrors(R"({"effects":{"a":{"emitters":[{"burst":1,"color":"red"}]}}})"), "'color'"));
    // A bad effect doesn't stop the good ones in the same file.
    VfxDefs defs;
    std::vector<std::string> errors;
    parseVfxDefs(R"({"effects":{"bad":{"emitters":[]},"good":{"emitters":[{"burst":1}]}}})", "f.json", defs, errors);
    CHECK(errors.size() == 1);
    CHECK(defs.effect("good"));
    CHECK_FALSE(defs.effect("bad"));
}

TEST_CASE("Particles: bursts, rates, durations and lifetimes")
{
    ParticleSystem ps;
    ps.setDefs(parse(kBasic));

    const EffectHandle b = ps.play("burst10", {});
    REQUIRE(b);
    ps.update(1.0f / 60.0f, {});
    CHECK(ps.particlesOf(b) == 10);
    run(ps, 1.1f);
    CHECK_FALSE(ps.alive(b)); // every particle lived its second and the effect ended by itself

    const EffectHandle r = ps.play("rate20", {});
    run(ps, 2.0f);
    // 20 per second, each living 0.5 s: about 10 alive at a time.
    CHECK(ps.particlesOf(r) >= 9);
    CHECK(ps.particlesOf(r) <= 11);
    ps.stop(r);
    CHECK(ps.alive(r)); // stopping lets the live particles finish
    run(ps, 0.6f);
    CHECK_FALSE(ps.alive(r));

    const EffectHandle t = ps.play("timed", {});
    u32 peak = 0;
    for (int i = 0; i < 120; ++i)
    {
        ps.update(1.0f / 60.0f, {});
        peak = std::max(peak, ps.particlesOf(t));
    }
    CHECK(peak >= 1);
    CHECK_FALSE(ps.alive(t)); // ran one second, then its particles died
    CHECK(ps.particleCount() == 0);
}

TEST_CASE("Particles: gravity, drag, local and world attachment")
{
    ParticleSystem ps;
    ps.setDefs(parse(kBasic));
    ParticleDrawList dl;

    const EffectHandle f = ps.play("fall", {.pos = {0.0f, 10.0f, 0.0f}});
    run(ps, 1.0f);
    ps.build(dl, {});
    REQUIRE(dl.size() == 1);
    // About 1/2 g t^2 = 5 m down after a second (semi-implicit Euler is a little ahead).
    CHECK(dl.additive[0].posSize[1] == doctest::Approx(5.0f).epsilon(0.05));
    ps.kill(f);

    const EffectHandle d = ps.play("drag", {.dir = {1.0f, 0.0f, 0.0f}});
    run(ps, 3.0f);
    ps.build(dl, {});
    REQUIRE(dl.size() == 1);
    // Speed 10 with drag 2 coasts to 10 / 2 = 5 m.
    CHECK(dl.additive[0].posSize[0] == doctest::Approx(5.0f).epsilon(0.03));
    ps.kill(d);

    const EffectHandle a = ps.play("aura", {});
    const EffectHandle w = ps.play("trail", {});
    ps.update(0.016f, {});
    ps.setTransform(a, {3.0f, 0.0f, 0.0f});
    ps.setTransform(w, {3.0f, 0.0f, 0.0f});
    ps.update(0.016f, {});
    ps.build(dl, {});
    REQUIRE(dl.size() == 2);
    float xs[2] = {dl.additive[0].posSize[0], dl.additive[1].posSize[0]};
    std::sort(xs, xs + 2);
    CHECK(xs[0] == doctest::Approx(0.0f)); // world: stays where it was born
    CHECK(xs[1] == doctest::Approx(3.0f)); // local: moved with the effect
}

TEST_CASE("Particles: deterministic with a seed")
{
    const auto positions = [](u32 seed)
    {
        ParticleSystem ps;
        ps.setDefs(parse(kBasic));
        ps.play("burst10", {.seed = seed});
        run(ps, 0.5f);
        ParticleDrawList dl;
        ps.build(dl, glm::vec3(100.0f));
        std::vector<float> out;
        for (const auto& p : dl.alpha) out.push_back(p.posSize[0] + p.posSize[1] * 3.0f + p.posSize[2] * 7.0f);
        std::sort(out.begin(), out.end());
        return out;
    };
    CHECK(positions(42) == positions(42));
    CHECK(positions(42) != positions(43));
}

TEST_CASE("Particles: budget, nearest first, culling and quality")
{
    auto defs = parse(R"({ "effects": { "many": { "cull_distance": 500, "emitters": [ { "burst": 300, "life": 5, "max_particles": 4000 } ] },
                                         "far":  { "cull_distance": 10, "emitters": [ { "rate": 50, "life": 1 } ] } } })");
    ParticleSystem ps;
    ps.setDefs(defs);
    ps.setQuality(500, 1.0f);
    const EffectHandle nearFx = ps.play("many", {.pos = {5.0f, 0.0f, 0.0f}});
    const EffectHandle farFx = ps.play("many", {.pos = {200.0f, 0.0f, 0.0f}});
    ps.update(0.016f, {});
    CHECK(ps.particleCount() == 500); // the budget holds
    CHECK(ps.particlesOf(nearFx) == 300); // the nearer effect got everything it asked for
    CHECK(ps.particlesOf(farFx) == 200);
    CHECK(ps.stats().starved == 100);
    ps.clear();

    // Past its cull distance an effect doesn't spawn; back in range it does.
    ps.setQuality(kMaxParticles, 1.0f);
    const EffectHandle c = ps.play("far", {.pos = {50.0f, 0.0f, 0.0f}});
    run(ps, 0.5f);
    CHECK(ps.particlesOf(c) == 0);
    CHECK(ps.stats().culled == 1);
    run(ps, 0.5f, 1.0f / 60.0f, {48.0f, 0.0f, 0.0f});
    CHECK(ps.particlesOf(c) > 10);
    ps.clear();

    // Half the spawns on a lower quality; off plays nothing.
    ps.setQuality(kMaxParticles, 0.5f);
    const EffectHandle h = ps.play("many", {});
    ps.update(0.016f, {});
    CHECK(ps.particlesOf(h) == 150);
    ps.setQuality(0, 1.0f);
    CHECK(ps.particleCount() == 0);
    CHECK(ps.play("many", {}) == 0);
}

TEST_CASE("Particles: draw output is tinted, alpha sorted far to near, sprites and lights")
{
    ParticleSystem ps;
    ps.setDefs(parse(kBasic));
    ps.setSprites({{"flame", glm::vec4(0.5f, 0.0f, 1.0f, 0.5f)}});
    ps.play("tinted", {.tint = {0.0f, 0.5f, 1.0f}});
    ps.update(0.016f, {});
    ParticleDrawList dl;
    ps.build(dl, {});
    REQUIRE(dl.additive.size() == 1);
    CHECK(dl.additive[0].color[0] == doctest::Approx(0.0f));
    CHECK(dl.additive[0].color[1] == doctest::Approx(1.0f)); // 0.5 x intensity 2
    CHECK(dl.additive[0].color[2] == doctest::Approx(2.0f));
    CHECK(dl.additive[0].uv[2] == 0.0f); // no sprite: the soft dot
    ps.clear();

    for (int i = 0; i < 5; ++i) ps.play("burst10", {.pos = {static_cast<float>(i) * 10.0f, 0.0f, 0.0f}});
    ps.update(0.016f, {});
    ps.build(dl, {});
    REQUIRE(dl.alpha.size() == 50);
    for (size_t i = 1; i < dl.alpha.size(); ++i)
    {
        const glm::vec3 a{dl.alpha[i - 1].posSize[0], dl.alpha[i - 1].posSize[1], dl.alpha[i - 1].posSize[2]};
        const glm::vec3 b{dl.alpha[i].posSize[0], dl.alpha[i].posSize[1], dl.alpha[i].posSize[2]};
        CHECK(glm::length(a) >= glm::length(b) - 1e-4f);
    }
    ps.clear();

    // A light follows the effect, takes its tint and fades out after the particles stop.
    const EffectHandle l = ps.play("lit", {.pos = {1.0f, 2.0f, 3.0f}, .tint = {1.0f, 0.0f, 0.0f}});
    ps.update(0.016f, {});
    std::vector<EffectLight> lights;
    ps.lights(lights, {});
    REQUIRE(lights.size() == 1);
    CHECK(lights[0].color.r == doctest::Approx(1.0f));
    CHECK(lights[0].pos.y == doctest::Approx(2.0f));
    run(ps, 0.3f);
    lights.clear();
    ps.lights(lights, {});
    REQUIRE(lights.size() == 1);
    CHECK(lights[0].intensity < 2.0f);
    run(ps, 0.5f);
    CHECK_FALSE(ps.alive(l));
}

TEST_CASE("Particles: emit blend goes in the alpha list with a negative alpha")
{
    ParticleSystem ps;
    ps.setDefs(parse(R"({ "effects": { "fire": { "emitters": [
        { "burst": 3, "life": 1, "blend": "emit", "alpha": 0.5 },
        { "burst": 2, "life": 1, "blend": "add" } ] } } })"));
    ps.play("fire", {});
    ps.update(0.016f, {});
    ParticleDrawList dl;
    ps.build(dl, {});
    REQUIRE(dl.alpha.size() == 3);
    CHECK(dl.additive.size() == 2);
    for (const ParticleInstance& p : dl.alpha) CHECK(p.color[3] == doctest::Approx(-0.5f));
    for (const ParticleInstance& p : dl.additive) CHECK(p.color[3] > 0.0f);
}

TEST_CASE("Particle atlas: shelf packing, padding and limits")
{
    auto sprite = [](std::string name, i32 w, i32 h, u8 value)
    {
        SpriteImage s{std::move(name), w, h, std::vector<u8>(static_cast<size_t>(w * h * 4), value)};
        return s;
    };
    std::string error;
    auto atlas = packParticleAtlas({sprite("a", 32, 32, 200), sprite("b", 64, 16, 100), sprite("c", 8, 8, 50)}, 512, &error);
    INFO(error);
    REQUIRE(atlas);
    CHECK(atlas->size >= 64);
    CHECK(atlas->rgba.size() == static_cast<size_t>(atlas->size * atlas->size * 4));
    REQUIRE(atlas->rects.size() == 3);
    // Rects don't overlap and keep the sprites' sizes.
    std::vector<glm::vec4> r;
    for (const auto& [name, rect] : atlas->rects) r.push_back(rect * static_cast<float>(atlas->size));
    for (size_t i = 0; i < r.size(); ++i)
        for (size_t j = i + 1; j < r.size(); ++j)
            CHECK((r[i].z <= r[j].x || r[j].z <= r[i].x || r[i].w <= r[j].y || r[j].w <= r[i].y));
    const glm::vec4 a = atlas->rects.at("a") * static_cast<float>(atlas->size);
    CHECK(a.z - a.x == doctest::Approx(32.0f));
    CHECK(a.w - a.y == doctest::Approx(32.0f));
    // The padding repeats the edge pixels: just outside the sprite is the sprite's value.
    const i32 x = static_cast<i32>(a.x) - 1, y = static_cast<i32>(a.y) - 1;
    REQUIRE(x >= 0);
    REQUIRE(y >= 0);
    CHECK(atlas->rgba[static_cast<size_t>((y * atlas->size + x) * 4)] == 200);

    // Too big for the limit: an error, not a crash.
    CHECK_FALSE(packParticleAtlas({sprite("big", 256, 256, 1), sprite("big2", 256, 256, 1)}, 256, &error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("Particles: handles, fallbacks and hot reload")
{
    auto defs = parse(kBasic);
    CHECK(abilityEffect(*defs, "arcane_bolt", "impact")->id == "ability.arcane_bolt.impact");
    CHECK(abilityEffect(*defs, "cleave", "impact")->id == "ability.default.impact");
    CHECK(abilityEffect(*defs, "cleave", "cast") == nullptr);
    CHECK(statusEffect(*defs, "burning", true)->id == "status.default.harmful");
    CHECK(statusEffect(*defs, "renewing", false)->id == "status.default.helpful");

    ParticleSystem ps;
    ps.setDefs(defs);
    CHECK(ps.play("no.such.effect", {}) == 0); // unknown names are ignored
    const EffectHandle r = ps.play("rate20", {});
    const EffectHandle gone = ps.play("aura", {});
    run(ps, 0.2f);
    ps.kill(gone);
    CHECK_FALSE(ps.alive(gone));
    // The slot is reused, but the old handle stays dead.
    const EffectHandle again = ps.play("aura", {});
    CHECK(again != gone);
    CHECK_FALSE(ps.alive(gone));
    CHECK(ps.alive(again));

    // Reload without "aura": the looping effect keeps going, the missing one ends.
    auto next = parse(R"({ "effects": { "rate20": { "emitters": [ { "rate": 40, "life": 0.5 } ] } } })");
    ps.setDefs(next);
    CHECK(ps.alive(r));
    CHECK_FALSE(ps.alive(again));
    run(ps, 1.0f);
    CHECK(ps.particlesOf(r) >= 18);
}

TEST_CASE("Particles: 16k particles update and build inside the frame budget")
{
    auto defs = parse(R"({ "effects": { "storm": { "cull_distance": 500, "emitters": [
        { "rate": 4000, "life": 4, "speed": [1, 3], "gravity": 2, "drag": 0.5, "shape": "sphere", "radius": 2,
          "size": [[0, 0.1], [1, 0.3]], "alpha": [[0, 1], [1, 0]], "max_particles": 8192 },
        { "rate": 4000, "life": 4, "speed": 1, "blend": "alpha", "max_particles": 8192 } ] } } })");
    ParticleSystem ps;
    ps.setDefs(defs);
    ps.play("storm", {});
    run(ps, 5.0f, 1.0f / 30.0f);
    CHECK(ps.particleCount() == kMaxParticles);
    std::vector<double> ms;
    ParticleDrawList dl;
    for (int i = 0; i < 30; ++i)
    {
        const auto t0 = Clock::now();
        ps.update(1.0f / 60.0f, {});
        ps.build(dl, {});
        ms.push_back(secondsSince(t0) * 1000.0);
    }
    // The usual cost: the slowest of them says how busy the computer is, with other tests running.
    std::sort(ms.begin(), ms.end());
    const double usual = ms[ms.size() / 2];
    MESSAGE("16k particles: update + build " << usual << " ms, at worst " << ms.back());
#if !defined(BQ_DEBUG)
    CHECK(usual < 4.0);
#endif
}

TEST_CASE("The shipped effects load, every sprite exists, and every ability and status has an effect")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::vector<std::string> errors;
    const VfxDefs defs = loadVfxDefs(assets.vfs, errors);
    for (const auto& e : errors) FAIL_CHECK(e);
    CHECK(defs.effects.size() > 20);
    for (const auto& s : checkVfxSprites(assets.vfs, defs)) FAIL_CHECK("missing sprite " << s);
    for (const char* phase : {"cast", "release", "projectile", "impact", "area"})
        CHECK_MESSAGE(defs.effect(std::string("ability.default.") + phase), phase);
    CHECK(defs.effect("status.default.harmful"));
    CHECK(defs.effect("status.default.helpful"));
    for (const char* name : {"block.torch", "block.campfire", "combat.hit", "combat.heal", "player.levelup", "entity.death", "vfx.ground_slam"})
        CHECK_MESSAGE(defs.effect(name), name);

    std::string err;
    auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    for (const auto& a : content->combat.abilities())
        CHECK_MESSAGE(abilityEffect(defs, a.id, "impact"), a.id);
    for (const auto& s : content->combat.statuses())
        CHECK_MESSAGE(statusEffect(defs, s.id, s.harmful), s.id);
    for (const auto& b : content->blocks)
        if (b.particles) CHECK_MESSAGE(defs.effect(b.particles->effect), b.name << " -> " << b.particles->effect);
    const auto campfireId = content->blockRegistry.find("campfire");
    REQUIRE(campfireId);
    REQUIRE(content->blockRegistry.def(*campfireId).particles);
    CHECK(content->blockRegistry.def(*campfireId).particles->effect == "block.campfire");

    // Every shipped effect plays and ends (or loops) without tripping anything.
    auto shared = std::make_shared<VfxDefs>(defs);
    ParticleSystem ps;
    ps.setDefs(shared);
    for (const auto& [id, e] : shared->effects)
    {
        const EffectHandle h = ps.play(id, {.tint = {1.0f, 0.5f, 0.2f}, .radius = 3.0f});
        CHECK_MESSAGE(h, id);
        run(ps, 0.5f, 1.0f / 30.0f);
        if (e.looping) ps.stop(h);
    }
    run(ps, 30.0f, 1.0f / 10.0f);
    CHECK(ps.effectCount() == 0);
}
