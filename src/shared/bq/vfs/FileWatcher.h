#pragma once
// Polling file watcher over the VFS, for Dev hot reload (Lua scripts and data in Stage 3+).
// Only sources that report lastWriteTime (loose files) are watchable; packs never change.
#include "bq/vfs/Vfs.h"

#include <unordered_map>

namespace bq::vfs
{

class FileWatcher
{
public:
    explicit FileWatcher(const Vfs& vfs) : m_vfs(vfs) {}

    void watch(std::string virtualPath);
    void unwatch(std::string_view virtualPath);
    // Watch every file under a directory (recursive) whose path ends with `suffix`: added,
    // changed and deleted files are all reported by poll().
    void watchDirectory(std::string virtualDir, std::string suffix);
    // Returns virtual paths whose timestamp changed since the last poll (or since watch()).
    std::vector<std::string> poll();

private:
    const Vfs& m_vfs;
    std::unordered_map<std::string, std::optional<FileTime>> m_times;
    struct WatchedDir
    {
        std::string dir, suffix;
        std::unordered_map<std::string, std::optional<FileTime>> files;
    };
    std::vector<WatchedDir> m_dirs;
    std::unordered_map<std::string, std::optional<FileTime>> scan(const WatchedDir& d) const;
};

} // namespace bq::vfs
