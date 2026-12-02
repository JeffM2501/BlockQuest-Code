#pragma once
// Region files: the overworld's edited columns on disk (docs/PERSISTENCE.md, ADR-0024).
//
// One file per 32 x 32 columns, regions/r.<rx>.<rz>.bqr. Only edited chunks are stored, as the
// standard chunk blob (SCHEMAS.md); everything else regenerates from the seed. A save rewrites
// the whole region to a temporary file and renames it over the old one, so a crash leaves either
// the old or the new file, never half of one.
#include "bq/core/Types.h"
#include "bq/world/WorldCoords.h"

#include <filesystem>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace bq::persist
{

inline constexpr i32 kRegionColumns = 32; // per side

struct SavedColumn
{
    ColumnCoord coord;
    u32 version = 0;
    std::vector<std::pair<u8, std::vector<u8>>> chunks; // chunk row (0 = bottom), Chunk::serialize blob
};

using SavedColumns = std::unordered_map<ColumnCoord, SavedColumn, ColumnCoordHash>;

namespace region
{

std::filesystem::path fileFor(const std::filesystem::path& dir, i32 rx, i32 rz);
inline i32 regionOf(i32 column) { return floorDiv(column, kRegionColumns); }

std::vector<u8> encode(i32 rx, i32 rz, const std::vector<SavedColumn>& columns);
// Nullopt for a bad magic / version, a truncated file or a column outside the region.
std::optional<std::vector<SavedColumn>> decode(std::span<const u8> data, i32 rx, i32 rz);

std::optional<std::vector<SavedColumn>> read(const std::filesystem::path& file, i32 rx, i32 rz);
bool write(const std::filesystem::path& file, i32 rx, i32 rz, const std::vector<SavedColumn>& columns);

// Merges changed columns into their region files (read, replace by coordinate, write). Returns
// false if any region failed to write.
bool update(const std::filesystem::path& dir, std::vector<SavedColumn> changed);
// Every saved column under `dir` (startup). Unreadable files are logged and skipped.
SavedColumns loadAll(const std::filesystem::path& dir);

} // namespace region

} // namespace bq::persist
