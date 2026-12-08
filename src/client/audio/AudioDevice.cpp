#include "audio/AudioDevice.h"

#include "bq/core/Log.h"

#include <SDL3/SDL.h>

namespace bq::client
{

bool AudioDevice::open(audio::AudioEngine& engine)
{
    close();
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
    {
        BQ_LOG_WARN("audio", "no audio (SDL audio failed: {})", SDL_GetError());
        return false;
    }
    m_subsystem = true;
    m_engine = &engine;
    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_F32;
    spec.channels = 2;
    spec.freq = static_cast<int>(kRate);
    m_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &AudioDevice::callback, this);
    if (!m_stream)
    {
        BQ_LOG_WARN("audio", "no audio device ({})", SDL_GetError());
        close();
        return false;
    }
    const SDL_AudioDeviceID dev = SDL_GetAudioStreamDevice(m_stream);
    const char* name = SDL_GetAudioDeviceName(dev);
    m_name = name ? name : "default";
    SDL_AudioSpec devSpec{};
    int frames = 0;
    SDL_GetAudioDeviceFormat(dev, &devSpec, &frames);
    BQ_LOG_INFO("audio", "output: {} ({} Hz, {} ch, {} frame buffer; mixing at {} Hz stereo)", m_name, devSpec.freq, devSpec.channels, frames, kRate);
    SDL_ResumeAudioStreamDevice(m_stream);
    return true;
}

void AudioDevice::close()
{
    if (m_stream)
    {
        SDL_DestroyAudioStream(m_stream); // also stops the callback and closes the device
        m_stream = nullptr;
    }
    if (m_subsystem)
    {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        m_subsystem = false;
    }
    m_engine = nullptr;
}

void AudioDevice::callback(void* userdata, SDL_AudioStream* stream, int additional, int /*total*/)
{
    auto* self = static_cast<AudioDevice*>(userdata);
    if (additional <= 0 || !self->m_engine) return;
    const size_t frames = static_cast<size_t>(additional) / (2 * sizeof(float));
    if (frames == 0) return;
    if (self->m_buffer.size() < frames * 2) self->m_buffer.resize(frames * 2);
    self->m_engine->mix(self->m_buffer.data(), frames);
    SDL_PutAudioStreamData(stream, self->m_buffer.data(), static_cast<int>(frames * 2 * sizeof(float)));
}

} // namespace bq::client
