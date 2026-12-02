#pragma once
// Fixed-size worker pool for background work (chunk generation, meshing). Jobs are plain
// std::function<void()>; results are handed back by the job itself (usually into a mutex-guarded
// queue that the main thread drains). Jobs must not touch main-thread-only state.
#include "bq/core/Types.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace bq
{

class JobSystem
{
public:
    // workers = 0 picks hardware_concurrency - 1 (at least 1).
    explicit JobSystem(u32 workers = 0);
    ~JobSystem();
    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;

    void submit(std::function<void()> job);
    // Jobs queued or running.
    u32 pending() const { return m_pending.load(std::memory_order_relaxed); }
    u32 workerCount() const { return static_cast<u32>(m_threads.size()); }
    // Blocks until every submitted job has finished (tests, shutdown).
    void waitIdle();

private:
    void workerLoop();

    std::vector<std::thread> m_threads;
    std::deque<std::function<void()>> m_queue;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::condition_variable m_idle;
    std::atomic<u32> m_pending{0};
    bool m_stop = false;
};

} // namespace bq
