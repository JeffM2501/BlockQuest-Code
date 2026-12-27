#pragma once
// Finds out what a long frame (or server tick) spent its time on. The loop calls beginFrame() and
// endFrame(); code in between names what it is doing with BQ_FRAME_SECTION("name"), nested as deep
// as is useful. A frame over `slowMs` is logged with its sections, longest first, each without the
// time of the sections inside it. While a frame is still running, a thread of its own logs where it
// is stuck every `stuckSeconds`, so a freeze that never ends leaves a trace too.
#include "bq/core/Clock.h"
#include "bq/core/Types.h"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace bq
{

class FrameWatch
{
public:
    struct Config
    {
        std::string tag = "perf";     // the log lines' tag
        std::string what = "frame";   // "frame" or "tick", for the text
        double slowMs = 250.0;        // frames this long are logged
        double stuckSeconds = 2.0;    // 0: no watching thread
        std::function<void(const std::string&)> sink; // where the lines go instead of the log (tests)
    };
    struct Section
    {
        const char* name;
        double ms;
    };

    explicit FrameWatch(Config cfg);
    ~FrameWatch();
    FrameWatch(const FrameWatch&) = delete;
    FrameWatch& operator=(const FrameWatch&) = delete;

    // On the loop's own thread. Between them, sections entered on this thread are this watch's.
    void beginFrame();
    void endFrame();
    u32 slowFrames() const { return m_slowFrames; }
    const std::vector<Section>& sections() const { return m_sections; } // the last frame's

    // From here on this thread is in `name`, until the next step or the end of the section around it:
    // for code that runs one part after another. Does nothing outside a frame.
    static void step(const char* name);

    // Use BQ_FRAME_SECTION. `name` must live on (a string literal). Outside a frame it does nothing.
    class Scope
    {
    public:
        explicit Scope(const char* name);
        ~Scope();
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;

    private:
        FrameWatch* m_watch;
        const char* m_before = nullptr;
    };

private:
    void enter(const char* name);
    void say(const std::string& line) const;
    void watchLoop();

    Config m_cfg;
    std::vector<Section> m_sections;
    Clock::time_point m_frameStart, m_lap;
    FrameWatch* m_outer = nullptr; // a server run inside a client's or test's own frame
    u32 m_slowFrames = 0;

    std::atomic<const char*> m_now{nullptr}; // the section running; null between frames
    std::atomic<u64> m_frame{0};
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_stop = false;
    std::thread m_thread;
};

} // namespace bq

#define BQ_FRAME_JOIN2(a, b) a##b
#define BQ_FRAME_JOIN(a, b) BQ_FRAME_JOIN2(a, b)
#define BQ_FRAME_SECTION(name) const ::bq::FrameWatch::Scope BQ_FRAME_JOIN(bqFrameSection, __LINE__)(name)
