#pragma once
// One-call setup used by Server, Client and Tools: resolve paths, then mount
//   assets:/   Dev: loose assets/ dir.  Release: cache/packs/*.bqpak (falls back to loose
//              assets/ with a warning until the Stage 6 cooker exists).
//   cache:/    loose cache/ dir (compiled shaders, etc.)
//   embedded:/ files compiled into the binary (fallbacks); caller fills it.
#include "bq/vfs/MemoryFileSource.h"
#include "bq/vfs/PathConfig.h"
#include "bq/vfs/Vfs.h"

namespace bq::vfs {

enum class AssetMode { Loose, Packed };

constexpr AssetMode defaultAssetMode() {
#if defined(BQ_SHIPPING)
    return AssetMode::Packed;
#else
    return AssetMode::Loose;
#endif
}

struct AssetSystem {
    WorkspacePaths paths;
    AssetMode mode = AssetMode::Loose;
    Vfs vfs;
};

// Returns false (and logs why) if assets/ cannot be resolved.
bool initAssetSystem(AssetSystem& out, const CommandLine& cli,
                     std::unique_ptr<MemoryFileSource> embedded = nullptr,
                     AssetMode mode = defaultAssetMode());

const char* nameOf(AssetMode mode);

} // namespace bq::vfs
