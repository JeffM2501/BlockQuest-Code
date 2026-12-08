#pragma once
// The audio output: an SDL3 playback stream (stereo float at 48 kHz; SDL converts to the device)
// whose callback asks the AudioEngine to mix. Without a device (none present, --no-audio) the
// client runs silent.
#include "bq/audio/AudioEngine.h"

struct SDL_AudioStream;

namespace bq::client
{

class AudioDevice
{
public:
    static constexpr u32 kRate = 48000;

    ~AudioDevice() { close(); }
    // Starts calling engine.mix() from SDL's audio thread. The engine must outlive close().
    bool open(audio::AudioEngine& engine);
    void close();
    bool isOpen() const { return m_stream != nullptr; }
    const std::string& deviceName() const { return m_name; }

private:
    static void callback(void* self, SDL_AudioStream* stream, int additional, int total);

    SDL_AudioStream* m_stream = nullptr;
    audio::AudioEngine* m_engine = nullptr;
    std::vector<float> m_buffer;
    bool m_subsystem = false;
    std::string m_name;
};

} // namespace bq::client
