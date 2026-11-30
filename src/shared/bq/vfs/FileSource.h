#pragma once
// A FileSource serves files for one VFS mount: loose directory, .bqpak bundle, or memory.
// All paths given to a FileSource are already normalized relative paths ("data/game.json").
#include "bq/core/Types.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bq::vfs {

using Bytes = std::vector<u8>;
using FileTime = i64; // opaque, monotonic per file; only compared for change detection

class IFileSource {
public:
    virtual ~IFileSource() = default;

    virtual std::string describe() const = 0;
    virtual bool exists(std::string_view relPath) const = 0;
    virtual std::optional<Bytes> read(std::string_view relPath) const = 0;
    // Files (not directories) directly or recursively under `dir` ("" = root),
    // returned as relative paths. Order is sorted for determinism.
    virtual std::vector<std::string> list(std::string_view dir, bool recursive) const = 0;
    // For hot reload. Sources that never change (packs, memory) return nullopt.
    virtual std::optional<FileTime> lastWriteTime(std::string_view) const { return std::nullopt; }
};

} // namespace bq::vfs
