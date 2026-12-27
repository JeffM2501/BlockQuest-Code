#include "bq/core/FrameWatch.h"

#include "bq/core/Log.h"

#include <algorithm>
#include <cstring>
#include <format>

namespace bq
{

namespace
{

constexpr const char* kElsewhere = "other"; // time in no named section
constexpr double kWorthNaming = 1.0;        // ms
thread_local FrameWatch* t_watch = nullptr; // whose frame this thread is in

} // namespace

FrameWatch::FrameWatch(Config cfg)
    : m_cfg(std::move(cfg))
{
    if (m_cfg.stuckSeconds > 0.0) m_thread = std::thread([this]
    {
        watchLoop();
    });
}

FrameWatch::~FrameWatch()
{
    {
        std::lock_guard lock(m_mutex);
        m_stop = true;
    }
    m_wake.notify_all();
    if (m_thread.joinable()) m_thread.join();
}

void FrameWatch::beginFrame()
{
    m_sections.clear();
    m_outer = t_watch;
    t_watch = this;
    m_frameStart = m_lap = Clock::now();
    m_frame.fetch_add(1);
    m_now.store(kElsewhere);
}

void FrameWatch::endFrame()
{
    enter(kElsewhere); // closes the last section
    m_now.store(nullptr);
    t_watch = m_outer;
    const double ms = Seconds(m_lap - m_frameStart).count() * 1000.0;
    if (ms < m_cfg.slowMs) return;
    ++m_slowFrames;
    auto order = m_sections;
    std::sort(order.begin(), order.end(), [](const Section& a, const Section& b)
    { return a.ms > b.ms; });
    std::string line = std::format("slow {}: {:.0f} ms", m_cfg.what, ms);
    const char* sep = " (";
    for (const auto& s : order)
        if (s.ms >= kWorthNaming)
        {
            line += std::format("{}{} {:.0f}", sep, s.name, s.ms);
            sep = ", ";
        }
    if (sep[0] == ',') line += ")";
    say(line);
}

// The time since the last change of section goes to the one that was running.
void FrameWatch::enter(const char* name)
{
    const auto now = Clock::now();
    const char* was = m_now.exchange(name);
    const double ms = Seconds(now - m_lap).count() * 1000.0;
    m_lap = now;
    for (auto& s : m_sections)
        if (s.name == was || std::strcmp(s.name, was) == 0)
        {
            s.ms += ms;
            return;
        }
    m_sections.push_back({was, ms});
}

void FrameWatch::say(const std::string& line) const
{
    if (m_cfg.sink) m_cfg.sink(line);
    else BQ_LOG_WARN(m_cfg.tag, "{}", line);
}

void FrameWatch::watchLoop()
{
    const auto step = std::chrono::duration<double>(m_cfg.stuckSeconds / 4.0);
    u64 frame = 0;
    Clock::time_point since = Clock::now();
    double told = 0.0;
    std::unique_lock lock(m_mutex);
    while (!m_wake.wait_for(lock, step, [this]
    { return m_stop; }))
    {
        const char* now = m_now.load();
        const u64 f = m_frame.load();
        if (!now || f != frame)
        {
            frame = f;
            since = Clock::now();
            told = 0.0;
            continue;
        }
        const double s = secondsSince(since);
        if (s < told + m_cfg.stuckSeconds) continue;
        told = s;
        say(std::format("this {} has been running for over {:.1f} s, now in: {}", m_cfg.what, s, now));
    }
}

void FrameWatch::step(const char* name)
{
    if (t_watch) t_watch->enter(name);
}

FrameWatch::Scope::Scope(const char* name)
    : m_watch(t_watch)
{
    if (!m_watch) return;
    m_before = m_watch->m_now.load();
    m_watch->enter(name);
}

FrameWatch::Scope::~Scope()
{
    if (m_watch && t_watch == m_watch) m_watch->enter(m_before);
}

} // namespace bq
