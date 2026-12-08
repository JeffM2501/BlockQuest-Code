#pragma once
// The sound manager: loads the audio definitions, decodes every event's sound files into memory,
// plays sound events (2D or positioned in the world), streams music from disk with crossfades,
// and picks the music from the music zones the player is in.
//
// It has no audio device: the client opens one and calls mix() from its audio callback, and
// tests call mix() directly. Thread model: everything but mix() runs on the game thread; mix()
// runs on the audio thread; a streaming thread decodes music ahead into each stream's buffer.
#include "bq/audio/AudioDefs.h"
#include "bq/audio/Mixer.h"
#include "bq/audio/MusicZones.h"

#include <condition_variable>
#include <random>
#include <set>
#include <thread>
#include <unordered_map>

namespace bq::audio
{

struct AudioStats
{
    MixerStats mixer;
    size_t events = 0, zones = 0, sounds = 0;
    size_t soundBytes = 0;     // decoded sound memory
    std::string zone;          // the winning music zone ("" = none)
    std::string music;         // the track playing or fading in ("" = none)
    float musicGain = 0.0f;    // its current gain
    size_t fadingTracks = 0;   // tracks still fading out
    size_t streams = 0;        // open music streams
};

class AudioEngine
{
public:
    static constexpr float kStreamSeconds = 2.0f; // decoded music kept ahead of playback

    // `vfs` must outlive the engine.
    AudioEngine(const vfs::Vfs& vfs, u32 outputRate = 48000);
    ~AudioEngine();
    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    // Reads assets:/audio/{events,zones} and decodes every sound an event names. Problems are
    // logged and returned; whatever loaded still plays. Call again to hot-reload.
    std::vector<std::string> load();

    // ---- sound events
    // Plays the event (one of its sounds, at its volume and pitch); `at` places a spatial event
    // in the world (without it a spatial event plays at the listener). 0 when the event doesn't
    // exist, is cooling down, is at its instance limit, or its sound didn't load.
    VoiceId post(std::string_view event, const glm::vec3* at = nullptr, float volume = 1.0f);
    VoiceId post(std::string_view event, const glm::vec3& at, float volume = 1.0f) { return post(event, &at, volume); }
    // A sound file directly (decoded and cached on first use).
    VoiceId playSound(const std::string& path, const VoiceParams& p);
    void stop(VoiceId v, float fade = 0.0f) { m_mixer.stop(v, fade); }
    bool hasEvent(std::string_view event) const { return m_defs.event(event) != nullptr; }
    std::shared_ptr<const SoundBuffer> sound(const std::string& path);

    // ---- music
    // Crossfades to `path` (a streamed file; "" = silence): the current track fades out over its
    // own fadeOut, the new one fades in over `fadeIn` and later fades out over `fadeOut`. Asking
    // for the track already playing only changes its volume; a track still fading out is brought
    // back where it is instead of restarting.
    void playMusic(const std::string& path, float volume = 1.0f, float fadeIn = 2.0f, float fadeOut = 3.0f, bool loop = true);
    // Picks the music from the zones (each frame). Changing zone crossfades.
    void updateZones(const ZoneContext& ctx);
    // Music zones off (--no-music): the current track fades out and zones are ignored.
    void setZonesEnabled(bool on);

    // ---- per frame
    void setListener(const glm::vec3& pos, const glm::vec3& forward)
    {
        m_listener = pos;
        m_mixer.setListener(pos, forward);
    }
    void update(double now);

    // ---- volume (0..1, the settings)
    void setMasterVolume(float v) { m_mixer.setMasterGain(v); }
    void setBusVolume(Bus b, float v) { m_mixer.setBusGain(b, v); }
    float masterVolume() const { return m_mixer.masterGain(); }
    float busVolume(Bus b) const { return m_mixer.busGain(b); }

    // Audio thread.
    void mix(float* out, size_t frames) { m_mixer.mix(out, frames); }

    const AudioDefs& defs() const { return m_defs; }
    const MusicZoneTracker& zones() const { return m_tracker; }
    Mixer& mixer() { return m_mixer; }
    AudioStats stats() const;
    // Waits until every open stream has filled its buffer (tests).
    void fillStreamsNow();

private:
    struct MusicStream
    {
        std::unique_ptr<AudioDecoder> decoder;
        std::shared_ptr<StreamBuffer> buffer;
        std::vector<float> scratch;
        bool loop = true;
    };
    struct MusicTrack
    {
        std::string path;
        VoiceId voice = 0;
        std::shared_ptr<MusicStream> stream;
        float volume = 1.0f, fadeOut = 3.0f;
    };
    std::shared_ptr<MusicStream> openStream(const std::string& path, bool loop);
    static void fill(MusicStream& s);
    void streamLoop();
    void applyZone(int zone);

    const vfs::Vfs& m_vfs;
    Mixer m_mixer;
    AudioDefs m_defs;
    std::unordered_map<std::string, std::shared_ptr<const SoundBuffer>> m_sounds;
    std::set<std::string, std::less<>> m_failed, m_warned;
    std::unordered_map<std::string, std::vector<VoiceId>> m_instances;
    std::unordered_map<std::string, double> m_lastPlayed;
    std::unordered_map<std::string, size_t> m_lastPick;
    std::mt19937 m_rng{0xB10C};
    double m_now = 0.0;
    glm::vec3 m_listener{0.0f};

    MusicZoneTracker m_tracker;
    int m_zone = -2; // -2 = not evaluated yet
    bool m_zonesEnabled = true;
    std::optional<MusicTrack> m_music;
    std::vector<MusicTrack> m_fading;

    // Streaming thread.
    std::thread m_thread;
    mutable std::mutex m_streamMutex;
    std::condition_variable m_wake;
    bool m_quit = false;
    std::vector<std::shared_ptr<MusicStream>> m_streams;
};

} // namespace bq::audio
