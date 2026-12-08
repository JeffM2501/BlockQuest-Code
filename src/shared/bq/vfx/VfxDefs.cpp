#include "bq/vfx/VfxDefs.h"

#include "bq/schema/Definitions.h"

#include <glm/common.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <set>

namespace bq::vfx
{
namespace
{

using nlohmann::json;

constexpr std::array kEffectKeys = {"emitters", "light", "cull_distance", "comment"};
constexpr std::array kEmitterKeys = {"name", "rate", "burst", "duration", "delay", "shape", "radius", "size_box", "angle",
    "surface", "scale_with_radius", "offset", "life", "speed", "velocity", "gravity", "drag", "rotation", "spin", "size",
    "size_scale", "color", "alpha", "intensity", "sprite", "frames", "fps", "blend", "align", "stretch", "local",
    "max_particles", "comment"};
constexpr std::array kLightKeys = {"color", "radius", "intensity", "flicker", "fade_in", "fade_out", "offset"};

template <size_t N>
void checkKeys(const json& j, const std::array<const char*, N>& allowed, std::vector<std::string>& bad)
{
    for (const auto& [k, _] : j.items())
        if (std::none_of(allowed.begin(), allowed.end(), [&](const char* a)
        { return k == a; })) bad.push_back(k);
}

struct Reader
{
    const json& j;
    std::string err;

    bool fail(std::string msg)
    {
        if (err.empty()) err = std::move(msg);
        return false;
    }

    bool number(const char* key, float& out, float lo, float hi)
    {
        auto it = j.find(key);
        if (it == j.end()) return true;
        if (!it->is_number()) return fail(std::format("'{}' must be a number", key));
        const float v = it->get<float>();
        if (!(v >= lo && v <= hi)) return fail(std::format("'{}' must be {} to {}", key, lo, hi));
        out = v;
        return true;
    }

    bool boolean(const char* key, bool& out)
    {
        auto it = j.find(key);
        if (it == j.end()) return true;
        if (!it->is_boolean()) return fail(std::format("'{}' must be true or false", key));
        out = it->get<bool>();
        return true;
    }

    bool range(const char* key, Range& out, float lo, float hi)
    {
        auto it = j.find(key);
        if (it == j.end()) return true;
        Range r;
        if (it->is_number()) r.lo = r.hi = it->get<float>();
        else if (it->is_array() && it->size() == 2 && (*it)[0].is_number() && (*it)[1].is_number())
        {
            r.lo = (*it)[0].get<float>();
            r.hi = (*it)[1].get<float>();
            if (r.lo > r.hi) std::swap(r.lo, r.hi);
        }
        else return fail(std::format("'{}' must be a number or [min, max]", key));
        if (!(r.lo >= lo && r.hi <= hi)) return fail(std::format("'{}' must be within {} to {}", key, lo, hi));
        out = r;
        return true;
    }

    bool vec3(const char* key, glm::vec3& out)
    {
        auto it = j.find(key);
        if (it == j.end()) return true;
        if (!it->is_array() || it->size() != 3) return fail(std::format("'{}' must be [x, y, z]", key));
        for (int i = 0; i < 3; ++i)
        {
            if (!(*it)[i].is_number()) return fail(std::format("'{}' must be [x, y, z]", key));
            out[i] = (*it)[i].get<float>();
        }
        return true;
    }

    // A number (constant) or a list of [t, value] keys.
    bool curve(const char* key, Curve& out, float lo, float hi)
    {
        auto it = j.find(key);
        if (it == j.end()) return true;
        Curve c;
        c.keys.clear();
        if (it->is_number()) c.keys.push_back({0.0f, it->get<float>()});
        else if (it->is_array() && !it->empty())
        {
            for (const auto& k : *it)
            {
                if (!k.is_array() || k.size() != 2 || !k[0].is_number() || !k[1].is_number())
                    return fail(std::format("'{}' keys must be [t, value]", key));
                c.keys.push_back({k[0].get<float>(), k[1].get<float>()});
            }
        }
        else return fail(std::format("'{}' must be a number or a list of [t, value]", key));
        for (size_t i = 0; i < c.keys.size(); ++i)
        {
            const auto [t, v] = c.keys[i];
            if (t < 0.0f || t > 1.0f) return fail(std::format("'{}' key times must be 0 to 1", key));
            if (i > 0 && t < c.keys[i - 1].first) return fail(std::format("'{}' key times must increase", key));
            if (!(v >= lo && v <= hi)) return fail(std::format("'{}' values must be {} to {}", key, lo, hi));
        }
        out = std::move(c);
        return true;
    }

