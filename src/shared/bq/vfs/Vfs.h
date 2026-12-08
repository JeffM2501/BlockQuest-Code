#pragma once
// Virtual filesystem: named mounts ("assets", "cache", "embedded"), each a priority-ordered
// stack of FileSources. Higher priority wins (e.g. a Release pack shadows loose files).
//
//   auto json = vfs.readText("assets:/data/game.json");
#include "bq/vfs/FileSource.h"
#include "bq/vfs/VirtualPath.h"

#include <memory>
#include <unordered_map>

namespace bq::vfs
{

class Vfs
{
public:
    void mount(std::string mountName, std::unique_ptr<IFileSource> source, int priority = 0);
    void unmountAll(std::string_view mountName);

    bool exists(std::string_view virtualPath) const;
    std::optional<Bytes> read(std::string_view virtualPath) const;
    std::optional<std::string> readText(std::string_view virtualPath) const;
    // Union of all sources in the mount, deduplicated, sorted. Returns virtual paths.
    std::vector<std::string> list(std::string_view virtualDir, bool recursive = true) const;
    std::optional<FileTime> lastWriteTime(std::string_view virtualPath) const;
    // A file to read a piece at a time (streamed audio); null when missing. The stream must not
    // outlive this Vfs. Reading from another thread is fine while no mounts change.
    std::unique_ptr<IReadStream> openRead(std::string_view virtualPath) const;

    // Which source would serve this path (for debug overlays / logs).
    std::optional<std::string> resolveSource(std::string_view virtualPath) const;

    // Human-readable mount table, one line per source.
    std::vector<std::string> describeMounts() const;

private:
    struct Mounted
    {
        int priority;
        std::unique_ptr<IFileSource> source;
    };
    const IFileSource* find(const VirtualPath& vp) const;

    std::unordered_map<std::string, std::vector<Mounted>> m_mounts;
};

} // namespace bq::vfs
