#include "bq/sim/Interpolation.h"

#include <algorithm>
#include <cmath>

namespace bq::sim
{

namespace
{

float lerpAngle(float a, float b, float t)
{
    const float d = std::remainder(b - a, 6.28318530718f);
    return a + d * t;
}

} // namespace

RemoteSample sampleAt(const std::deque<RemoteSample>& s, double t, double maxExtrapolation)
{
    if (s.empty()) return {};
    if (t <= s.front().time) return s.front();
    for (size_t i = 1; i < s.size(); ++i)
    {
        if (t <= s[i].time)
        {
            const auto& a = s[i - 1];
            const auto& b = s[i];
            const float k = static_cast<float>((t - a.time) / std::max(1e-6, b.time - a.time));
            RemoteSample r;
            r.time = t;
            r.position = a.position + (b.position - a.position) * k;
            r.yaw = lerpAngle(a.yaw, b.yaw, k);
            r.flags = k < 0.5f ? a.flags : b.flags;
            return r;
        }
    }
    // Past the newest sample: extrapolate briefly along the last segment, then hold.
    const auto& last = s.back();
    RemoteSample r = last;
    if (s.size() >= 2)
    {
        const auto& prev = s[s.size() - 2];
        const double span = last.time - prev.time;
        const double ahead = std::min(t - last.time, maxExtrapolation);
        if (span > 1e-6 && span < 0.5)
        {
            const glm::vec3 vel = (last.position - prev.position) / static_cast<float>(span);
            r.position = last.position + vel * static_cast<float>(ahead);
        }
    }
    r.time = t;
    return r;
}

void EntityInterpolator::spawn(const net::EntitySpawn& s, double localNow)
{
    RemoteEntity e;
    e.id = s.id;
    e.kind = s.kind;
    e.archetype = s.archetype;
    e.level = s.level;
    e.health = s.health;
    e.state = s.state;
    e.appearanceSeed = s.appearanceSeed;
    e.name = s.name;
    e.color = s.color;
    const double t = m_clockValid ? serverTimeEstimate(localNow) : 0.0;
    e.samples.push_back({t, s.position, s.yaw, 0});
    e.current = e.samples.back();
    m_entities[s.id] = std::move(e);
}

void EntityInterpolator::applySnapshot(const net::Snapshot& s, double localNow)
{
    const double serverTime = static_cast<double>(s.serverTick) * m_tickSeconds;
    const double target = localNow - serverTime;
    if (!m_clockValid || std::abs(target - m_offset) > 0.5)
    {
        m_offset = target;
        m_clockValid = true;
        // Re-base spawn samples that were stamped before the clock was known.
        for (auto& [_, e] : m_entities)
            for (auto& smp : e.samples)
                if (smp.time == 0.0) smp.time = serverTime;
    }
    else
    {
        // Smooth jitter; lean toward the smallest offset (the least-delayed packet).
        m_offset = target < m_offset ? m_offset * 0.7 + target * 0.3 : m_offset * 0.98 + target * 0.02;
    }
    ++m_snapshots;
    for (const auto& u : s.entities)
    {
        auto it = m_entities.find(u.id);
        if (it == m_entities.end()) continue; // not spawned (yet)
        auto& samples = it->second.samples;
        if (!samples.empty() && serverTime <= samples.back().time) continue;
        it->second.health = u.health;
        it->second.state = u.state;
        // After a gap (entity wasn't re-sent because it stood still), repeat the previous sample
        // one tick before this one so the motion starts at the right moment.
        if (!samples.empty() && serverTime - samples.back().time > m_tickSeconds * 1.5)
        {
            RemoteSample hold = samples.back();
            hold.time = serverTime - m_tickSeconds;
            samples.push_back(hold);
        }
        samples.push_back({serverTime, u.position, u.yaw, u.flags});
        while (samples.size() > 32) samples.pop_front();
        ++m_updates;
    }
}

void EntityInterpolator::update(double localNow)
{
    const double t = renderTime(localNow);
    for (auto& [_, e] : m_entities)
    {
        e.current = sampleAt(e.samples, t, maxExtrapolation);
        // Drop samples that are well behind the render time (keep one before it).
        while (e.samples.size() > 2 && e.samples[1].time < t - 0.5) e.samples.pop_front();
    }
}

} // namespace bq::sim
