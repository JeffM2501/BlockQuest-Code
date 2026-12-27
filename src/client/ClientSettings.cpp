// ClientApp, Stage 17 milestone 2: the player's settings (docs/SETTINGS.md). The options, their
// ranges and settings.json are bq::Settings (shared, tested); this file reads the file and the
// command line at the start, applies each option when it changes, and saves. The window is
// ui/SettingsUi.cpp.
#include "ClientApp.h"

#include "bq/core/CommandLine.h"
#include "bq/core/Log.h"

#include <SDL3/SDL.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>

namespace bq::client
{

namespace
{

std::optional<float> numberFlag(const CommandLine& cli, const char* name)
{
    const auto v = cli.get(name);
    if (!v) return std::nullopt;
    try
    {
        if (const float f = std::stof(*v); std::isfinite(f)) return f;
    }
    catch (...)
    {
    }
    BQ_LOG_WARN("settings", "--{} wants a number, not '{}'", name, *v);
    return std::nullopt;
}

} // namespace

void ClientApp::loadSettings()
{
    const bool bench = m_cli.has("bench") || m_cli.has("bench-observe");
    const auto layout = m_assets.paths.cacheRoot / "client" / "ui_layout.json";
    m_settingsFile = m_cli.getOr("settings", "").empty() ? m_assets.paths.cacheRoot / "client" / "settings.json" : std::filesystem::path(m_cli.getOr("settings", ""));
    // Benchmarks and the offline screenshots look the same whoever runs them.
    if (bench || m_cli.has("ui-screenshot")) m_settingsFile.clear();
    else
    {
        std::vector<std::string> warnings;
        switch (m_settings.load(m_settingsFile, &warnings))
        {
            case Settings::Load::Ok: break;
            case Settings::Load::Damaged:
                BQ_LOG_WARN("settings", "{} can't be read: using the defaults (the old file is kept as {}.bad)", m_settingsFile.generic_string(),
                    m_settingsFile.filename().generic_string());
                break;
            case Settings::Load::Missing:
                // Before Stage 17 these two were kept with the windows' places.
                if (std::ifstream f(layout); f && !m_cli.has("settings"))
                    if (const auto j = nlohmann::json::parse(f, nullptr, false); j.is_object())
                    {
                        if (j.contains("auto_loot") && j["auto_loot"].is_boolean()) m_settings.set(Opt::AutoLoot, j["auto_loot"].get<bool>() ? 1.0f : 0.0f);
                        if (j.contains("scale") && j["scale"].is_number())
                        {
                            const auto choices = optionDef(Opt::UiScale).choices;
                            size_t best = 1;
                            for (size_t i = 1; i < choices.size(); ++i) // 0 is Automatic
                                if (std::abs(choices[i].value - j["scale"].get<float>()) < std::abs(choices[best].value - j["scale"].get<float>())) best = i;
                            m_settings.set(Opt::UiScale, static_cast<float>(best));
                        }
                    }
                break;
        }
        for (const auto& w : warnings) BQ_LOG_WARN("settings", "{}: {}", m_settingsFile.generic_string(), w);
    }

    // The command line wins for this run, and is never saved.
    const std::pair<const char*, Opt> volumes[] = {{"volume", Opt::MasterVolume}, {"music-volume", Opt::MusicVolume}, {"sfx-volume", Opt::EffectsVolume}};
    for (const auto& [flag, opt] : volumes)
        if (const auto v = numberFlag(m_cli, flag)) m_settings.hold(opt, std::clamp(*v, 0.0f, 1.0f));
    if (const auto v = numberFlag(m_cli, "view-radius")) m_settings.hold(Opt::ViewDistance, std::clamp(std::round(*v), 3.0f, 24.0f));
    if (const auto v = numberFlag(m_cli, "ui-scale")) m_uiScaleFlag = std::clamp(*v, 0.5f, 3.0f);
    if (bench || m_cli.has("no-vsync") || m_cli.has("uncapped"))
    {
        m_settings.hold(Opt::Vsync, 0.0f);
        m_settings.hold(Opt::FrameLimit, 0.0f);
    }
    if (m_cli.has("first-person") || bench) m_settings.hold(Opt::FirstPerson, 1.0f); // benchmarks fly a first-person camera
    else if (m_cli.has("third-person")) m_settings.hold(Opt::FirstPerson, 0.0f);
    if (m_cli.has("hide-overlay")) m_settings.hold(Opt::StatsStrip, 0.0f);
    if (m_cli.has("hidden") || m_cli.has("width") || m_cli.has("height") || bench) m_settings.hold(Opt::WindowMode, 0.0f);
    if (const auto q = m_cli.get("particles"))
    {
        const auto choices = optionDef(Opt::Particles).choices;
        const auto it = std::find_if(choices.begin(), choices.end(), [&](const OptChoice& c)
        { return c.id == *q; });
        if (it != choices.end()) m_settings.hold(Opt::Particles, static_cast<float>(it - choices.begin()));
        else BQ_LOG_WARN("settings", "--particles wants off, low, medium or high, not '{}'", *q);
    }
}

void ClientApp::applyAllSettings()
{
    for (const auto& d : optionTable()) applyOption(d.opt);
}

namespace
{

// What is printed on a key here: the ones with a sign or a letter follow the keyboard's layout.
std::string localKeyName(u16 key)
{
    const bool printed = (key >= 4 && key <= 39) || (key >= 45 && key <= 56) || key == 100;
    if (printed)
        if (const char* n = SDL_GetKeyName(SDL_GetKeyFromScancode(static_cast<SDL_Scancode>(key), SDL_KMOD_NONE, false)); n && *n) return n;
    return keyName(key);
}

} // namespace

std::string ClientApp::keyText(std::string_view text) const { return expandKeys(text, m_settings.keys(), localKeyName); }

void ClientApp::keysChanged()
{
    ++m_keysVersion;
    for (int i = 0; i < kBarKeyCount; ++i)
        m_barKeys[static_cast<size_t>(i)] = shortBindName(m_settings.keys().first(static_cast<KeyAction>(static_cast<int>(KeyAction::Bar1) + i)), localKeyName);
    m_ui.setKeyText([keys = m_settings.keys()](std::string_view s)
    { return expandKeys(s, keys, localKeyName); });
}

std::string ClientApp::keyLabel(KeyBind b) const { return bindName(b, localKeyName); }

// The Keys tab waits for a key: Esc leaves things as they were, and so does a click.
bool ClientApp::captureKeyEvent(const SDL_Event& ev)
{
    if (!m_keyCapture) return false;
    const bool held = keyActionDef(m_keyCapture->action).held;
    switch (ev.type)
    {
        case SDL_EVENT_WINDOW_FOCUS_LOST: m_keyCapture.reset(); return false;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (ev.button.button == SDL_BUTTON_LEFT || ev.button.button == SDL_BUTTON_RIGHT)
            {
                m_keyCapture.reset();
                return false;
            }
            bindKey({static_cast<u16>(kMouseKeys + ev.button.button), 0});
            return true;
        case SDL_EVENT_KEY_DOWN:
        {
            const auto key = static_cast<u16>(ev.key.scancode);
            if (ev.key.repeat) return true;
            if (ev.key.key == SDLK_ESCAPE) m_keyCapture.reset();
            else if (isModifierKey(key) && !held) m_keyCapture->modifier = key; // alone, or the start of Shift+P: its release tells
            else
            {
                const SDL_Keymod m = ev.key.mod;
                bindKey({key, static_cast<u8>(((m & SDL_KMOD_SHIFT) ? kModShift : 0) | ((m & SDL_KMOD_CTRL) ? kModCtrl : 0) | ((m & SDL_KMOD_ALT) ? kModAlt : 0))});
            }
            return true;
        }
        case SDL_EVENT_KEY_UP:
            if (m_keyCapture->modifier && m_keyCapture->modifier == static_cast<u16>(ev.key.scancode)) bindKey({m_keyCapture->modifier, 0});
            return true;
        default: return false;
    }
}

void ClientApp::bindKey(KeyBind b)
{
    if (!canBindKey(b.key))
    {
        m_keyNote = "That key can't be used. Press another, or Esc.";
        return;
    }
    const auto [action, slot, modifier] = *m_keyCapture;
    m_keyCapture.reset();
    KeyBinds keys = m_settings.keys();
    const auto lost = keys.set(action, slot, b);
    m_keyNote = std::format("{}: {}.", keyActionDef(action).label, keyLabel(keys.get(action, slot)));
    if (lost)
    {
        const std::string left = keys.names(*lost, localKeyName);
        m_keyNote += std::format(" It was the key for \"{}\", which {}.", keyActionDef(*lost).label, left.empty() ? "now has none" : "still has " + left);
    }
    setKeys(keys);
}

void ClientApp::setKeys(const KeyBinds& k)
{
    m_settings.setKeys(k);
    keysChanged();
    m_saveSettingsAt = m_frameTime + 1.0;
}

// Puts one option into force. The ones missing here are read where they are used.
void ClientApp::applyOption(Opt o)
{
    const float v = m_settings.get(o);
    switch (o)
    {
        case Opt::MasterVolume:
        case Opt::MusicVolume:
        case Opt::EffectsVolume:
        case Opt::MuteInBackground: applyVolumes(); break;
        case Opt::WindowMode: applyWindowMode(); break;
        case Opt::Vsync:
            if (m_renderer.vsync() != m_settings.on(o)) m_renderer.setVsync(m_settings.on(o));
            break;
        case Opt::ViewDistance:
            if (m_world) m_world->setViewRadius(static_cast<i32>(v));
            break; // the server hears of it in updateSettings
        case Opt::Fov: m_fov = v; break;
        case Opt::Particles:
            if (m_vfxQuality != m_settings.index(o)) setVfxQuality(m_settings.index(o));
            break;
        case Opt::Brightness: m_renderer.setBrightness(v); break;
        case Opt::FirstPerson: m_thirdPerson = !m_settings.on(o); break;
        case Opt::CameraDistance: m_camDistance = v; break;
        case Opt::ChatText: m_uiCache.chatLines = ~size_t(0); break; // the chat's lines are made again
        default: break;
    }
}

void ClientApp::applyWindowMode()
{
    if (!m_window) return;
    const int mode = m_settings.index(Opt::WindowMode);
    if (mode == m_windowMode) return;
    m_windowMode = mode;
    if (mode == 0)
    {
        SDL_SetWindowFullscreen(m_window, false);
        return;
    }
    // Without a display mode SDL's full screen is a borderless window over the whole screen; with
    // the desktop's own mode the window has the screen to itself, and nothing changes resolution.
    const SDL_DisplayMode* desktop = mode == 2 ? SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(m_window)) : nullptr;
    if (!SDL_SetWindowFullscreenMode(m_window, desktop) || !SDL_SetWindowFullscreen(m_window, true))
    {
        BQ_LOG_WARN("settings", "full screen isn't available: {}", SDL_GetError());
        SDL_SetWindowFullscreen(m_window, false);
        m_windowMode = 0;
        m_settings.set(Opt::WindowMode, 0.0f);
    }
}

