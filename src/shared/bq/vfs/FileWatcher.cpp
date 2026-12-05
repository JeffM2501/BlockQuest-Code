#include "bq/vfs/FileWatcher.h"

#include <algorithm>
#include <chrono>

namespace bq::vfs
{

FileWatcher::~FileWatcher()
{
    if (!m_thread.joinable()) return;
    {
        std::lock_guard lock(m_wakeMutex);
        m_stop = true;
    }
    m_wake.notify_all();
    m_thread.join();
}

void FileWatcher::watch(std::string virtualPath)
{
    auto t = m_vfs.lastWriteTime(virtualPath);
    std::lock_guard lock(m_stateMutex);
    m_times[std::move(virtualPath)] = t;
}

void FileWatcher::unwatch(std::string_view virtualPath)
{
    std::lock_guard lock(m_stateMutex);
    m_times.erase(std::string(virtualPath));
}

std::unordered_map<std::string, std::optional<FileTime>> FileWatcher::scan(const WatchedDir& d) const
{
    std::unordered_map<std::string, std::optional<FileTime>> out;
    for (const auto& path : m_vfs.list(d.dir))
        if (path.ends_with(d.suffix)) out[path] = m_vfs.lastWriteTime(path);
    return out;
}

void FileWatcher::watchDirectory(std::string virtualDir, std::string suffix)
{
    WatchedDir d{std::move(virtualDir), std::move(suffix), {}};
    d.files = scan(d);
    std::lock_guard lock(m_stateMutex);
    m_dirs.push_back(std::move(d));
}

std::vector<std::string> FileWatcher::scanAll()
{
    std::vector<std::string> changed;
    for (auto& d : m_dirs)
    {
        auto now = scan(d);
        for (const auto& [path, t] : now)
        {
            auto it = d.files.find(path);
            if (it == d.files.end() || it->second != t) changed.push_back(path); // added or modified
        }
        for (const auto& [path, _] : d.files)
            if (!now.contains(path)) changed.push_back(path); // deleted
        d.files = std::move(now);
    }
    for (auto& [path, last] : m_times)
    {
        auto now = m_vfs.lastWriteTime(path);
        if (now != last)
        {
            last = now;
            changed.push_back(path);
        }
    }
    return changed;
}

std::vector<std::string> FileWatcher::poll()
{
    std::vector<std::string> changed;
    if (background())
    {
        std::lock_guard lock(m_pendingMutex);
        changed.swap(m_pending);
    }
    else
    {
        std::lock_guard lock(m_stateMutex);
        changed = scanAll();
    }
    std::sort(changed.begin(), changed.end());
    changed.erase(std::unique(changed.begin(), changed.end()), changed.end());
    return changed;
}

void FileWatcher::startBackground(double intervalSeconds)
{
    if (m_thread.joinable()) return;
    const auto interval = std::chrono::duration<double>(std::max(0.05, intervalSeconds));
    m_thread = std::thread([this, interval]
    {
        for (;;)
        {
            {
                std::unique_lock lock(m_wakeMutex);
                if (m_wake.wait_for(lock, interval, [this]
                { return m_stop; })) return;
            }
            std::vector<std::string> found;
            {
                std::lock_guard lock(m_stateMutex);
                found = scanAll();
            }
            if (found.empty()) continue;
            std::lock_guard lock(m_pendingMutex);
            m_pending.insert(m_pending.end(), found.begin(), found.end());
        }
    });
}

} // namespace bq::vfs
