#include "bq/audio/AudioDefs.h"

#include "bq/vfs/VirtualPath.h"

#include <glm/common.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <format>
#include <set>

namespace bq::audio
{
namespace
{

using nlohmann::json;

constexpr std::string_view kAudioRoot = "assets:/audio/";

// "sfx/click.wav" -> "assets:/audio/sfx/click.wav"; empty when the path is unsafe.
std::string audioPath(const std::string& rel)
{
    const std::string full = std::string(kAudioRoot) + rel;
    return !rel.empty() && vfs::parseVirtualPath(full) ? full : std::string{};
}

// A number or a [min, max] pair.
bool readRange(const json& j, const char* key, float& lo, float& hi, std::string& err)
{
    if (!j.contains(key)) return true;
    const json& v = j[key];
    if (v.is_number())
    {
        lo = hi = v.get<float>();
        return true;
    }
    if (v.is_array() && v.size() == 2 && v[0].is_number() && v[1].is_number())
    {
        lo = v[0].get<float>();
        hi = v[1].get<float>();
        if (lo > hi) std::swap(lo, hi);
        return true;
    }
    err = std::format("'{}' must be a number or [min, max]", key);
    return false;
}

bool readVec3(const json& j, glm::vec3& out)
{
    if (!j.is_array() || j.size() != 3) return false;
    for (int i = 0; i < 3; ++i)
    {
        if (!j[i].is_number()) return false;
        out[i] = j[i].get<float>();
    }
    return true;
}

template <typename T>
T get(const json& j, const char* key, T def)
{
    auto it = j.find(key);
    return it != j.end() && !it->is_null() ? it->get<T>() : def;
}

} // namespace

const SoundEventDef* AudioDefs::event(std::string_view id) const
{
    auto it = events.find(id);
    return it == events.end() ? nullptr : &it->second;
}

bool parseSoundEvents(std::string_view text, std::string_view file, AudioDefs& out, std::vector<std::string>& errors)
{
    const size_t before = errors.size();
    json root = json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object() || !root.contains("events") || !root["events"].is_object())
    {
        errors.push_back(std::format("{}: expected {{ \"events\": {{ ... }} }}", file));
        return false;
    }
    for (const auto& [id, j] : root["events"].items())
    {
        const auto bad = [&](const std::string& msg)
        { errors.push_back(std::format("{}: event '{}': {}", file, id, msg)); };
        try
        {
            if (!j.is_object())
            {
                bad("must be an object");
                continue;
            }
            if (out.events.contains(id))
            {
                bad("defined twice");
                continue;
            }
            SoundEventDef d;
            d.id = id;
            if (j.contains("sound") && j["sound"].is_string()) d.sounds.push_back(j["sound"].get<std::string>());
            if (j.contains("sounds") && j["sounds"].is_array())
                for (const auto& s : j["sounds"])
                    if (s.is_string()) d.sounds.push_back(s.get<std::string>());
            if (d.sounds.empty())
            {
                bad("needs \"sound\" or \"sounds\"");
                continue;
            }
            bool ok = true;
            for (auto& s : d.sounds)
            {
                const std::string full = audioPath(s);
                if (full.empty())
                {
                    bad(std::format("bad sound path '{}'", s));
                    ok = false;
                }
                s = full;
            }
            std::string err;
            if (!readRange(j, "volume", d.volumeMin, d.volumeMax, err) || !readRange(j, "pitch", d.pitchMin, d.pitchMax, err))
            {
                bad(err);
                ok = false;
            }
            if (d.pitchMin <= 0.0f)
            {
                bad("pitch must be above 0");
                ok = false;
            }
            const std::string bus = get<std::string>(j, "bus", "sfx");
            if (!parseBus(bus, d.bus))
            {
                bad(std::format("unknown bus '{}' (music, sfx, ui, ambient)", bus));
                ok = false;
            }
            d.spatial = get(j, "spatial", false);
            d.minDistance = get(j, "minDistance", d.minDistance);
            d.maxDistance = get(j, "maxDistance", d.maxDistance);
            d.loop = get(j, "loop", false);
            d.maxInstances = get(j, "maxInstances", 0u);
            d.cooldown = get(j, "cooldown", 0.0f);
            if (d.maxDistance <= d.minDistance)
            {
                bad("maxDistance must be greater than minDistance");
                ok = false;
            }
            if (ok) out.events.emplace(id, std::move(d));
        }
        catch (const json::exception& e)
        {
            bad(e.what());
        }
    }
    return errors.size() == before;
}

