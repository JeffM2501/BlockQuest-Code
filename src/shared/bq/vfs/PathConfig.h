#pragma once
// Resolves the workspace's assets/ and cache/ roots.
//
// Precedence (first hit wins, per root):
//   1. CLI          --assets <dir>   --cache <dir>
//   2. Environment  BQ_ASSETS_DIR    BQ_CACHE_DIR
//   3. bq.config.json next to the executable: { "assets": "...", "cache": "..." }
//      (relative paths are relative to the config file's directory; "{user}" is the player's own
//      folder: %LOCALAPPDATA%, or ~/.local/share on Linux)
//   4. Default: walk up from the executable dir, then the working dir, to the first folder
//      that contains both code/ and assets/; use its assets/ and cache/ siblings.
//
// A packaged game or server (docs/PACKAGING.md) has "packs" in its bq.config.json: the folder its
// .bqpak is in. It needs no assets/, and never goes looking for a workspace.
#include "bq/core/CommandLine.h"

#include <filesystem>
#include <optional>
#include <string>

namespace bq::vfs
{

struct WorkspacePaths
{
    std::filesystem::path assetsRoot;
    std::filesystem::path cacheRoot;
    std::filesystem::path packsDir; // where .bqpak files are: cache/packs, or the config's "packs"
    bool packaged = false;          // the config names the packs; assetsRoot may be empty
    std::string masterUrl;          // the config's "master": the Master Server the game signs in with
    std::string assetsSource; // "cli", "env", "config", "default" — for logs/overlay
    std::string cacheSource;
};

struct PathResolveInput
{
    CommandLine cli;
    std::filesystem::path exeDir;
    std::filesystem::path workingDir;
    std::filesystem::path userDir; // what "{user}" stands for
    std::optional<std::string> envAssets;
    std::optional<std::string> envCache;
};

struct PathResolveResult
{
    std::optional<WorkspacePaths> paths;
    std::string error;
};

// Pure resolution logic (testable): no env/exe lookups of its own.
PathResolveResult resolveWorkspacePaths(const PathResolveInput& input);

// Convenience: fills exeDir/workingDir/env from the running process.
PathResolveResult resolveWorkspacePaths(const CommandLine& cli);

// Ensure standard cache/ subfolders exist (build/, shaders/, packs/, logs/, tools/).
bool ensureCacheLayout(const std::filesystem::path& cacheRoot);

} // namespace bq::vfs
