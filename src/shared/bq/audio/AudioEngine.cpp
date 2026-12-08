#include "bq/audio/AudioEngine.h"

#include "bq/core/Log.h"

#include <algorithm>
#include <chrono>

namespace bq::audio
{

AudioEngine::AudioEngine(const vfs::Vfs& vfs, u32 outputRate) : m_vfs(vfs), m_mixer(outputRate)
{
    m_thread = std::thread([this]
    { streamLoop(); });
}

AudioEngine::~AudioEngine()
{
    {
        std::lock_guard lock(m_streamMutex);
        m_quit = true;
    }
    m_wake.notify_all();
    if (m_thread.joinable()) m_thread.join();
}

// ---- loading ----------------------------------------------------------------------------------

std::vector<std::string> AudioEngine::load()
{
    std::vector<std::string> problems;
    AudioDefs defs = loadAudioDefs(m_vfs, problems);
    m_defs = std::move(defs);
    m_sounds.clear();
    m_failed.clear();
    m_warned.clear();
    m_lastPick.clear();
    size_t bytes = 0;
    for (const auto& [id, e] : m_defs.events)
        for (const auto& path : e.sounds)
            if (auto s = sound(path)) bytes += s->samples.size() * sizeof(float);
            else problems.push_back(path + ": did not load (event " + id + ")");
    for (const auto& z : m_defs.zones)
    {
        std::string err;
        if (!z.music.empty() && !openDecoder(m_vfs.openRead(z.music), z.music, &err))
            problems.push_back(z.music + " (zone " + z.id + "): " + err);
    }
    m_tracker.setZones(&m_defs.zones);
    m_zone = -2; // re-pick the music (a track that's still wanted keeps playing)
    BQ_LOG_INFO("audio", "{} sound events, {} music zones, {} sounds decoded ({:.1f} MB)", m_defs.events.size(), m_defs.zones.size(),
        m_sounds.size(), static_cast<double>(bytes) / (1024.0 * 1024.0));
    for (const auto& p : problems) BQ_LOG_WARN("audio", "{}", p);
    return problems;
}

std::shared_ptr<const SoundBuffer> AudioEngine::sound(const std::string& path)
{
    if (auto it = m_sounds.find(path); it != m_sounds.end()) return it->second;
    if (m_failed.contains(path)) return nullptr;
    std::string err;
    auto dec = openDecoder(m_vfs.openRead(path), path, &err);
    std::optional<SoundBuffer> buf = dec ? decodeAll(*dec, &err) : std::nullopt;
    if (!buf)
    {
        BQ_LOG_WARN("audio", "{}: {}", path, err);
        m_failed.insert(path);
        return nullptr;
    }
    auto shared = std::make_shared<const SoundBuffer>(std::move(*buf));
    m_sounds.emplace(path, shared);
    return shared;
}

// ---- sound events -----------------------------------------------------------------------------

VoiceId AudioEngine::post(std::string_view event, const glm::vec3* at, float volume)
{
    const SoundEventDef* e = m_defs.event(event);
    if (!e)
    {
        if (m_warned.insert(std::string(event)).second) BQ_LOG_DEBUG("audio", "no sound event '{}' (ignored from now on)", event);
        return 0;
    }
    // Out of earshot: no voice at all (a looping sound is the caller's to place in range).
    if (e->spatial && at && !e->loop)
    {
        const glm::vec3 d = *at - m_listener;
        if (d.x * d.x + d.y * d.y + d.z * d.z > e->maxDistance * e->maxDistance) return 0;
    }
    if (e->cooldown > 0.0f)
    {
        auto it = m_lastPlayed.find(e->id);
        if (it != m_lastPlayed.end() && m_now - it->second < e->cooldown) return 0;
    }
    auto& live = m_instances[e->id];
    if (e->maxInstances > 0)
    {
        std::erase_if(live, [&](VoiceId v)
        { return !m_mixer.playing(v); });
        if (live.size() >= e->maxInstances) return 0;
    }
    // Pick a sound; with several, never the same one twice in a row.
    size_t pick = 0;
    if (e->sounds.size() > 1)
    {
        auto last = m_lastPick.find(e->id);
        std::uniform_int_distribution<size_t> d(0, e->sounds.size() - (last != m_lastPick.end() ? 2 : 1));
        pick = d(m_rng);
        if (last != m_lastPick.end() && pick >= last->second) ++pick;
        m_lastPick[e->id] = pick;
    }
    auto buf = sound(e->sounds[pick]);
    if (!buf) return 0;
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    VoiceParams p;
    p.bus = e->bus;
    p.gain = volume * (e->volumeMin + (e->volumeMax - e->volumeMin) * unit(m_rng));
    p.pitch = e->pitchMin + (e->pitchMax - e->pitchMin) * unit(m_rng);
    p.loop = e->loop;
    p.spatial = e->spatial && at;
    if (at) p.position = *at;
    p.minDistance = e->minDistance;
    p.maxDistance = e->maxDistance;
    const VoiceId v = m_mixer.play(std::move(buf), p);
    if (v)
    {
        m_lastPlayed[e->id] = m_now;
        if (e->maxInstances > 0) live.push_back(v);
    }
    return v;
}

VoiceId AudioEngine::playSound(const std::string& path, const VoiceParams& p)
{
    auto buf = sound(path);
    return buf ? m_mixer.play(std::move(buf), p) : 0;
}

// ---- music ------------------------------------------------------------------------------------

std::shared_ptr<AudioEngine::MusicStream> AudioEngine::openStream(const std::string& path, bool loop)
{
    std::string err;
    auto dec = openDecoder(m_vfs.openRead(path), path, &err);
    if (!dec)
    {
        if (m_failed.insert(path).second) BQ_LOG_WARN("audio", "music {}: {}", path, err);
        return nullptr;
    }
    auto s = std::make_shared<MusicStream>();
    const auto capacity = static_cast<size_t>(dec->sampleRate() * kStreamSeconds);
    s->buffer = std::make_shared<StreamBuffer>(dec->sampleRate(), dec->channels(), capacity);
    s->decoder = std::move(dec);
    s->loop = loop;
    fill(*s); // the first seconds now, so the voice never starts empty
    {
        std::lock_guard lock(m_streamMutex);
        m_streams.push_back(s);
    }
    m_wake.notify_all();
    return s;
}

void AudioEngine::fill(MusicStream& s)
{
    constexpr size_t kChunk = 4096;
    bool rewound = false;
    while (!s.buffer->finished() && s.buffer->freeFrames() >= 1024)
    {
        const size_t want = std::min(kChunk, s.buffer->freeFrames());
        s.scratch.resize(want * s.decoder->channels());
        const size_t got = s.decoder->read(s.scratch.data(), want);
        if (got == 0)
        {
            // The end: loop back to the start (once per pass, so an empty file can't spin).
            if (s.loop && !rewound && s.decoder->rewind())
            {
                rewound = true;
                continue;
            }
            s.buffer->finish();
            break;
        }
        rewound = false;
        s.buffer->write(s.scratch.data(), got);
    }
}

void AudioEngine::streamLoop()
{
    std::vector<std::shared_ptr<MusicStream>> work;
    std::unique_lock lock(m_streamMutex);
    while (!m_quit)
    {
        m_wake.wait_for(lock, std::chrono::milliseconds(25));
        if (m_quit) break;
        work = m_streams;
        lock.unlock();
        for (auto& s : work) fill(*s); // file reads and decoding without the lock
        work.clear();
        lock.lock();
    }
}

void AudioEngine::fillStreamsNow()
{
    for (int i = 0; i < 400; ++i)
    {
        bool full = true;
        {
            std::lock_guard lock(m_streamMutex);
            for (const auto& s : m_streams)
                if (!s->buffer->finished() && s->buffer->freeFrames() >= 1024) full = false;
        }
        if (full) return;
        m_wake.notify_all();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

void AudioEngine::playMusic(const std::string& path, float volume, float fadeIn, float fadeOut, bool loop)
{
    if (m_music && m_music->path == path && m_mixer.playing(m_music->voice))
    {
        // Already playing (another zone with the same track): only the volume changes.
        m_mixer.fadeTo(m_music->voice, volume, fadeIn);
        m_music->volume = volume;
        m_music->fadeOut = fadeOut;
        return;
    }
    if (m_music)
    {
        m_mixer.stop(m_music->voice, m_music->fadeOut);
        m_fading.push_back(std::move(*m_music));
        m_music.reset();
    }
    if (path.empty()) return;
    // Still fading out? Bring it back from where it is.
    for (auto it = m_fading.begin(); it != m_fading.end(); ++it)
        if (it->path == path && m_mixer.playing(it->voice))
        {
            m_mixer.fadeTo(it->voice, volume, fadeIn);
            m_music = std::move(*it);
            m_music->volume = volume;
            m_music->fadeOut = fadeOut;
            m_fading.erase(it);
            return;
        }
    auto stream = openStream(path, loop);
    if (!stream) return;
    VoiceParams p;
    p.bus = Bus::Music;
    p.gain = volume;
    p.fadeIn = fadeIn;
    MusicTrack t;
    t.path = path;
    t.stream = stream;
    t.volume = volume;
    t.fadeOut = fadeOut;
    t.voice = m_mixer.playStream(stream->buffer, p);
    BQ_LOG_DEBUG("audio", "music: {} (fade in {:.1f} s)", path, fadeIn);
    m_music = std::move(t);
}

void AudioEngine::applyZone(int zone)
{
    m_zone = zone;
    if (zone < 0)
    {
        playMusic("");
        return;
    }
    const MusicZoneDef& z = m_defs.zones[static_cast<size_t>(zone)];
    BQ_LOG_DEBUG("audio", "music zone: {} (priority {})", z.id, z.priority);
    playMusic(z.music, z.volume, z.fadeIn, z.fadeOut, z.loop);
}

void AudioEngine::updateZones(const ZoneContext& ctx)
{
    if (!m_zonesEnabled) return;
    const int zone = m_tracker.update(ctx);
    if (zone != m_zone) applyZone(zone);
}

void AudioEngine::setZonesEnabled(bool on)
{
    if (on == m_zonesEnabled) return;
    m_zonesEnabled = on;
    if (!on) applyZone(-1);
    m_zone = -2;
}

void AudioEngine::update(double now)
{
    m_now = now;
    std::erase_if(m_fading, [&](const MusicTrack& t)
    { return !m_mixer.playing(t.voice); });
    if (m_music && !m_mixer.playing(m_music->voice)) m_music.reset(); // a track that doesn't loop ended
    // Close streams no voice plays any more.
    std::lock_guard lock(m_streamMutex);
    std::erase_if(m_streams, [&](const std::shared_ptr<MusicStream>& s)
    {
        if (m_music && m_music->stream == s) return false;
        return std::none_of(m_fading.begin(), m_fading.end(), [&](const MusicTrack& t)
        { return t.stream == s; });
    });
}

AudioStats AudioEngine::stats() const
{
    AudioStats s;
    s.mixer = m_mixer.stats();
    s.events = m_defs.events.size();
    s.zones = m_defs.zones.size();
    s.sounds = m_sounds.size();
    for (const auto& [path, b] : m_sounds) s.soundBytes += b->samples.size() * sizeof(float);
    if (m_zone >= 0 && static_cast<size_t>(m_zone) < m_defs.zones.size()) s.zone = m_defs.zones[static_cast<size_t>(m_zone)].id;
    if (m_music)
    {
        s.music = m_music->path;
        s.musicGain = m_mixer.currentGain(m_music->voice);
    }
    s.fadingTracks = m_fading.size();
    std::lock_guard lock(m_streamMutex);
    s.streams = m_streams.size();
    return s;
}

} // namespace bq::audio