bool parseMusicZones(std::string_view text, std::string_view file, AudioDefs& out, std::vector<std::string>& errors)
{
    const size_t before = errors.size();
    json root = json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object() || !root.contains("zones") || !root["zones"].is_array())
    {
        errors.push_back(std::format("{}: expected {{ \"zones\": [ ... ] }}", file));
        return false;
    }
    for (const auto& j : root["zones"])
    {
        const std::string id = j.is_object() ? get<std::string>(j, "id", "") : "";
        const auto bad = [&](const std::string& msg)
        { errors.push_back(std::format("{}: zone '{}': {}", file, id, msg)); };
        try
        {
            if (id.empty())
            {
                bad("needs an \"id\"");
                continue;
            }
            if (std::any_of(out.zones.begin(), out.zones.end(), [&](const MusicZoneDef& z)
            { return z.id == id; }))
            {
                bad("defined twice");
                continue;
            }
            MusicZoneDef z;
            z.id = id;
            bool ok = true;
            if (!j.contains("music") || !j["music"].is_string())
            {
                bad("needs \"music\" (a file under audio/, or \"\" for silence)");
                continue;
            }
            const std::string music = j["music"].get<std::string>();
            if (!music.empty())
            {
                z.music = audioPath(music);
                if (z.music.empty())
                {
                    bad(std::format("bad music path '{}'", music));
                    ok = false;
                }
            }
            z.priority = get(j, "priority", 0);
            z.volume = std::clamp(get(j, "volume", 1.0f), 0.0f, 4.0f);
            z.fadeIn = std::max(0.0f, get(j, "fadeIn", z.fadeIn));
            z.fadeOut = std::max(0.0f, get(j, "fadeOut", z.fadeOut));
            z.loop = get(j, "loop", true);
            z.exitMargin = std::max(0.0f, get(j, "exitMargin", z.exitMargin));

            int shapes = 0;
            if (get(j, "everywhere", false))
            {
                z.shape = ZoneShape::Everywhere;
                ++shapes;
            }
            if (j.contains("sphere"))
            {
                ++shapes;
                z.shape = ZoneShape::Sphere;
                const json& s = j["sphere"];
                if (!s.is_object() || !s.contains("center") || !readVec3(s["center"], z.center) || !s.contains("radius"))
                {
                    bad("sphere needs \"center\": [x, y, z] and \"radius\"");
                    ok = false;
                }
                else z.radius = s["radius"].get<float>();
            }
            if (j.contains("circle"))
            {
                ++shapes;
                z.shape = ZoneShape::Circle;
                const json& s = j["circle"];
                if (!s.is_object() || !s.contains("center") || !s["center"].is_array() || s["center"].size() != 2 || !s.contains("radius"))
                {
                    bad("circle needs \"center\": [x, z] and \"radius\"");
                    ok = false;
                }
                else
                {
                    z.center = {s["center"][0].get<float>(), 0.0f, s["center"][1].get<float>()};
                    z.radius = s["radius"].get<float>();
                }
            }
            if (j.contains("box"))
            {
                ++shapes;
                z.shape = ZoneShape::Box;
                const json& s = j["box"];
                glm::vec3 a, b;
                if (!s.is_object() || !s.contains("min") || !s.contains("max") || !readVec3(s["min"], a) || !readVec3(s["max"], b))
                {
                    bad("box needs \"min\": [x, y, z] and \"max\": [x, y, z]");
                    ok = false;
                }
                else
                {
                    z.boxMin = glm::min(a, b);
                    z.boxMax = glm::max(a, b);
                }
            }
            if (j.contains("stamp"))
            {
                ++shapes;
                z.shape = ZoneShape::Stamp;
                z.stamp = get<std::string>(j, "stamp", "");
                z.padding = std::max(0.0f, get(j, "padding", 0.0f));
                if (z.stamp.empty())
                {
                    bad("\"stamp\" must name a stamp id");
                    ok = false;
                }
            }
            if (shapes != 1)
            {
                bad("needs exactly one of \"everywhere\": true, \"sphere\", \"circle\", \"box\", \"stamp\"");
                ok = false;
            }
            if ((z.shape == ZoneShape::Sphere || z.shape == ZoneShape::Circle) && z.radius <= 0.0f)
            {
                bad("radius must be above 0");
                ok = false;
            }

            const std::string realm = get<std::string>(j, "realm", "overworld");
            if (realm == "overworld") z.realm = ZoneRealm::Overworld;
            else if (realm == "any") z.realm = ZoneRealm::Any;
            else if (realm == "dungeon") z.realm = ZoneRealm::Dungeon;
            else if (realm.starts_with("dungeon:") && realm.size() > 8)
            {
                z.realm = ZoneRealm::Dungeon;
                z.dungeon = realm.substr(8);
            }
            else
            {
                bad(std::format("unknown realm '{}' (overworld, dungeon, dungeon:<id>, any)", realm));
                ok = false;
            }
            if (z.shape == ZoneShape::Stamp && z.realm != ZoneRealm::Overworld)
            {
                bad("stamp zones are overworld only");
                ok = false;
            }
            if (ok) out.zones.push_back(std::move(z));
        }
        catch (const json::exception& e)
        {
            bad(e.what());
        }
    }
    return errors.size() == before;
}

AudioDefs loadAudioDefs(const vfs::Vfs& vfs, std::vector<std::string>& errors)
{
    AudioDefs defs;
    for (const auto& path : vfs.list("assets:/audio/events"))
        if (path.ends_with(".json")) parseSoundEvents(vfs.readText(path).value_or(""), path, defs, errors);
    for (const auto& path : vfs.list("assets:/audio/zones"))
        if (path.ends_with(".json")) parseMusicZones(vfs.readText(path).value_or(""), path, defs, errors);
    return defs;
}

std::vector<std::string> checkAudioFiles(const vfs::Vfs& vfs, const AudioDefs& defs)
{
    std::vector<std::string> problems;
    std::set<std::string> seen;
    const auto check = [&](const std::string& path, const std::string& who)
    {
        if (path.empty() || !seen.insert(path).second) return;
        std::string err;
        if (!openDecoder(vfs.openRead(path), path, &err)) problems.push_back(std::format("{} ({}): {}", path, who, err));
    };
    for (const auto& [id, e] : defs.events)
        for (const auto& s : e.sounds) check(s, "event " + id);
    for (const auto& z : defs.zones) check(z.music, "zone " + z.id);
    return problems;
}

} // namespace bq::audio
