#include "bq/vfs/FileWatcher.h"

#include <algorithm>

namespace bq::vfs
{

void FileWatcher::watch(std::string virtualPath)
{
    auto t = m_vfs.lastWriteTime(virtualPath);
    m_times[std::move(virtualPath)] = t;
}

void FileWatcher::unwatch(std::string_view virtualPath) { m_times.erase(std::string(virtualPath)); }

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
    m_dirs.push_back(std::move(d));
}

std::vector<std::string> FileWatcher::poll()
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
    std::sort(changed.begin(), changed.end());
    return changed;
}

} // namespace bq::vfs
