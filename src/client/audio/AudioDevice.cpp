#include "audio/AudioDevice.h"

#include "bq/core/Log.h"

#include <raylib.h>

namespace bq::client
{

namespace
{
// RAYLIB-GAP: SetAudioStreamCallback has no userdata pointer, so we keep a process-wide pointer.
audio::AudioEngine* g_audioEngine = nullptr;
AudioStream g_audioStream{};
} // namespace

bool AudioDevice::open(audio::AudioEngine& engine)
{
    close();
    InitAudioDevice();
    if (!IsAudioDeviceReady())
    {
        BQ_LOG_WARN("audio", "no audio (raylib InitAudioDevice failed)");
        return false;
    }
    m_deviceReady = true;
    g_audioEngine = &engine;
    SetAudioStreamBufferSizeDefault(1024);
    g_audioStream = LoadAudioStream(kRate, 32, 2);
    if (g_audioStream.buffer == nullptr)
    {
        BQ_LOG_WARN("audio", "no audio stream (LoadAudioStream failed)");
        close();
        return false;
    }
    SetAudioStreamCallback(g_audioStream, &AudioDevice::callback);
    PlayAudioStream(g_audioStream);
    m_open = true;
    m_name = "raudio default";
    BQ_LOG_INFO("audio", "output: {} (mixing at {} Hz stereo float)", m_name, kRate);
    return true;
}

void AudioDevice::close()
{
    if (m_open)
    {
        StopAudioStream(g_audioStream);
        UnloadAudioStream(g_audioStream);
        g_audioStream = {};
        m_open = false;
    }
    g_audioEngine = nullptr;
    if (m_deviceReady)
    {
        CloseAudioDevice();
        m_deviceReady = false;
    }
}

void AudioDevice::callback(void* bufferData, unsigned int frames)
{
    if (!g_audioEngine || frames == 0) return;
    g_audioEngine->mix(static_cast<float*>(bufferData), static_cast<size_t>(frames));
}

} // namespace bq::client
