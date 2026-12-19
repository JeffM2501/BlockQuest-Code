#pragma once
// The audio output: a raylib AudioStream (stereo float at 48 kHz; raudio/miniaudio converts to the
// device) whose callback asks the AudioEngine to mix. Without a device (none present, --no-audio)
// the client runs silent.
#include "bq/audio/AudioEngine.h"

#include <string>

namespace bq::client
{

class AudioDevice
{
public:
    static constexpr u32 kRate = 48000;

    ~AudioDevice() { close(); }
    // Starts calling engine.mix() from raudio's audio thread. The engine must outlive close().
    bool open(audio::AudioEngine& engine);
    void close();
    bool isOpen() const { return m_open; }
    const std::string& deviceName() const { return m_name; }

private:
    static void callback(void* bufferData, unsigned int frames);

    bool m_open = false;
    bool m_deviceReady = false;
    std::string m_name;
};

} // namespace bq::client
