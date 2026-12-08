#pragma once
// The software mixer: voices playing decoded sounds or streams, mixed to interleaved stereo float
// at the output rate. Thread model: the game thread starts, stops and moves voices; the audio
// thread calls mix(). One mutex guards the voice list (held briefly by both sides).
//
// Every voice belongs to a bus (music, sfx, ui, ambient) whose gain the settings control, under a
// master gain. A voice's own gain fades linearly (fade in, fade out, crossfades); spatial voices
// are attenuated by distance from the listener and panned left / right.
#include "bq/audio/AudioDecoder.h"

#include <glm/vec3.hpp>

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

namespace bq::audio
{

enum class Bus : u8 { Music, Sfx, Ui, Ambient, Count };
const char* busName(Bus b);
bool parseBus(std::string_view s, Bus& out);

// Decoded frames flowing from a decoder (the streaming thread) to a voice (the audio thread):
// a ring of interleaved floats at the source's rate, single producer and single consumer.
class StreamBuffer
{
public:
    StreamBuffer(u32 sampleRate, u16 channels, size_t capacityFrames);
    u32 sampleRate() const { return m_rate; }
    u16 channels() const { return m_channels; }
    size_t capacityFrames() const { return m_capacity; }
    size_t availableFrames() const;
    size_t freeFrames() const { return m_capacity - availableFrames(); }
    // Producer: copies up to `frames` frames in; returns how many fit.
    size_t write(const float* src, size_t frames);
    // Consumer: copies up to `frames` frames out; returns how many there were.
    size_t read(float* dst, size_t frames);
    // The producer has nothing more to give (a stream that doesn't loop reached its end).
    void finish() { m_finished = true; }
    bool finished() const { return m_finished; }

private:
    u32 m_rate;
    u16 m_channels;
    size_t m_capacity;
    std::vector<float> m_ring;
    mutable std::mutex m_mutex;
    size_t m_readPos = 0, m_count = 0;
    std::atomic<bool> m_finished{false};
};

using VoiceId = u32; // 0 = none

struct VoiceParams
{
    Bus bus = Bus::Sfx;
    float gain = 1.0f;
    float pitch = 1.0f;      // playback rate multiplier
    bool loop = false;       // buffers only (a stream loops in its decoder)
    bool spatial = false;
    glm::vec3 position{0.0f};
    float minDistance = 2.0f;  // full volume inside this
    float maxDistance = 32.0f; // silent beyond this
    float fadeIn = 0.0f;       // seconds from silence to `gain`
};

struct MixerStats
{
    u32 voices = 0, streams = 0;
    u32 stolen = 0;     // voices stopped early to make room
    u32 underruns = 0;  // mix calls where a stream had too few frames
    float peak = 0.0f;  // the loudest output sample of the last mix
};

class Mixer
{
public:
    static constexpr size_t kMaxVoices = 64;

    explicit Mixer(u32 outputRate = 48000);
    u32 outputRate() const { return m_rate; }

    VoiceId play(std::shared_ptr<const SoundBuffer> sound, const VoiceParams& p);
    VoiceId playStream(std::shared_ptr<StreamBuffer> stream, const VoiceParams& p);
    // Fades the voice out over `fade` seconds (0 = at once) and frees it.
    void stop(VoiceId v, float fade = 0.0f);
    void stopAll(Bus bus, float fade = 0.0f);
    // Fades the voice's gain to `gain` over `seconds` (a voice that was stopping keeps playing).
    void fadeTo(VoiceId v, float gain, float seconds);
    void setPosition(VoiceId v, const glm::vec3& pos);
    bool playing(VoiceId v) const;
    // The voice's current fade gain (tests, the debug window); 0 when it isn't playing.
    float currentGain(VoiceId v) const;

    void setMasterGain(float g);
    void setBusGain(Bus b, float g);
    float busGain(Bus b) const;
    float masterGain() const;
    // The listener: position, and the horizontal facing for panning.
    void setListener(const glm::vec3& pos, const glm::vec3& forward);

    // Audio thread: mixes `frames` stereo frames into `out` (overwrites it).
    void mix(float* out, size_t frames);
    MixerStats stats() const;

private:
    struct Voice
    {
        VoiceId id = 0;
        std::shared_ptr<const SoundBuffer> buffer;
        std::shared_ptr<StreamBuffer> stream;
        std::vector<float> carry; // stream frames read but not yet passed (resampling look-ahead)
        double pos = 0.0;         // in source frames (streams: relative to carry[0])
        VoiceParams p;
        float fade = 0.0f, fadeTarget = 1.0f, fadeStep = 0.0f; // per output frame
        bool stopAtTarget = false;
        float lastL = -1.0f, lastR = -1.0f; // spatial gains at the end of the last mix (-1 = none yet)
    };
    Voice* find(VoiceId v);
    const Voice* find(VoiceId v) const;
    VoiceId start(Voice&& v);
    void setFade(Voice& v, float target, float seconds) const;
    void spatialGains(const Voice& v, float& l, float& r) const;
    // Mixes one voice; false when it finished.
    bool mixVoice(Voice& v, float* out, size_t frames, float busGain);

    u32 m_rate;
    mutable std::mutex m_mutex;
    std::vector<Voice> m_voices;
    u32 m_nextId = 1;
    float m_master = 1.0f;
    std::array<float, static_cast<size_t>(Bus::Count)> m_bus{};
    glm::vec3 m_listenerPos{0.0f}, m_listenerRight{1.0f, 0.0f, 0.0f};
    MixerStats m_stats;
};

} // namespace bq::audio
