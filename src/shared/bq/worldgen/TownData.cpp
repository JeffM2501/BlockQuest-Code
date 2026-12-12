#include "bq/worldgen/TownData.h"

#include "bq/core/Log.h"
#include "bq/schema/Stamp.h"
#include "bq/vfs/Vfs.h"
#include "bq/world/BlockRegistry.h"
#include "bq/worldgen/Noise.h"
#include "bq/worldgen/StampLibrary.h"
#include "bq/worldgen/TownPlanner.h"

#include <nlohmann/json.hpp>

#include <algorithm>

namespace bq
{

namespace
{

constexpr std::string_view kTownsRoot = "assets:/data/towns";

// "assets:/data/towns/scripts/walled_town.lua" -> "walled_town"
std::string stemOf(std::string_view path)
{
    const size_t slash = path.find_last_of('/');
    std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    if (const size_t dot = name.find('.'); dot != std::string_view::npos) name = name.substr(0, dot);
    return std::string(name);
}

} // namespace

void TownDatabase::parseTown(std::string_view json, const std::string& sourceName, std::vector<std::string>& errors)
{
    auto j = nlohmann::json::parse(json, nullptr, false);
    if (j.is_discarded() || !j.is_object())
    {
        errors.push_back(sourceName + ": invalid JSON");
        return;
    }
    try
    {
        TownDef d;
        d.id = j.value("id", std::string());
        auto fail = [&](const std::string& msg)
        { errors.push_back(sourceName + ": " + (d.id.empty() ? std::string() : d.id + ": ") + msg); };
        if (d.id.empty()) return fail("missing 'id'");
        d.name = j.value("name", d.id);
        d.tier = j.value("tier", d.tier);
        d.script = j.value("script", std::string());
        if (d.script.empty()) return fail("missing 'script' (a layout script in assets:/data/towns/scripts)");
        d.biomes = j.value("biomes", d.biomes);
        d.weight = j.value("weight", d.weight);
        d.radius = j.value("radius", d.radius);
        if (j.contains("relief"))
        {
            const auto& r = j["relief"];
            if (!r.is_array() || r.size() != 2 || !r[0].is_number() || !r[1].is_number()) return fail("'relief' must be [min, max] metres");
            d.minRelief = r[0].get<float>();
            d.maxRelief = r[1].get<float>();
        }
        d.minParts = j.value("min_parts", d.minParts);
        d.districts = j.value("districts", d.districts);
        if (j.contains("themes"))
        {
            if (!j["themes"].is_object()) return fail("'themes' must be { \"biome\": \"theme\", ... }");
            for (const auto& [k, v] : j["themes"].items()) d.themes[k] = v.get<std::string>();
        }
        if (j.contains("params"))
        {
            if (!j["params"].is_object()) return fail("'params' must be an object");
            d.paramsJson = j["params"].dump();
        }
        d.names = j.value("names", std::string());
        if (j.contains("folk"))
        {
            const auto& f = j["folk"];
            if (!f.is_object()) return fail("'folk' must be an object");
            d.folk.pedestrians = f.value("pedestrians", 0);
            d.folk.pedestrianCreatures = f.value("pedestrian_creatures", std::vector<std::string>{});
            d.folk.farmWorkers = f.value("farm_workers", 0);
            d.folk.farmWorkerCreatures = f.value("farm_worker_creatures", std::vector<std::string>{});
            d.folk.guards = f.value("guards", 0);
            d.folk.guardCreatures = f.value("guard_creatures", std::vector<std::string>{});
            if (f.contains("work_hours"))
            {
                const auto& h = f["work_hours"];
                if (!h.is_array() || h.size() != 2 || !h[0].is_number() || !h[1].is_number()) return fail("folk 'work_hours' must be [start, end] hours");
                d.folk.workStart = h[0].get<float>();
                d.folk.workEnd = h[1].get<float>();
            }
            if (d.folk.pedestrians < 0 || d.folk.pedestrians > 64) return fail("folk 'pedestrians' must be 0..64");
            if (d.folk.farmWorkers < 0 || d.folk.farmWorkers > 4) return fail("folk 'farm_workers' must be 0..4 per farm part");
            if (d.folk.pedestrians > 0 && d.folk.pedestrianCreatures.empty()) return fail("folk: pedestrians need 'pedestrian_creatures'");
            if (d.folk.farmWorkers > 0 && d.folk.farmWorkerCreatures.empty()) return fail("folk: farm workers need 'farm_worker_creatures'");
            if (d.folk.guards < 0 || d.folk.guards > 16) return fail("folk 'guards' must be 0..16");
            if (d.folk.guards > 0 && d.folk.guardCreatures.empty()) return fail("folk: guards need 'guard_creatures'");
            if (d.folk.workStart < 0.0f || d.folk.workEnd > 24.0f || d.folk.workEnd <= d.folk.workStart)
                return fail("folk 'work_hours' must be [start, end] with 0 <= start < end <= 24");
        }
        if (d.weight < 0.0f) return fail("weight must be >= 0");
        if (d.radius < 16 || d.radius > 400) return fail("radius must be 16..400 metres");
        if (d.minRelief < 0.0f || d.maxRelief < d.minRelief) return fail("relief must be [min, max] with 0 <= min <= max");
        if (d.minParts < 1) return fail("min_parts must be >= 1");
        if (find(d.id)) return fail("duplicate town id");
        m_towns.push_back(std::move(d));
    }
    catch (const nlohmann::json::exception& e)
    {
        errors.push_back(sourceName + ": " + e.what());
    }
}

void TownDatabase::parseThemes(std::string_view json, const std::string& sourceName, std::vector<std::string>& errors)
{
    auto j = nlohmann::json::parse(json, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("themes") || !j["themes"].is_array())
    {
        errors.push_back(sourceName + ": expected { \"themes\": [ ... ] }");
        return;
    }
    for (const auto& tj : j["themes"])
    {
        TownTheme t;
        t.id = tj.value("id", std::string());
        if (t.id.empty())
        {
            errors.push_back(sourceName + ": a theme needs an 'id'");
            continue;
        }
        if (!tj.contains("swap") || !tj["swap"].is_object())
        {
            errors.push_back(sourceName + ": theme " + t.id + ": needs 'swap': { \"block\": \"block\", ... }");
            continue;
        }
        for (const auto& [k, v] : tj["swap"].items())
            if (v.is_string()) t.swaps.emplace_back(k, v.get<std::string>());
        std::sort(t.swaps.begin(), t.swaps.end());
        if (theme(t.id)) errors.push_back(sourceName + ": duplicate theme " + t.id);
        else m_themes.push_back(std::move(t));
    }
}

void TownDatabase::parseNames(std::string_view json, const std::string& sourceName, std::vector<std::string>& errors)
{
    auto j = nlohmann::json::parse(json, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("styles") || !j["styles"].is_array())
    {
        errors.push_back(sourceName + ": expected { \"styles\": [ ... ] }");
        return;
    }
    for (const auto& sj : j["styles"])
    {
        TownNameStyle st;
        st.id = sj.value("id", std::string());
        auto bad = [&](const std::string& msg)
        { errors.push_back(sourceName + ": " + (st.id.empty() ? std::string("a style") : "style " + st.id) + ": " + msg); };
        if (st.id.empty())
        {
            bad("needs an 'id'");
            continue;
        }
        if (!sj.contains("forms") || !sj["forms"].is_array() || sj["forms"].empty() || !sj.contains("lists") || !sj["lists"].is_object())
        {
            bad("needs 'forms': [ \"{list}...\" ] and 'lists': { \"list\": [ ... ] }");
            continue;
        }
        bool ok = true;
        for (const auto& [k, v] : sj["lists"].items())
        {
            if (!v.is_array() || v.empty())
            {
                bad("list '" + k + "' must be a non-empty array of strings");
                ok = false;
                break;
            }
            for (const auto& e : v)
                if (e.is_string()) st.lists[k].push_back(e.get<std::string>());
        }
        for (const auto& f : sj["forms"])
        {
            if (!ok) break;
            const std::string form = f.is_string() ? f.get<std::string>() : std::string();
            if (form.empty())
            {
                bad("forms must be non-empty strings");
                ok = false;
                break;
            }
            for (size_t i = form.find('{'); ok && i != std::string::npos; i = form.find('{', i + 1))
            {
                const size_t e = form.find('}', i);
                const std::string list = e == std::string::npos ? std::string() : form.substr(i + 1, e - i - 1);
                if (!st.lists.contains(list))
                {
                    bad("form '" + form + "' names no list '" + list + "'");
                    ok = false;
                }
            }
            st.forms.push_back(form);
        }
        if (!ok) continue;
        if (nameStyle(st.id)) bad("duplicate style");
        else m_nameStyles.push_back(std::move(st));
    }
}

bool TownDatabase::load(const vfs::Vfs& vfs, const StampLibrary& stamps, const BlockRegistry& blocks, std::string* error)
{
    m_towns.clear();
    m_themes.clear();
    m_nameStyles.clear();
    m_scripts.clear();
    m_libs.clear();
    std::vector<std::string> errors;
    for (const auto& path : vfs.list(kTownsRoot))
    {
        const std::string rel = path.substr(std::min(path.size(), kTownsRoot.size() + 1));
        auto text = vfs.readText(path);
        if (!text) continue;
        if (rel == "themes.json") parseThemes(*text, path, errors);
        else if (rel == "names.json") parseNames(*text, path, errors);
        else if (rel.starts_with("types/") && rel.ends_with(".json")) parseTown(*text, path, errors);
        else if (rel.starts_with("scripts/") && rel.ends_with(".lua")) addScript(stemOf(rel), std::move(*text));
        else if (rel.starts_with("lib/") && rel.ends_with(".lua")) addLibrary(stemOf(rel), std::move(*text));
    }
    if (!errors.empty())
    {
        if (error) *error = errors.front();
        return false;
    }
    std::sort(m_towns.begin(), m_towns.end(), [](const TownDef& a, const TownDef& b)
    { return a.id < b.id; });
    if (!resolve(stamps, blocks, error)) return false;
    if (!m_towns.empty()) BQ_LOG_INFO("towns", "loaded {} town types, {} themes, {} name styles", m_towns.size(), m_themes.size(), m_nameStyles.size());
    return true;
}

bool TownDatabase::resolve(const StampLibrary& stamps, const BlockRegistry& blocks, std::string* error)
{
    auto fail = [&](std::string msg)
    {
        if (error) *error = std::move(msg);
        return false;
    };
    m_blocks.clear();
    for (MaterialId id = 0; id < blocks.size(); ++id) m_blocks[blocks.def(id).name] = id;
    for (auto& t : m_themes)
    {
        t.ids.clear();
        for (const auto& [from, to] : t.swaps)
        {
            auto a = blocks.find(from), b = blocks.find(to);
            if (!a || !b) return fail("towns theme " + t.id + ": unknown block '" + (a ? to : from) + "'");
            t.ids.push_back({*a, *b, blocks.def(*b).allowPartial, blocks.def(*b).allowRamp});
        }
    }
    for (const auto& [name, src] : m_libs)
        if (auto err = compileTownScript(src, "towns/lib/" + name)) return fail(*err);
    for (auto& d : m_towns)
    {
        auto it = m_scripts.find(d.script);
        if (it == m_scripts.end()) return fail("town " + d.id + ": script '" + d.script + "' not found (assets:/data/towns/scripts/" + d.script + ".lua)");
        d.source = it->second;
        d.scriptPath = "assets:/data/towns/scripts/" + d.script + ".lua";
        if (auto err = compileTownScript(d.source, d.scriptPath)) return fail(*err);
        for (const auto& [biome, id] : d.themes)
            if (!id.empty() && !theme(id)) return fail("town " + d.id + ": theme '" + id + "' (for " + biome + ") is not in themes.json");
        if (!d.names.empty() && !nameStyle(d.names)) return fail("town " + d.id + ": name style '" + d.names + "' is not in names.json");
    }
    bool anyPart = false;
    for (const auto& s : stamps.stamps()) anyPart = anyPart || s.meta.isTownPart();
    if (!m_towns.empty() && !anyPart) return fail("towns: town types exist but no stamp has type town_part");
    return true;
}

const TownDef* TownDatabase::find(std::string_view id) const
{
    for (const auto& d : m_towns)
        if (d.id == id) return &d;
    return nullptr;
}

const TownTheme* TownDatabase::theme(std::string_view id) const
{
    for (const auto& t : m_themes)
        if (t.id == id) return &t;
    return nullptr;
}

const TownTheme* TownDatabase::themeFor(const TownDef& def, std::string_view biome) const
{
    auto it = def.themes.find(std::string(biome));
    if (it == def.themes.end()) it = def.themes.find("*");
    if (it == def.themes.end() || it->second.empty()) return nullptr;
    return theme(it->second);
}

const std::string* TownDatabase::library(std::string_view name) const
{
    auto it = m_libs.find(name);
    return it == m_libs.end() ? nullptr : &it->second;
}

std::optional<MaterialId> TownDatabase::block(std::string_view name) const
{
    auto it = m_blocks.find(name);
    if (it == m_blocks.end()) return std::nullopt;
    return it->second;
}

Voxel TownTheme::apply(Voxel v) const
{
    if (v == kStampKeepVoxel || v.isEmpty()) return v;
    for (const auto& s : ids)
        if (s.from == v.material())
        {
            const VoxelShape shape = v.shape();
            if (shape == VoxelShape::Partial && !s.partialOk) return v;
            if ((shape == VoxelShape::Ramp || shape == VoxelShape::InnerCorner || shape == VoxelShape::OuterCorner) && !s.rampOk) return v;
            return Voxel::make(s.to, shape, v.height(), v.orientation());
        }
    return v;
}

std::vector<std::string> TownDatabase::scriptNames() const
{
    std::vector<std::string> out;
    for (const auto& [name, src] : m_scripts) out.push_back(name);
    return out;
}

std::vector<std::string> TownDatabase::themeIds() const
{
    std::vector<std::string> out;
    for (const auto& t : m_themes) out.push_back(t.id);
    return out;
}

std::vector<std::string> TownDatabase::nameStyleIds() const
{
    std::vector<std::string> out;
    for (const auto& st : m_nameStyles) out.push_back(st.id);
    return out;
}

const TownNameStyle* TownDatabase::nameStyle(std::string_view id) const
{
    for (const auto& st : m_nameStyles)
        if (st.id == id) return &st;
    return nullptr;
}

std::string TownDatabase::townName(const TownDef& def, u64 seed) const
{
    const TownNameStyle* st = def.names.empty() ? nullptr : nameStyle(def.names);
    if (!st || st->forms.empty()) return def.name;
    u64 h = gen::mix64(seed ^ 0x4E414D45ull); // "NAME"
    auto pick = [&](size_t n)
    {
        h = gen::mix64(h + 0x9E3779B97F4A7C15ull);
        return static_cast<size_t>(h % static_cast<u64>(n));
    };
    const std::string& form = st->forms[pick(st->forms.size())];
    std::string out;
    for (size_t i = 0; i < form.size(); ++i)
    {
        const size_t e = form[i] == '{' ? form.find('}', i) : std::string::npos;
        if (e == std::string::npos)
        {
            out += form[i];
            continue;
        }
        const auto it = st->lists.find(form.substr(i + 1, e - i - 1));
        if (it != st->lists.end() && !it->second.empty()) out += it->second[pick(it->second.size())];
        i = e;
    }
    // "ash" + "ford" -> "Ashford"; every word starts with a capital.
    for (size_t i = 0; i < out.size(); ++i)
        if ((i == 0 || out[i - 1] == ' ') && out[i] >= 'a' && out[i] <= 'z') out[i] = static_cast<char>(out[i] - 'a' + 'A');
    return out.empty() ? def.name : out;
}

bool TownDatabase::upsert(TownDef def, std::string* error)
{
    auto fail = [&](std::string msg)
    {
        if (error) *error = std::move(msg);
        return false;
    };
    auto it = m_scripts.find(def.script);
    if (it == m_scripts.end()) return fail("script '" + def.script + "' not found (assets:/data/towns/scripts/" + def.script + ".lua)");
    def.source = it->second;
    def.scriptPath = "assets:/data/towns/scripts/" + def.script + ".lua";
    for (const auto& [biome, id] : def.themes)
        if (!id.empty() && !theme(id)) return fail("theme '" + id + "' (for " + biome + ") is not in themes.json");
    if (!def.names.empty() && !nameStyle(def.names)) return fail("name style '" + def.names + "' is not in names.json");
    for (auto& d : m_towns)
        if (d.id == def.id)
        {
            d = std::move(def);
            return true;
        }
    m_towns.push_back(std::move(def));
    return true;
}

void TownDatabase::keepOnly(std::string_view id, bool anyBiome)
{
    std::erase_if(m_towns, [&](const TownDef& d)
    { return d.id != id; });
    if (anyBiome)
        for (auto& d : m_towns) d.biomes.clear();
}

} // namespace bq
