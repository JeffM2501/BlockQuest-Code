#pragma once
// One background thread that owns the server's write connection to the game database and does
// all persistence I/O (character saves, region files) in order, so the tick never waits on disk
// (ADR-0022). Jobs run strictly in the order they were posted.
#include "bq/persist/Database.h"

#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <thread>

namespace bq::persist
{

class IoThread
{
public:
    using Job = std::function<void(Database&)>;

    // Opens `dbFile` on the thread (setup runs first, e.g. migrations). Check ok() after.
    IoThread(std::filesystem::path dbFile, Job setup = {});
    ~IoThread(); // runs every queued job, then stops

    bool ok();
    void post(Job job);
    // Blocks until every job posted so far has run.
    void flush();
    size_t pending();
    // Milliseconds the last job took / the slowest job since the last call (metrics).
    double takeMaxJobMs();

private:
    void run(std::filesystem::path dbFile, Job setup);

    std::mutex m_mutex;
    std::condition_variable m_wake, m_idle;
    std::deque<Job> m_jobs;
    bool m_stop = false, m_busy = false, m_started = false, m_ok = false;
    double m_maxJobMs = 0.0;
    std::thread m_thread;
};

} // namespace bq::persist
