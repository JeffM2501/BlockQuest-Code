// Audio in the client (docs/AUDIO.md): the sound manager, the output device, the listener, the
// music zones, animation sound events and the F3 audio panel.
#include "ClientApp.h"

#include "bq/core/Log.h"
#include "bq/worldgen/WorldPreview.h"

#include <imgui.h>

#include <glm/geometric.hpp>

#include <algorithm>
#include <format>

namespace bq::client
{
namespace
{

constexpr float kStampQueryRadius = 384.0f; // POIs this close count for stamp zones
constexpr float kStampRequery = 48.0f;      // re-list them after moving this far

float volumeFlag(const CommandLine& cli, const char* name, float def)
{
    if (auto v = cli.get(name))
    {
        try
        {
            return std::clamp(std::stof(*v), 0.0f, 1.0f);
        }
        catch (...)
        {
            BQ_LOG_WARN("audio", "--{} wants a number 0..1, not '{}'", name, *v);
        }
    }
    return def;
}

} // namespace

void ClientApp::initAudio()
{
    if (m_cli.has("no-audio") || m_bench.active)
    {
        BQ_LOG_INFO("audio", "audio off ({})", m_bench.active ? "benchmark" : "--no-audio");
        return;
    }
    m_audio = std::make_unique<audio::AudioEngine>(m_assets.vfs, AudioDevice::kRate);
    m_audio->load();
    applyVolumes();
    if (m_cli.has("no-music")) m_audio->setZonesEnabled(false);
    if (!m_audioDevice.open(*m_audio))
    {
        m_audio.reset(); // nothing would ever mix: run silent
        return;
    }
    m_ui.onActivate = [this](const ui::Node&)
    { sfx("ui.click"); };
#if !defined(BQ_SHIPPING)
    m_audioWatch = std::make_unique<vfs::FileWatcher>(m_assets.vfs);
    m_audioWatch->watchDirectory("assets:/audio", ".json");
    m_audioWatch->watchDirectory("assets:/audio", ".wav");
    m_audioWatch->watchDirectory("assets:/audio", ".ogg");
    m_audioWatch->startBackground();
#endif
}

// The player's volumes (docs/SETTINGS.md). Effects is every bus but the music's; --ui-volume and
// --ambient-volume turn their own bus down further.
void ClientApp::applyVolumes()
{
    if (!m_audio) return;
    const float effects = m_settings.get(Opt::EffectsVolume);
    m_audio->setMasterVolume(!m_focused && m_settings.on(Opt::MuteInBackground) ? 0.0f : m_settings.get(Opt::MasterVolume));
    m_audio->setBusVolume(audio::Bus::Music, m_settings.get(Opt::MusicVolume));
    m_audio->setBusVolume(audio::Bus::Sfx, effects);
    m_audio->setBusVolume(audio::Bus::Ui, effects * volumeFlag(m_cli, "ui-volume", 1.0f));
    m_audio->setBusVolume(audio::Bus::Ambient, effects * volumeFlag(m_cli, "ambient-volume", 1.0f));
}

void ClientApp::shutdownAudio()
{
    m_audioWatch.reset();
    if (m_audio)
    {
        const auto s = m_audio->stats().mixer;
        BQ_LOG_INFO("audio", "stopping: {} voices, {} stolen, {} stream underruns", s.voices, s.stolen, s.underruns);
    }
    m_audioDevice.close(); // stops the callback before the engine goes
    m_audio.reset();
    m_ui.onActivate = nullptr;
}

void ClientApp::sfx(std::string_view event, const glm::vec3* at, float volume)
{
    if (m_audio) m_audio->post(event, at, volume);
}

void ClientApp::playAnimEvents(const std::vector<model::Animator::Fired>& events, const glm::vec3& at)
{
    for (const auto& f : events)
    {
        if (!f.event) continue;
        const model::ClipEvent& e = *f.event;
        vfxAnimEvent(e, at); // vfx:<id> also draws the effect "vfx.<id>" (docs/VFX.md)
        if (!m_audio) continue;
        if (e.name == "sfx") m_audio->post(e.tag, at);
        else if (e.name == "vfx") m_audio->post("vfx." + e.tag, at);
        else m_audio->post("anim." + e.name, at);
    }
}

void ClientApp::updateAudio(double now)
{
    if (!m_audio) return;
    if (m_audioWatch && now >= m_nextAudioPoll)
    {
        m_nextAudioPoll = now + 0.5;
        if (!m_audioWatch->poll().empty())
        {
            BQ_LOG_INFO("audio", "audio files changed: reloading");
            m_audio->load();
        }
    }
    m_audio->update(now);
    // The listener hears from the player's head, facing where the camera looks (so third person
    // pans with the view but doesn't make your own footsteps distant).
    m_audio->setListener(eyePosition(), viewForward());

    audio::ZoneContext ctx;
    ctx.position = m_player.position;
    const DungeonGenerator* dungeon = m_world ? m_world->dungeon() : nullptr;
    ctx.inDungeon = dungeon != nullptr;
    if (dungeon) ctx.dungeonId = dungeon->def().id;
    if (!dungeon && m_world)
    {
        const glm::vec2 here(m_player.position.x, m_player.position.z);
        if (glm::distance(here, m_audioStampsAt) > kStampRequery || m_audioWorldResets != m_world->resets())
        {
            m_audioStampsAt = here;
            m_audioWorldResets = m_world->resets();
            m_audioPlacements = placementsAround(m_world->generator(), static_cast<i32>(here.x), static_cast<i32>(here.y), static_cast<i32>(kStampQueryRadius));
            m_audioStamps.clear();
            for (const auto& p : m_audioPlacements)
                if (p.stamp)
                    m_audioStamps.push_back({p.stamp->meta.id, static_cast<float>(p.minX), static_cast<float>(p.minZ),
                        static_cast<float>(p.minX + p.sizeX), static_cast<float>(p.minZ + p.sizeZ)});
        }
        ctx.stamps = m_audioStamps;
    }
    else
    {
        m_audioStampsAt = glm::vec2(1e9f); // list again on the way out
    }
    m_audio->updateZones(ctx);
}

void ClientApp::drawAudioDebug()
{
    if (!ImGui::CollapsingHeader("Audio")) return;
    if (!m_audio)
    {
        ImGui::TextDisabled("audio off (--no-audio, a benchmark, or no output device)");
        return;
    }
    const audio::AudioStats s = m_audio->stats();
    ImGui::Text("Device: %s", m_audioDevice.deviceName().c_str());
    ImGui::Text("Voices %u (%u streams)  peak %.2f  stolen %u  underruns %u", s.mixer.voices, s.mixer.streams, s.mixer.peak, s.mixer.stolen, s.mixer.underruns);
    ImGui::Text("%zu events, %zu sounds (%.1f MB), %zu zones", s.events, s.sounds, static_cast<double>(s.soundBytes) / (1024.0 * 1024.0), s.zones);
    ImGui::Text("Zone: %s", s.zone.empty() ? "(none)" : s.zone.c_str());
    ImGui::Text("Music: %s  gain %.2f  (%zu fading out)", s.music.empty() ? "(silence)" : s.music.c_str(), s.musicGain, s.fadingTracks);

    float master = m_audio->masterVolume();
    if (ImGui::SliderFloat("Master", &master, 0.0f, 1.0f)) m_audio->setMasterVolume(master);
    for (u8 b = 0; b < static_cast<u8>(audio::Bus::Count); ++b)
    {
        const auto bus = static_cast<audio::Bus>(b);
        float v = m_audio->busVolume(bus);
        if (ImGui::SliderFloat(audio::busName(bus), &v, 0.0f, 1.0f)) m_audio->setBusVolume(bus, v);
    }
    if (ImGui::Button("Reload audio")) m_audio->load();
    if (ImGui::TreeNode("Zones"))
    {
        const auto& zones = m_audio->defs().zones;
        for (size_t i = 0; i < zones.size(); ++i)
        {
            const auto& z = zones[i];
            ImGui::BulletText("%s%s  prio %d  %s", z.id.c_str(), m_audio->zones().inside(i) ? "  [inside]" : "", z.priority,
                z.music.empty() ? "(silence)" : z.music.c_str());
        }
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Events"))
    {
        for (const auto& [id, e] : m_audio->defs().events)
        {
            if (ImGui::SmallButton(std::format("Play##{}", id).c_str()))
            {
                const glm::vec3 front = eyePosition() + viewForward() * 4.0f;
                m_audio->post(id, &front);
            }
            ImGui::SameLine();
            ImGui::Text("%s  (%zu sound%s, %s%s)", id.c_str(), e.sounds.size(), e.sounds.size() == 1 ? "" : "s", audio::busName(e.bus), e.spatial ? ", 3D" : "");
        }
        ImGui::TreePop();
    }
}

} // namespace bq::client
