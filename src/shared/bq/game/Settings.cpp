#include "bq/game/Settings.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <iterator>

namespace bq
{

namespace
{

using json = nlohmann::ordered_json;

constexpr OptChoice kWindowModes[] = {{"window", "Window"}, {"borderless", "Borderless"}, {"fullscreen", "Full screen"}};
constexpr OptChoice kFrameLimits[] = {{"none", "None", 0}, {"30", "30 FPS", 30}, {"60", "60 FPS", 60}, {"90", "90 FPS", 90}, {"120", "120 FPS", 120}, {"144", "144 FPS", 144}, {"165", "165 FPS", 165}, {"240", "240 FPS", 240}};
constexpr OptChoice kParticles[] = {{"off", "Off"}, {"low", "Low"}, {"medium", "Medium"}, {"high", "High"}};
constexpr OptChoice kUiScales[] = {{"auto", "Automatic", 0}, {"75", "75%", 0.75f}, {"100", "100%", 1.0f}, {"125", "125%", 1.25f}, {"150", "150%", 1.5f}, {"175", "175%", 1.75f}, {"200", "200%", 2.0f}};
constexpr OptChoice kTextSizes[] = {{"small", "Small"}, {"medium", "Medium"}, {"large", "Large"}};
constexpr OptChoice kTeamColours[] = {{"red_green", "Red and green"}, {"orange_blue", "Orange and blue"}};
constexpr OptChoice kViews[] = {{"third_person", "Third person"}, {"first_person", "First person"}};

#if defined(BQ_SHIPPING)
constexpr float kStatsDefault = 0.0f; // players turn it on; the Dev build starts with it
#else
constexpr float kStatsDefault = 1.0f;
#endif

constexpr OptDef toggle(Opt o, std::string_view tab, std::string_view key, std::string_view label, std::string_view help, float def)
{
    return {o, tab, key, label, help, OptKind::Toggle, def, 0.0f, 1.0f, 1.0f, {}, {}};
}
constexpr OptDef range(Opt o, std::string_view tab, std::string_view key, std::string_view label, std::string_view help, float def, float min, float max, float step, std::string_view unit)
{
    return {o, tab, key, label, help, OptKind::Range, def, min, max, step, {}, unit};
}
constexpr OptDef choice(Opt o, std::string_view tab, std::string_view key, std::string_view label, std::string_view help, float def, std::span<const OptChoice> choices)
{
    return {o, tab, key, label, help, OptKind::Choice, def, 0.0f, static_cast<float>(choices.size() - 1), 1.0f, choices, {}};
}

constexpr OptDef kTable[] = {
    range(Opt::MasterVolume, "sound", "master", "Master volume", "Everything you hear", 1.0f, 0.0f, 1.0f, 0.05f, "%"),
    range(Opt::MusicVolume, "sound", "music", "Music", "The music of towns, dungeons and shrines", 0.7f, 0.0f, 1.0f, 0.05f, "%"),
    range(Opt::EffectsVolume, "sound", "effects", "Effects", "Fighting, footsteps, the world and the windows' clicks", 1.0f, 0.0f, 1.0f, 0.05f, "%"),
    toggle(Opt::MuteInBackground, "sound", "mute_in_background", "Quiet in the background", "No sound while another program is in front", 0.0f),

    choice(Opt::WindowMode, "display", "window", "Window", "Borderless fills the screen and lets you switch programs quickly; full screen has the screen to itself", 0.0f, kWindowModes),
    toggle(Opt::Vsync, "display", "vsync", "Vertical sync", "Shows whole frames only, at the screen's own rate: no tearing", 1.0f),
    choice(Opt::FrameLimit, "display", "frame_limit", "Frame limit", "Fewer frames keep the computer cooler and quieter", 0.0f, kFrameLimits),
    range(Opt::ViewDistance, "display", "view_distance", "View distance", "How far the land is drawn. Less is faster", 12.0f, 4.0f, 12.0f, 1.0f, " m"),
    range(Opt::Fov, "display", "fov", "Field of view", "How wide you see, in degrees from top to bottom", 70.0f, 50.0f, 100.0f, 1.0f, "°"),
    choice(Opt::Particles, "display", "particles", "Particles", "Sparks, smoke, leaves and spell effects", 3.0f, kParticles),
    range(Opt::Brightness, "display", "brightness", "Brightness", "Lightens the dark parts of the picture", 1.0f, 0.7f, 1.6f, 0.05f, "%"),

    range(Opt::MouseSensitivity, "controls", "mouse_sensitivity", "Mouse sensitivity", "How far the view turns as the mouse moves", 1.0f, 0.2f, 3.0f, 0.1f, "x"),
    toggle(Opt::InvertY, "controls", "invert_y", "Invert up and down", "Moving the mouse forward looks down", 0.0f),
    choice(Opt::FirstPerson, "controls", "camera", "Camera", "{key:camera} switches it while you play, and so does the mouse wheel", 0.0f, kViews),
    range(Opt::CameraDistance, "controls", "camera_distance", "Camera distance", "Behind your character. The mouse wheel changes it too", 6.0f, 1.5f, 15.0f, 0.5f, "m"),

    choice(Opt::UiScale, "interface", "scale", "Interface size", "Automatic follows the window's height", 0.0f, kUiScales),
    choice(Opt::ChatText, "interface", "chat_text", "Chat text", "The size of the letters in the chat window", 0.0f, kTextSizes),
    toggle(Opt::StatsStrip, "interface", "stats_strip", "Stats strip", "Frames a second, position and connection in the corner ({key:stats_strip})", kStatsDefault),
    toggle(Opt::DamageNumbers, "interface", "damage_numbers", "Damage numbers", "Numbers over whoever is hit or healed", 1.0f),
    toggle(Opt::AutoLoot, "interface", "auto_loot", "Auto loot", "Take everything at once; hold Alt to see the list instead", 0.0f),
    toggle(Opt::Hints, "interface", "hints", "Hints", "Short tips for new players, each until you've followed it. Off and on again starts them over", 1.0f),

    choice(Opt::TeamColours, "accessibility", "team_colours", "Enemy and ally colours", "Orange and blue are easier to tell apart if red and green look alike to you", 0.0f, kTeamColours),
    toggle(Opt::ReduceFlashing, "accessibility", "reduce_flashing", "Less flashing", "No red flash on hits, and lights, bars and marks that hold still", 0.0f),
    toggle(Opt::ToggleBlock, "accessibility", "toggle_block", "Press once to block", "Press again to stop, instead of holding the key", 0.0f),
    toggle(Opt::ToggleSprint, "accessibility", "toggle_sprint", "Press once to sprint", "Until you press again or stand still, instead of holding the key", 0.0f),
};
static_assert(std::size(kTable) == kOptCount);
static_assert([]
{
    for (size_t i = 0; i < kOptCount; ++i)
        if (static_cast<size_t>(kTable[i].opt) != i) return false;
    return true;
}(), "kTable is in Opt's order");

constexpr SettingsTab kTabs[] = {{"sound", "Sound"}, {"display", "Display"}, {"controls", "Controls"}, {"keys", "Keys"}, {"interface", "Interface"}, {"accessibility", "Accessibility"}};

float fitted(const OptDef& d, float v)
{
    if (!std::isfinite(v)) return d.def;
    v = std::clamp(v, d.min, d.max);
    return std::clamp(d.min + std::round((v - d.min) / d.step) * d.step, d.min, d.max);
}

double tidy(float v) { return std::round(static_cast<double>(v) * 1000.0) / 1000.0; } // 0.7, not 0.699999988

} // namespace

std::span<const OptDef> optionTable() { return kTable; }
const OptDef& optionDef(Opt o) { return kTable[static_cast<size_t>(o)]; }
std::span<const SettingsTab> settingsTabs() { return kTabs; }

Settings::Settings()
{
    for (size_t i = 0; i < kOptCount; ++i) m_own[i] = kTable[i].def;
}

float Settings::get(Opt o) const
{
    const auto i = static_cast<size_t>(o);
    return m_held[i].value_or(m_own[i]);
}

float Settings::choiceValue(Opt o) const
{
    const OptDef& d = optionDef(o);
    if (d.choices.empty()) return get(o);
    return d.choices[static_cast<size_t>(std::clamp(index(o), 0, static_cast<int>(d.choices.size()) - 1))].value;
}

std::string Settings::text(Opt o) const
{
    const OptDef& d = optionDef(o);
    const float v = get(o);
    if (d.kind == OptKind::Toggle) return on(o) ? "On" : "Off";
    if (d.kind == OptKind::Choice) return std::string(d.choices[static_cast<size_t>(std::clamp(index(o), 0, static_cast<int>(d.choices.size()) - 1))].label);
    if (d.unit == "%") return std::format("{:.0f}%", v * 100.0f);
    if (o == Opt::ViewDistance) return std::format("{:.0f} m", v * 32.0f); // a column is 32 m wide
    if (d.step < 1.0f) return std::format("{:.1f}{}", v, d.unit == "m" ? " m" : d.unit);
    return std::format("{:.0f}{}", v, d.unit);
}

bool Settings::set(Opt o, float v)
{
    const auto i = static_cast<size_t>(o);
    const float before = get(o);
    const float now = fitted(kTable[i], v);
    m_held[i].reset();
    if (m_own[i] != now)
    {
        m_own[i] = now;
        m_dirty = true;
    }
    return now != before;
}

void Settings::hold(Opt o, float v) { m_held[static_cast<size_t>(o)] = v; }

void Settings::resetTab(std::string_view tab)
{
    for (const auto& d : kTable)
        if (d.tab == tab) set(d.opt, d.def);
    if (tab == "keys") setKeys(KeyBinds());
}

void Settings::setKeys(const KeyBinds& k)
{
    m_dirty = m_dirty || k != m_keys;
    m_keys = k;
}

bool Settings::parse(const std::string& text, std::vector<std::string>* warnings)
{
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return false;
    auto warn = [&](std::string w)
    {
        if (warnings) warnings->push_back(std::move(w));
    };
    std::array<float, kOptCount> own{};
    for (size_t i = 0; i < kOptCount; ++i) own[i] = kTable[i].def;
    KeyBinds keys;
    for (const auto& [tab, options] : j.items())
    {
        if (std::none_of(std::begin(kTabs), std::end(kTabs), [&](const SettingsTab& t)
        { return t.id == tab; }) ||
            !options.is_object())
        {
            warn("unknown setting '" + tab + "'");
            continue;
        }
        if (tab == "keys")
        {
            std::vector<std::pair<std::string, std::array<std::string, KeyBinds::kSlots>>> entries;
            for (const auto& [id, v] : options.items())
            {
                const bool list = v.is_array() && v.size() <= KeyBinds::kSlots &&
                    std::all_of(v.begin(), v.end(), [](const json& k)
                { return k.is_string(); });
                if (!list)
                {
                    warn("keys." + id + " has the wrong kind of value");
                    continue;
                }
                auto& e = entries.emplace_back(id, std::array<std::string, KeyBinds::kSlots>{});
                for (size_t i = 0; i < v.size(); ++i) e.second[i] = v[i].get<std::string>();
            }
            keys.load(entries, warnings);
            continue;
        }
        for (const auto& [key, v] : options.items())
        {
            const auto d = std::find_if(std::begin(kTable), std::end(kTable), [&](const OptDef& o)
            { return o.tab == tab && o.key == key; });
            const std::string name = tab + "." + key;
            if (d == std::end(kTable))
            {
                warn("unknown setting '" + name + "'");
                continue;
            }
            float& out = own[static_cast<size_t>(d->opt)];
            if (d->kind == OptKind::Toggle && v.is_boolean()) out = v.get<bool>() ? 1.0f : 0.0f;
            else if (d->kind == OptKind::Range && v.is_number())
            {
                const float raw = v.get<float>();
                out = fitted(*d, raw);
                if (raw < d->min - 1e-4f || raw > d->max + 1e-4f) warn(std::format("{} is {:g}; the nearest it can be is {:g}", name, raw, out));
            }
            else if (d->kind == OptKind::Choice && v.is_string())
            {
                const auto c = std::find_if(d->choices.begin(), d->choices.end(), [&](const OptChoice& o)
                { return o.id == v.get_ref<const std::string&>(); });
                if (c == d->choices.end()) warn(name + " can't be '" + v.get<std::string>() + "'");
                else out = static_cast<float>(c - d->choices.begin());
            }
            else warn(name + " has the wrong kind of value");
        }
    }
    m_own = own;
    m_keys = keys;
    m_dirty = false;
    return true;
}

std::string Settings::dump() const
{
    json j = json::object();
    for (size_t i = 0; i < kOptCount; ++i)
    {
        const OptDef& d = kTable[i];
        json& out = j[std::string(d.tab)][std::string(d.key)];
        if (d.kind == OptKind::Toggle) out = m_own[i] > 0.5f;
        else if (d.kind == OptKind::Range) out = tidy(m_own[i]);
        else out = std::string(d.choices[static_cast<size_t>(m_own[i] + 0.5f)].id);
    }
    json keys = json::object(); // only the changed ones, so a new default reaches everyone else
    for (const auto& [id, k] : m_keys.changed()) keys[id] = k;
    j["keys"] = std::move(keys);
    return j.dump(2) + "\n";
}

Settings::Load Settings::load(const std::filesystem::path& file, std::vector<std::string>* warnings)
{
    std::string text;
    {
        std::ifstream f(file, std::ios::binary);
        if (!f) return Load::Missing;
        text.assign(std::istreambuf_iterator<char>(f), {});
    }
    if (parse(text, warnings)) return Load::Ok;
    auto bad = file;
    bad += ".bad";
    std::error_code ec;
    std::filesystem::remove(bad, ec);
    std::filesystem::rename(file, bad, ec);
    return Load::Damaged;
}

bool Settings::save(const std::filesystem::path& file)
{
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    auto tmp = file;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f << dump();
        if (!f.flush()) return false;
    }
    std::filesystem::rename(tmp, file, ec);
    if (ec) return false;
    m_dirty = false;
    return true;
}

} // namespace bq
