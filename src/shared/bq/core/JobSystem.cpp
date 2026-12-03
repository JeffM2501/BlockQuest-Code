#include "bq/core/JobSystem.h"

#include <algorithm>

namespace bq
{

JobSystem::JobSystem(u32 workers)
{
    if (workers == 0) workers = std::max(1u, std::thread::hardware_concurrency() - 1);
    m_threads.reserve(workers);
    for (u32 i = 0; i < workers; ++i) m_threads.emplace_back([this]
    {
        workerLoop();
    });
}

JobSystem::~JobSystem()
{
    {
        std::lock_guard lock(m_mutex);
        m_stop = true;
        m_queue.clear(); // drop work that never started
        m_pending.store(0);
    }
    m_wake.notify_all();
    for (auto& t : m_threads) t.join();
}

void JobSystem::submit(std::function<void()> job)
{
    {
        std::lock_guard lock(m_mutex);
        m_queue.push_back(std::move(job));
        m_pending.fetch_add(1, std::memory_order_relaxed);
    }
    m_wake.notify_one();
}

void JobSystem::waitIdle()
{
    std::unique_lock lock(m_mutex);
    m_idle.wait(lock, [this]
    {
        return m_pending.load() == 0;
    });
}

void JobSystem::workerLoop()
{
    for (;;)
    {
        std::function<void()> job;
        {
            std::unique_lock lock(m_mutex);
            m_wake.wait(lock, [this]
            {
                return m_stop || !m_queue.empty();
            });
            if (m_stop) return;
            job = std::move(m_queue.front());
            m_queue.pop_front();
        }
        job();
        {
            std::lock_guard lock(m_mutex);
            if (m_pending.fetch_sub(1) == 1) m_idle.notify_all();
        }
    }
}

} // namespace bq
