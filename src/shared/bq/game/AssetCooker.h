#pragma once
// The asset cooker (Stage 6A, docs/VFS_AND_ASSETS.md): packs assets/ into one .bqpak for Release
// builds. Cooking validates everything: the game content must load from the loose folder, and
// load again from the finished pack with the same content hash, so Dev and Release builds of
// the same assets always agree.
#include "bq/core/Types.h"

#include <filesystem>
#include <string>
#include <vector>

namespace bq
{

struct CookReport
{
    bool ok = false;
    std::string error;
    size_t files = 0;        // asset files packed
    size_t cookedStamps = 0; // stamp bodies pre-cooked into cooked/stamps/
    u64 packBytes = 0;
    u64 contentHash = 0;
    std::vector<std::string> skipped; // files left out (hidden files, docs, temporaries)
};

// Builds the pack image into `pack`. Nothing is written to disk.
CookReport cookAssets(const std::filesystem::path& assetsRoot, std::vector<u8>& pack);

// Writes a pack image (temporary file, then rename). False on failure.
bool writePackFile(const std::filesystem::path& file, const std::vector<u8>& pack);

} // namespace bq
