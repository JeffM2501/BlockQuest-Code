#pragma once
// The player's settings (Stage 17 milestone 2, docs/SETTINGS.md): one table of options that drives
// settings.json, the settings window and the command-line flags. Everything here is free of SDL and
// the GPU; the client applies the values (src/client/ClientSettings.cpp).
#include "bq/core/Types.h"
#include "bq/game/KeyBinds.h"

#include <array>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bq
{

enum class Opt : u8
{
    // Sound
    MasterVolume,
    MusicVolume,
    EffectsVolume,
    MuteInBackground,
    // Display
    WindowMode,
    Vsync,
    FrameLimit,
    ViewDistance,
    Fov,
    Particles,
    Brightness,
    // Controls
    MouseSensitivity,
    InvertY,
    FirstPerson,
    CameraDistance,
    // Interface
    UiScale,
    ChatText,
    StatsStrip,
    DamageNumbers,
    AutoLoot,
    Hints,
    // Accessibility
    TeamColours,
    ReduceFlashing,
    ToggleBlock,
    ToggleSprint,
    Count
};
inline constexpr size_t kOptCount = static_cast<size_t>(Opt::Count);

enum class OptKind : u8
{
    Toggle, // 0 or 1
    Range,  // min..max in steps
    Choice, // an index into `choices`
};

struct OptChoice
{
    std::string_view id;    // in settings.json
    std::string_view label; // in the window
    float value = 0.0f;     // what it stands for (frames a second, a scale), where that is a number
};

struct OptDef
{
    Opt opt;
    std::string_view tab, key; // where it is in settings.json: {tab: {key: value}}
    std::string_view label, help;
    OptKind kind = OptKind::Toggle;
    float def = 0.0f, min = 0.0f, max = 1.0f, step = 1.0f;
    std::span<const OptChoice> choices;
    std::string_view unit; // "%" (the value is a fraction), "x", " m" (view distance: columns shown as metres)...
};

std::span<const OptDef> optionTable(); // in the window's order, kOptCount long, indexed by Opt
const OptDef& optionDef(Opt o);

struct SettingsTab
{
    std::string_view id, label;
};
std::span<const SettingsTab> settingsTabs();

class Settings
{
public:
    Settings();

    // The value in force: a flag's for this run, else the player's.
    float get(Opt o) const;
    bool on(Opt o) const { return get(o) > 0.5f; }
    int index(Opt o) const { return static_cast<int>(get(o) + 0.5f); } // choices
    float choiceValue(Opt o) const;                                    // the number a choice stands for
    std::string text(Opt o) const;                                     // "70%", "Borderless", "On"

    // The player changed it: clamped and rounded to a step. Ends a flag's hold on it. True if the
    // value in force changed.
    bool set(Opt o, float v);
    // A command-line flag: in force for this run, never saved. Not limited to the option's range
    // (tests and benchmarks go further).
    void hold(Opt o, float v);
    bool held(Opt o) const { return m_held[static_cast<size_t>(o)].has_value(); }
    void resetTab(std::string_view tab); // to the defaults
    const KeyBinds& keys() const { return m_keys; }
    void setKeys(const KeyBinds& k);
    // The player's own values differ from what was last loaded or saved.
    bool dirty() const { return m_dirty; }

    // settings.json. Missing options keep their defaults; unknown ones and wrong types are reported
    // and skipped, numbers out of range are brought into it. False: not JSON (nothing changes).
    bool parse(const std::string& json, std::vector<std::string>* warnings = nullptr);
    std::string dump() const;

    enum class Load : u8
    {
        Ok,
        Missing, // no file: the defaults
        Damaged, // unreadable: the defaults, and the file kept beside it as <name>.bad
    };
    Load load(const std::filesystem::path& file, std::vector<std::string>* warnings = nullptr);
    // Written to a temporary file first, so a crash never leaves half a file.
    bool save(const std::filesystem::path& file);

private:
    std::array<float, kOptCount> m_own{};
    std::array<std::optional<float>, kOptCount> m_held{};
    KeyBinds m_keys; // the "keys" tab, which has no options
    bool m_dirty = false;
};

} // namespace bq