    static bool colorValue(const json& v, Gradient::Key& k)
    {
        if (v.is_string())
        {
            const auto s = v.get<std::string>();
            if (s == "tint")
            {
                k.tint = true;
                return true;
            }
            const auto c = parseColor(s);
            if (!c) return false;
            k.color = linearFromSrgb(*c);
            return true;
        }
        if (v.is_array() && v.size() == 3 && v[0].is_number() && v[1].is_number() && v[2].is_number())
        {
            k.color = {v[0].get<float>(), v[1].get<float>(), v[2].get<float>()}; // already linear
            return true;
        }
        return false;
    }

    // A colour ("#RRGGBB", "tint" or linear [r, g, b]) or a list of [t, colour] keys.
    bool gradient(const char* key, Gradient& out)
    {
        auto it = j.find(key);
        if (it == j.end()) return true;
        Gradient g;
        g.keys.clear();
        Gradient::Key single;
        if (colorValue(*it, single)) g.keys.push_back(single);
        else if (it->is_array() && !it->empty())
        {
            for (const auto& kj : *it)
            {
                Gradient::Key k;
                if (!kj.is_array() || kj.size() != 2 || !kj[0].is_number() || !colorValue(kj[1], k))
                    return fail(std::format("'{}' keys must be [t, \"#RRGGBB\" | \"tint\" | [r, g, b]]", key));
                k.t = kj[0].get<float>();
                if (k.t < 0.0f || k.t > 1.0f || (!g.keys.empty() && k.t < g.keys.back().t))
                    return fail(std::format("'{}' key times must be 0 to 1, increasing", key));
                g.keys.push_back(k);
            }
        }
        else return fail(std::format("'{}' must be a colour or a list of [t, colour]", key));
        out = std::move(g);
        return true;
    }
};

bool parseEmitter(const json& j, EmitterDef& e, std::string& err)
{
    if (!j.is_object())
    {
        err = "must be an object";
        return false;
    }
    std::vector<std::string> unknown;
    checkKeys(j, kEmitterKeys, unknown);
    if (!unknown.empty())
    {
        err = std::format("unknown key '{}'", unknown.front());
        return false;
    }
    Reader r{j, {}};
    if (j.contains("name") && j["name"].is_string()) e.name = j["name"].get<std::string>();
    r.number("rate", e.rate, 0.0f, 10000.0f);
    r.range("burst", e.burst, 0.0f, 10000.0f);
    r.number("duration", e.duration, 0.0f, 600.0f);
    r.number("delay", e.delay, 0.0f, 600.0f);
    if (auto it = j.find("shape"); it != j.end())
    {
        const std::string s = it->is_string() ? it->get<std::string>() : "";
        if (s == "point") e.shape = Shape::Point;
        else if (s == "sphere") e.shape = Shape::Sphere;
        else if (s == "box") e.shape = Shape::Box;
        else if (s == "ring") e.shape = Shape::Ring;
        else if (s == "cone") e.shape = Shape::Cone;
        else if (s == "disc") e.shape = Shape::Disc;
        else r.fail(std::format("unknown shape '{}' (point, sphere, box, ring, cone, disc)", s));
    }
    r.number("radius", e.radius, 0.0f, 200.0f);
    r.vec3("size_box", e.size);
    r.number("angle", e.angle, 0.0f, 180.0f);
    r.boolean("surface", e.surface);
    r.boolean("scale_with_radius", e.scaleWithRadius);
    r.vec3("offset", e.offset);
    r.range("life", e.life, 0.01f, 120.0f);
    r.range("speed", e.speed, -500.0f, 500.0f);
    r.vec3("velocity", e.velocity);
    r.number("gravity", e.gravity, -200.0f, 200.0f);
    r.number("drag", e.drag, 0.0f, 100.0f);
    r.range("rotation", e.rotation, -3600.0f, 3600.0f);
    r.range("spin", e.spin, -7200.0f, 7200.0f);
    r.curve("size", e.sizeOverLife, 0.0f, 100.0f);
    r.range("size_scale", e.sizeScale, 0.0f, 100.0f);
    r.gradient("color", e.color);
    r.curve("alpha", e.alpha, 0.0f, 1.0f);
    r.number("intensity", e.intensity, 0.0f, 1000.0f);
    if (auto it = j.find("sprite"); it != j.end())
    {
        if (!it->is_string()) r.fail("'sprite' must be a name");
        else e.sprite = it->get<std::string>();
        if (e.sprite.find_first_of("/\\.:") != std::string::npos) r.fail("'sprite' is a file name without folder or extension");
    }
    float frames = 1.0f;
    r.number("frames", frames, 1.0f, 64.0f);
    e.frames = static_cast<u32>(frames);
    r.number("fps", e.fps, 0.0f, 240.0f);
    if (auto it = j.find("blend"); it != j.end())
    {
        const std::string s = it->is_string() ? it->get<std::string>() : "";
        if (s == "add") e.blend = Blend::Add;
        else if (s == "alpha") e.blend = Blend::Alpha;
        else if (s == "emit") e.blend = Blend::Emit;
        else r.fail(std::format("unknown blend '{}' (add, alpha, emit)", s));
    }
    if (auto it = j.find("align"); it != j.end())
    {
        const std::string s = it->is_string() ? it->get<std::string>() : "";
        if (s == "camera") e.align = Align::Camera;
        else if (s == "velocity") e.align = Align::Velocity;
        else r.fail(std::format("unknown align '{}' (camera, velocity)", s));
    }
    r.number("stretch", e.stretch, 0.0f, 10.0f);
    r.boolean("local", e.local);
    float maxParticles = static_cast<float>(e.maxParticles);
    r.number("max_particles", maxParticles, 1.0f, 8192.0f);
    e.maxParticles = static_cast<u32>(maxParticles);
    if (r.err.empty() && e.rate <= 0.0f && e.burst.hi <= 0.0f) r.fail("needs \"rate\" or \"burst\"");
    err = r.err;
    return err.empty();
}

bool parseLight(const json& j, LightDef& l, std::string& err)
{
    if (!j.is_object())
    {
        err = "'light' must be an object";
        return false;
    }
    std::vector<std::string> unknown;
    checkKeys(j, kLightKeys, unknown);
    if (!unknown.empty())
    {
        err = std::format("light: unknown key '{}'", unknown.front());
        return false;
    }
    Reader r{j, {}};
    if (auto it = j.find("color"); it != j.end())
    {
        Gradient::Key k;
        if (!Reader::colorValue(*it, k)) r.fail("light 'color' must be \"#RRGGBB\", \"tint\" or [r, g, b]");
        l.color = k.color;
        l.tint = k.tint;
    }
    r.number("radius", l.radius, 0.1f, 64.0f);
    r.number("intensity", l.intensity, 0.0f, 20.0f);
    r.number("flicker", l.flicker, 0.0f, 1.0f);
    r.number("fade_in", l.fadeIn, 0.0f, 60.0f);
    r.number("fade_out", l.fadeOut, 0.0f, 60.0f);
    r.vec3("offset", l.offset);
    err = r.err;
    return err.empty();
}

} // namespace

float Curve::eval(float t) const
{
    if (keys.empty()) return 1.0f;
    if (t <= keys.front().first) return keys.front().second;
    for (size_t i = 1; i < keys.size(); ++i)
    {
        if (t <= keys[i].first)
        {
            const auto [t0, v0] = keys[i - 1];
            const auto [t1, v1] = keys[i];
            const float span = t1 - t0;
            return span > 0.0f ? v0 + (v1 - v0) * ((t - t0) / span) : v1;
        }
    }
    return keys.back().second;
}

glm::vec3 Gradient::eval(float t, const glm::vec3& tint) const
{
    if (keys.empty()) return glm::vec3(1.0f);
    const auto col = [&](const Key& k)
    { return k.tint ? tint : k.color; };
    if (t <= keys.front().t) return col(keys.front());
    for (size_t i = 1; i < keys.size(); ++i)
    {
        if (t <= keys[i].t)
        {
            const float span = keys[i].t - keys[i - 1].t;
            const float u = span > 0.0f ? (t - keys[i - 1].t) / span : 1.0f;
            return glm::mix(col(keys[i - 1]), col(keys[i]), u);
        }
    }
    return col(keys.back());
}

bool Gradient::usesTint() const
{
    return std::any_of(keys.begin(), keys.end(), [](const Key& k)
    { return k.tint; });
}

glm::vec3 linearFromSrgb(u32 rgba)
{
    const auto ch = [&](int shift)
    {
        const float c = static_cast<float>((rgba >> shift) & 0xFFu) / 255.0f;
        return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    };
    return {ch(24), ch(16), ch(8)};
}

const EffectDef* VfxDefs::effect(std::string_view id) const
{
    auto it = effects.find(id);
    return it == effects.end() ? nullptr : &it->second;
}

const EffectDef* VfxDefs::find(std::string_view id, std::string_view fallback) const
{
    if (const EffectDef* e = effect(id)) return e;
    return fallback.empty() ? nullptr : effect(fallback);
}

std::vector<std::string> VfxDefs::spriteNames() const
{
    std::set<std::string> names;
    for (const auto& [_, e] : effects)
        for (const auto& em : e.emitters)
            if (!em.sprite.empty()) names.insert(em.sprite);
    return {names.begin(), names.end()};
}

const EffectDef* abilityEffect(const VfxDefs& defs, std::string_view abilityId, std::string_view phase)
{
    return defs.find(std::format("ability.{}.{}", abilityId, phase), std::format("ability.default.{}", phase));
}

const EffectDef* statusEffect(const VfxDefs& defs, std::string_view statusId, bool harmful)
{
    return defs.find(std::format("status.{}", statusId), harmful ? "status.default.harmful" : "status.default.helpful");
}

bool parseVfxDefs(std::string_view text, std::string_view file, VfxDefs& out, std::vector<std::string>& errors)
{
    const size_t before = errors.size();
    json root = json::parse(text, nullptr, false, true);
    if (root.is_discarded() || !root.is_object() || !root.contains("effects") || !root["effects"].is_object())
    {
        errors.push_back(std::format("{}: expected {{ \"effects\": {{ ... }} }}", file));
        return false;
    }
    for (const auto& [id, j] : root["effects"].items())
    {
        const auto bad = [&](const std::string& msg)
        { errors.push_back(std::format("{}: effect '{}': {}", file, id, msg)); };
        try
        {
            if (!j.is_object())
            {
                bad("must be an object");
                continue;
            }
            if (out.effects.contains(id))
            {
                bad("defined twice");
                continue;
            }
            std::vector<std::string> unknown;
            checkKeys(j, kEffectKeys, unknown);
            if (!unknown.empty())
            {
                bad(std::format("unknown key '{}'", unknown.front()));
                continue;
            }
            EffectDef d;
            d.id = id;
            if (!j.contains("emitters") || !j["emitters"].is_array() || j["emitters"].empty())
            {
                bad("needs \"emitters\": [ ... ]");
                continue;
            }
            bool ok = true;
            for (size_t i = 0; i < j["emitters"].size(); ++i)
            {
                EmitterDef e;
                std::string err;
                if (!parseEmitter(j["emitters"][i], e, err))
                {
                    const std::string name = e.name.empty() ? std::format("#{}", i + 1) : "'" + e.name + "'";
                    bad(std::format("emitter {}: {}", name, err));
                    ok = false;
                    continue;
                }
                if (e.rate > 0.0f && e.duration <= 0.0f) d.looping = true;
                d.emitters.push_back(std::move(e));
            }
            if (j.contains("light"))
            {
                LightDef l;
                std::string err;
                if (!parseLight(j["light"], l, err))
                {
                    bad(err);
                    ok = false;
                }
                else d.light = l;
            }
            Reader r{j, {}};
            if (!r.number("cull_distance", d.cullDistance, 1.0f, 1000.0f))
            {
                bad(r.err);
                ok = false;
            }
            if (ok) out.effects.emplace(id, std::move(d));
        }
        catch (const json::exception& e)
        {
            bad(e.what());
        }
    }
    return errors.size() == before;
}

VfxDefs loadVfxDefs(const vfs::Vfs& vfs, std::vector<std::string>& errors)
{
    VfxDefs defs;
    for (const auto& path : vfs.list("assets:/vfx"))
        if (path.ends_with(".json")) parseVfxDefs(vfs.readText(path).value_or(""), path, defs, errors);
    return defs;
}

std::vector<std::string> checkVfxSprites(const vfs::Vfs& vfs, const VfxDefs& defs)
{
    std::vector<std::string> missing;
    for (const auto& s : defs.spriteNames())
        if (!vfs.exists(std::format("{}/{}.png", kParticleTextureDir, s))) missing.push_back(s);
    return missing;
}

} // namespace bq::vfx
