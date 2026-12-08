#include "bq/audio/Mixer.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bq::audio
{

const char* busName(Bus b)
{
    switch (b)
    {
        case Bus::Music: return "music";
        case Bus::Sfx: return "sfx";
        case Bus::Ui: return "ui";
        case Bus::Ambient: return "ambient";
        case Bus::Count: break;
    }
    return "?";
}

bool parseBus(std::string_view s, Bus& out)
{
    for (u8 i = 0; i < static_cast<u8>(Bus::Count); ++i)
        if (s == busName(static_cast<Bus>(i)))
        {
            out = static_cast<Bus>(i);
            return true;
        }
    return false;
}

// ---- StreamBuffer -----------------------------------------------------------------------------

StreamBuffer::StreamBuffer(u32 sampleRate, u16 channels, size_t capacityFrames)
    : m_rate(sampleRate), m_channels(channels), m_capacity(std::max<size_t>(capacityFrames, 16)), m_ring(m_capacity * channels)
{
}

size_t StreamBuffer::availableFrames() const
{
    std::lock_guard lock(m_mutex);
    return m_count;
}

size_t StreamBuffer::write(const float* src, size_t frames)
{
    std::lock_guard lock(m_mutex);
    const size_t n = std::min(frames, m_capacity - m_count);
    size_t at = (m_readPos + m_count) % m_capacity;
    for (size_t done = 0; done < n;)
    {
        const size_t run = std::min(n - done, m_capacity - at);
        std::memcpy(m_ring.data() + at * m_channels, src + done * m_channels, run * m_channels * sizeof(float));
        done += run;
        at = (at + run) % m_capacity;
    }
    m_count += n;
    return n;
}

size_t StreamBuffer::read(float* dst, size_t frames)
{
    std::lock_guard lock(m_mutex);
    const size_t n = std::min(frames, m_count);
    for (size_t done = 0; done < n;)
    {
        const size_t run = std::min(n - done, m_capacity - m_readPos);
        std::memcpy(dst + done * m_channels, m_ring.data() + m_readPos * m_channels, run * m_channels * sizeof(float));
        done += run;
        m_readPos = (m_readPos + run) % m_capacity;
    }
    m_count -= n;
    return n;
}

// ---- Mixer ------------------------------------------------------------------------------------

Mixer::Mixer(u32 outputRate) : m_rate(outputRate)
{
    m_bus.fill(1.0f);
    m_voices.reserve(kMaxVoices);
}

Mixer::Voice* Mixer::find(VoiceId v)
{
    for (auto& x : m_voices)
        if (x.id == v) return &x;
    return nullptr;
}

const Mixer::Voice* Mixer::find(VoiceId v) const
{
    for (const auto& x : m_voices)
        if (x.id == v) return &x;
    return nullptr;
}

void Mixer::setFade(Voice& v, float target, float seconds) const
{
    v.fadeTarget = target;
    if (seconds <= 0.0f || v.fade == target)
    {
        v.fade = target;
        v.fadeStep = 0.0f;
    }
    else
        v.fadeStep = (target - v.fade) / (seconds * static_cast<float>(m_rate));
}

VoiceId Mixer::start(Voice&& v)
{
    std::lock_guard lock(m_mutex);
    if (m_voices.size() >= kMaxVoices)
    {
        // Full: replace the quietest voice that isn't music (music voices are few and long).
        auto quietest = m_voices.end();
        for (auto it = m_voices.begin(); it != m_voices.end(); ++it)
            if (it->p.bus != Bus::Music && (quietest == m_voices.end() || it->p.gain * it->fade < quietest->p.gain * quietest->fade))
                quietest = it;
        if (quietest == m_voices.end()) return 0;
        m_voices.erase(quietest);
        ++m_stats.stolen;
    }
    v.id = m_nextId++;
    if (m_nextId == 0) m_nextId = 1;
    v.fade = v.p.fadeIn > 0.0f ? 0.0f : 1.0f;
    setFade(v, 1.0f, v.p.fadeIn);
    v.p.pitch = std::clamp(v.p.pitch, 0.125f, 8.0f);
    m_voices.push_back(std::move(v));
    return m_voices.back().id;
}

VoiceId Mixer::play(std::shared_ptr<const SoundBuffer> sound, const VoiceParams& p)
{
    if (!sound || sound->frames() == 0) return 0;
    Voice v;
    v.buffer = std::move(sound);
    v.p = p;
    return start(std::move(v));
}

VoiceId Mixer::playStream(std::shared_ptr<StreamBuffer> stream, const VoiceParams& p)
{
    if (!stream) return 0;
    Voice v;
    v.stream = std::move(stream);
    v.p = p;
    v.p.loop = false;
    return start(std::move(v));
}

void Mixer::stop(VoiceId id, float fade)
{
    std::lock_guard lock(m_mutex);
    if (fade <= 0.0f)
    {
        std::erase_if(m_voices, [id](const Voice& v)
        { return v.id == id; });
        return;
    }
    if (Voice* v = find(id))
    {
        setFade(*v, 0.0f, fade);
        v->stopAtTarget = true;
    }
}

void Mixer::stopAll(Bus bus, float fade)
{
    std::lock_guard lock(m_mutex);
    if (fade <= 0.0f)
    {
        std::erase_if(m_voices, [bus](const Voice& v)
        { return v.p.bus == bus; });
        return;
    }
    for (auto& v : m_voices)
        if (v.p.bus == bus)
        {
            setFade(v, 0.0f, fade);
            v.stopAtTarget = true;
        }
}

void Mixer::fadeTo(VoiceId id, float gain, float seconds)
{
    std::lock_guard lock(m_mutex);
    if (Voice* v = find(id))
    {
        // Gains above 1 go into the voice's own gain so the fade stays 0..1.
        const float target = v->p.gain > 0.0f ? gain / v->p.gain : 0.0f;
        setFade(*v, target, seconds);
        v->stopAtTarget = false;
    }
}

void Mixer::setPosition(VoiceId id, const glm::vec3& pos)
{
    std::lock_guard lock(m_mutex);
    if (Voice* v = find(id)) v->p.position = pos;
}

bool Mixer::playing(VoiceId id) const
{
    std::lock_guard lock(m_mutex);
    return find(id) != nullptr;
}

float Mixer::currentGain(VoiceId id) const
{
    std::lock_guard lock(m_mutex);
    const Voice* v = find(id);
    return v ? v->fade * v->p.gain : 0.0f;
}

void Mixer::setMasterGain(float g)
{
    std::lock_guard lock(m_mutex);
    m_master = std::clamp(g, 0.0f, 4.0f);
}

void Mixer::setBusGain(Bus b, float g)
{
    std::lock_guard lock(m_mutex);
    m_bus[static_cast<size_t>(b)] = std::clamp(g, 0.0f, 4.0f);
}

float Mixer::busGain(Bus b) const
{
    std::lock_guard lock(m_mutex);
    return m_bus[static_cast<size_t>(b)];
}

float Mixer::masterGain() const
{
    std::lock_guard lock(m_mutex);
    return m_master;
}

void Mixer::setListener(const glm::vec3& pos, const glm::vec3& forward)
{
    std::lock_guard lock(m_mutex);
    m_listenerPos = pos;
    glm::vec3 f(forward.x, 0.0f, forward.z);
    if (glm::dot(f, f) > 1e-6f)
    {
        f = glm::normalize(f);
        m_listenerRight = glm::vec3(-f.z, 0.0f, f.x); // cross(forward, up)
    }
}

MixerStats Mixer::stats() const
{
    std::lock_guard lock(m_mutex);
    MixerStats s = m_stats;
    s.voices = static_cast<u32>(m_voices.size());
    s.streams = static_cast<u32>(std::count_if(m_voices.begin(), m_voices.end(), [](const Voice& v)
    { return v.stream != nullptr; }));
    return s;
}

void Mixer::spatialGains(const Voice& v, float& l, float& r) const
{
    l = r = 1.0f;
    if (!v.p.spatial) return;
    const glm::vec3 d = v.p.position - m_listenerPos;
    const float dist = glm::length(d);
    const float lo = std::max(0.01f, v.p.minDistance), hi = std::max(lo + 0.01f, v.p.maxDistance);
    float att = 1.0f;
    if (dist >= hi) att = 0.0f;
    else if (dist > lo) att = (lo / dist) * (1.0f - (dist - lo) / (hi - lo));
    // Balance panning: the far ear keeps at least 30% so nothing goes fully one-sided.
    const float pan = dist > 0.05f ? std::clamp(glm::dot(d, m_listenerRight) / dist, -1.0f, 1.0f) * 0.7f : 0.0f;
    l = att * (1.0f - std::max(0.0f, pan));
    r = att * (1.0f + std::min(0.0f, pan));
}

bool Mixer::mixVoice(Voice& v, float* out, size_t frames, float busGain)
{
    float tl, tr;
    spatialGains(v, tl, tr);
    tl *= v.p.gain * busGain;
    tr *= v.p.gain * busGain;
    if (v.lastL < 0.0f)
    {
        v.lastL = tl;
        v.lastR = tr;
    }
    const float l0 = v.lastL, r0 = v.lastR;
    const float dl = (tl - l0) / static_cast<float>(frames), dr = (tr - r0) / static_cast<float>(frames);
    v.lastL = tl;
    v.lastR = tr;

    const u16 ch = v.buffer ? v.buffer->channels : v.stream->channels();
    const u32 srcRate = v.buffer ? v.buffer->sampleRate : v.stream->sampleRate();
    const double step = static_cast<double>(srcRate) / m_rate * v.p.pitch;
    const float* src = nullptr;
    size_t n = 0;
    bool streamDone = false;
    if (v.buffer)
    {
        src = v.buffer->samples.data();
        n = static_cast<size_t>(v.buffer->frames());
    }
    else
    {
        // Top up the look-ahead so every output frame has its two source frames.
        const size_t need = static_cast<size_t>(v.pos + static_cast<double>(frames) * step) + 2;
        size_t have = v.carry.size() / ch;
        if (have < need)
        {
            v.carry.resize(need * ch);
            have += v.stream->read(v.carry.data() + have * ch, need - have);
            v.carry.resize(have * ch);
        }
        src = v.carry.data();
        n = have;
        streamDone = v.stream->finished() && v.stream->availableFrames() == 0;
    }

    bool alive = true;
    size_t i = 0;
    for (; i < frames; ++i)
    {
        size_t idx = static_cast<size_t>(v.pos);
        if (idx >= n)
        {
            if (v.buffer && v.p.loop)
            {
                v.pos = std::fmod(v.pos, static_cast<double>(n));
                idx = static_cast<size_t>(v.pos);
            }
            else
            {
                if (v.buffer || streamDone) alive = false;
                else ++m_stats.underruns;
                break;
            }
        }
        size_t next = idx + 1;
        if (next >= n)
        {
            if (v.buffer) next = v.p.loop ? 0 : idx;
            else if (streamDone) next = idx;
            else
            {
                ++m_stats.underruns; // wait for the streaming thread
                break;
            }
        }
        const float f = static_cast<float>(v.pos - static_cast<double>(idx));
        float sl, sr;
        if (ch == 1)
        {
            sl = sr = src[idx] + (src[next] - src[idx]) * f;
        }
        else
        {
            sl = src[idx * 2] + (src[next * 2] - src[idx * 2]) * f;
            sr = src[idx * 2 + 1] + (src[next * 2 + 1] - src[idx * 2 + 1]) * f;
            if (v.p.spatial) sl = sr = 0.5f * (sl + sr);
        }
        const float gl = (l0 + dl * static_cast<float>(i)) * v.fade, gr = (r0 + dr * static_cast<float>(i)) * v.fade;
        out[i * 2] += sl * gl;
        out[i * 2 + 1] += sr * gr;
        v.pos += step;
        if (v.fadeStep != 0.0f)
        {
            v.fade += v.fadeStep;
            if ((v.fadeStep > 0.0f && v.fade >= v.fadeTarget) || (v.fadeStep < 0.0f && v.fade <= v.fadeTarget))
            {
                v.fade = v.fadeTarget;
                v.fadeStep = 0.0f;
            }
        }
        if (v.stopAtTarget && v.fadeStep == 0.0f && v.fade <= 0.0f)
        {
            alive = false;
            break;
        }
    }
    // A starving stream still fades on time.
    if (alive && i < frames && v.fadeStep != 0.0f)
    {
        v.fade += v.fadeStep * static_cast<float>(frames - i);
        if ((v.fadeStep > 0.0f && v.fade >= v.fadeTarget) || (v.fadeStep < 0.0f && v.fade <= v.fadeTarget))
        {
            v.fade = v.fadeTarget;
            v.fadeStep = 0.0f;
        }
        if (v.stopAtTarget && v.fadeStep == 0.0f && v.fade <= 0.0f) alive = false;
    }
    if (v.stream && alive)
    {
        const size_t used = std::min(static_cast<size_t>(v.pos), n);
        v.carry.erase(v.carry.begin(), v.carry.begin() + static_cast<std::ptrdiff_t>(used * ch));
        v.pos -= static_cast<double>(used);
    }
    return alive;
}

void Mixer::mix(float* out, size_t frames)
{
    std::fill(out, out + frames * 2, 0.0f);
    std::lock_guard lock(m_mutex);
    for (size_t i = 0; i < m_voices.size();)
    {
        Voice& v = m_voices[i];
        const float bus = m_master * m_bus[static_cast<size_t>(v.p.bus)];
        if (mixVoice(v, out, frames, bus)) ++i;
        else m_voices.erase(m_voices.begin() + static_cast<std::ptrdiff_t>(i));
    }
    float peak = 0.0f;
    for (size_t i = 0; i < frames * 2; ++i)
    {
        peak = std::max(peak, std::abs(out[i]));
        out[i] = std::clamp(out[i], -1.0f, 1.0f);
    }
    m_stats.peak = peak;
}

} // namespace bq::audio
