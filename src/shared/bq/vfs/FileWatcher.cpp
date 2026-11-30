#include "bq/vfs/FileWatcher.h"

#include <algorithm>

namespace bq::vfs {

void FileWatcher::watch(std::string virtualPath) {
    auto t = m_vfs.lastWriteTime(virtualPath);
    m_times[std::move(virtualPath)] = t;
}

void FileWatcher::unwatch(std::string_view virtualPath) { m_times.erase(std::string(virtualPath)); }

std::vector<std::string> FileWatcher::poll() {
    std::vector<std::string> changed;
    for (auto& [path, last] : m_times) {
        auto now = m_vfs.lastWriteTime(path);
        if (now != last) {
            last = now;
            changed.push_back(path);
        }
    }
    std::sort(changed.begin(), changed.end());
    return changed;
}

} // namespace bq::vfs