void ClientApp::setOption(Opt o, float v)
{
    if (o == Opt::UiScale) m_uiScaleFlag = 0.0f; // the player's own choice ends the flag's hold
    if (m_settings.set(o, v))
    {
        applyOption(o);
        if (o == Opt::Hints && m_settings.on(o)) // switched on again: from the start
        {
            m_hints.setSeen({});
            saveHints();
        }
    }
    m_saveSettingsAt = m_frameTime + 1.0; // once the slider rests
}

void ClientApp::updateSettings(double t)
{
    if (m_settings.dirty() && t >= m_saveSettingsAt) saveSettings();
    // The server sends the land within the view distance: tell it a new one once the slider rests.
    if (m_online && m_world && m_world->viewRadius() != m_streamRadiusTold && t >= m_saveSettingsAt)
    {
        m_streamRadiusTold = m_world->viewRadius();
        sendAction(net::ActionKind::ViewDistance, {m_streamRadiusTold});
    }
}

void ClientApp::saveSettings()
{
    if (m_settingsFile.empty() || !m_settings.dirty()) return;
    if (m_settings.save(m_settingsFile)) return;
    if (!m_settingsUnwritable) BQ_LOG_WARN("settings", "couldn't write {}", m_settingsFile.generic_string());
    m_settingsUnwritable = true; // said once; tried again at the next change and at exit
    m_saveSettingsAt = m_frameTime + 30.0;
}

// Red for enemies and green for allies, or orange and blue for players who can't tell those apart.
u32 ClientApp::teamColour(bool enemy, u32 standard) const
{
    if (m_settings.index(Opt::TeamColours) == 0) return standard;
    return enemy ? 0xE8730CFFu : 0x56B4E9FFu;
}

} // namespace bq::client
