#pragma once
// Polling file watcher over the VFS, for Dev hot reload (Lua scripts and data in Stage 3+).
// Only sources that report lastWriteTime (loose files) are watchable; packs never change.
//
// By default poll() scans on the caller's thread. A scan lists every watched directory and reads
// every file's timestamp, which on Windows can take tens of milliseconds: a game loop calls
// startBackground() so a worker thread scans and poll() only collects what it found (no file
// system work, no hitch). The VFS must not be remounted while a background watcher runs.
#include "bq/vfs/Vfs.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace bq::vfs
{

class FileWatcher
{
public:
    explicit FileWatcher(const Vfs& vfs) : m_vfs(vfs) {}
    ~FileWatcher();
    FileWatcher(const FileWatcher&) = delete;
    FileWatcher& operator=(const FileWatcher&) = delete;

    void watch(std::string virtualPath);
    void unwatch(std::string_view virtualPath);
    // Watch every file under a directory (recursive) whose path ends with `suffix`: added,
    // changed and deleted files are all reported by poll().
    void watchDirectory(std::string virtualDir, std::string suffix);
    // Returns virtual paths whose timestamp changed since the last poll (or since watch()).
    // In background mode: the changes the worker has found since the last poll (sorted).
    std::vector<std::string> poll();

    // Scan on a worker thread every `intervalSeconds` from now on. Safe to call once.
    void startBackground(double intervalSeconds = 0.5);
    bool background() const { return m_thread.joinable(); }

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
    std::vector<std::string> scanAll(); // compares and updates the stored times; needs m_stateMutex

    // Background mode.
    std::mutex m_stateMutex;   // m_times, m_dirs (the worker scans under it)
    std::mutex m_pendingMutex; // m_pending (poll() only takes this one)
    std::vector<std::string> m_pending;
    std::condition_variable m_wake;
    std::mutex m_wakeMutex;
    bool m_stop = false;
    std::thread m_thread;
};

} // namespace bq::vfs
