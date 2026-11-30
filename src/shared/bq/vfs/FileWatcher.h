#pragma once
// Polling file watcher over the VFS, for Dev hot reload (Lua scripts and data in Stage 3+).
// Only sources that report lastWriteTime (loose files) are watchable; packs never change.
#include "bq/vfs/Vfs.h"

#include <unordered_map>

namespace bq::vfs {

class FileWatcher {
public:
    explicit FileWatcher(const Vfs& vfs) : m_vfs(vfs) {}

    void watch(std::string virtualPath);
    void unwatch(std::string_view virtualPath);
    // Returns virtual paths whose timestamp changed since the last poll (or since watch()).
    std::vector<std::string> poll();

private:
    const Vfs& m_vfs;
    std::unordered_map<std::string, std::optional<FileTime>> m_times;
};

} // namespace bq::vfs
