#include "bq/persist/IoThread.h"

#include "bq/core/Log.h"

#include <algorithm>
#include <chrono>
#include <utility>

namespace bq::persist
{

IoThread::IoThread(std::filesystem::path dbFile, Job setup)
{
    m_thread = std::thread([this, f = std::move(dbFile), s = std::move(setup)]() mutable
    {
        run(std::move(f), std::move(s));
    });
    std::unique_lock lock(m_mutex);
    m_idle.wait(lock, [&]
    {
        return m_started;
    });
}

IoThread::~IoThread()
{
    {
        std::lock_guard lock(m_mutex);
        m_stop = true;
    }
    m_wake.notify_all();
    if (m_thread.joinable()) m_thread.join();
}

bool IoThread::ok()
{
    std::lock_guard lock(m_mutex);
    return m_ok;
}

void IoThread::post(Job job)
{
    {
        std::lock_guard lock(m_mutex);
        m_jobs.push_back(std::move(job));
    }
    m_wake.notify_one();
}

void IoThread::flush()
{
    std::unique_lock lock(m_mutex);
    m_idle.wait(lock, [&]
    {
        return m_jobs.empty() && !m_busy;
    });
}

size_t IoThread::pending()
{
    std::lock_guard lock(m_mutex);
    return m_jobs.size() + (m_busy ? 1 : 0);
}

double IoThread::takeMaxJobMs()
{
    std::lock_guard lock(m_mutex);
    return std::exchange(m_maxJobMs, 0.0);
}

void IoThread::run(std::filesystem::path dbFile, Job setup)
{
    Database db;
    bool ok = false;
    if (!dbFile.empty())
    {
        std::error_code ec;
        if (dbFile.has_parent_path()) std::filesystem::create_directories(dbFile.parent_path(), ec);
        ok = db.open(dbFile);
        if (ok && setup) setup(db);
        ok = ok && db.isOpen();
    }
    {
        std::lock_guard lock(m_mutex);
        m_ok = ok;
        m_started = true;
    }
    m_idle.notify_all();

    for (;;)
    {
        Job job;
        {
            std::unique_lock lock(m_mutex);
            m_wake.wait(lock, [&]
            {
                return m_stop || !m_jobs.empty();
            });
            if (m_jobs.empty()) break; // stopping, and everything has run
            job = std::move(m_jobs.front());
            m_jobs.pop_front();
            m_busy = true;
        }
        const auto t0 = std::chrono::steady_clock::now();
        try
        {
            job(db);
        }
        catch (const std::exception& e)
        {
            BQ_LOG_ERROR("db", "persistence job failed: {}", e.what());
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        {
            std::lock_guard lock(m_mutex);
            m_busy = false;
            m_maxJobMs = std::max(m_maxJobMs, ms);
        }
        m_idle.notify_all();
    }
}

} // namespace bq::persist
