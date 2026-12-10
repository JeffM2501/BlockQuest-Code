#pragma once
// Runtime block-texture atlas (ADR-0012, docs/TEXTURES.md). GPU-free so it is unit-tested; the
// client uploads the result.
//
//  - Every PNG under assets:/textures/blocks/ is a tile; its id is the path under that folder
//    without ".png" (e.g. "plants/fern"). No manifest: whatever is in the folder gets packed.
//  - Tiles are kTileSize x kTileSize RGBA8 (sRGB). Wrong sizes / undecodable files are skipped
//    with a warning; faces referring to them get the missing tile (magenta/black checker, tile 0).
//  - Each tile sits in a slot with an extruded gutter so filtering and mips never bleed between
//    tiles; slots are laid out row-major in texture-id order, so the layout is reproducible.
//  - Mip levels are capped at log2(tile size).
//  - Meshes never hold atlas coordinates: a lookup table maps (material, face) -> tile rect, and
//    rebuilding the atlas only rewrites that table (no remeshing).
#include "bq/core/Types.h"
#include "bq/schema/Definitions.h"

#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace bq::vfs
{
class Vfs;
}

namespace bq
{

class BlockRegistry;

inline constexpr i32 kTileSize = 64;
inline constexpr i32 kTileGutter = 32;
inline constexpr i32 kTileSlot = kTileSize + 2 * kTileGutter; // 128
inline constexpr i32 kAtlasMips = 6;                          // 64, 32, 16, 8, 4, 2 px tiles

struct TileImage
{
    std::string id;
    i32 width = 0, height = 0;
    std::vector<u8> rgba; // width * height * 4
};

// Decode a PNG (RGBA8). nullopt + error on failure.
std::optional<TileImage> decodePng(std::span<const u8> bytes, std::string id, std::string* error = nullptr);

struct AtlasLayout
{
    i32 size = 0;                        // atlas width = height, power of two
    std::vector<std::string> ids;        // tile index -> id ("" for tile 0, the missing tile)
    std::unordered_map<std::string, i32> index;
    std::vector<std::vector<u8>> mips;   // RGBA8 per level, level 0 = size x size
    std::vector<std::string> warnings;   // skipped files, unknown ids

    i32 tileOf(const std::string& id) const;
    // Pixel origin of a tile's kTileSize x kTileSize image (inside its slot) at mip 0.
    void tileOrigin(i32 tile, i32& x, i32& y) const;
};

// Pack tiles (any order; they are sorted by id). Fails (nullopt + error) if the atlas would exceed
// maxSize. Tiles of the wrong size are skipped with a warning.
std::optional<AtlasLayout> packAtlas(std::vector<TileImage> tiles, i32 maxSize, std::string* error = nullptr);

// Scan assets:/textures/blocks/**.png through the VFS and pack.
std::optional<AtlasLayout> buildBlockAtlas(const vfs::Vfs& vfs, i32 maxSize, std::string* error = nullptr);

// One lookup entry per (material, face): float4 {u0, v0, tileUV, flags}. `flags` is a small
// integer stored as a float (exact up to 2^24):
//   bit 0      textured (else the debug colour)
//   bit 1      cutout: alpha-tested sprite (cross plants)
//   bits 2..5  variant count - 1 (texture variants, docs/TEXTURES.md)
//   bits 6..   index of the first extra variant entry (only when there are variants)
// Variants: tiles named "<id>~2", "<id>~3", ... next to "<id>" are alternatives the shader picks
// per block cell. Their entries are appended after the (material, face) table, one per extra
// variant, in order (~2 first); a variant entry carries only the textured/cutout bits.
inline constexpr float kLookupTextured = 1.0f;
inline constexpr float kLookupCutout = 2.0f;
inline constexpr i32 kMaxTextureVariants = 16;
inline constexpr i32 kLookupVariantShift = 2;
inline constexpr i32 kLookupStartShift = 6;
inline constexpr char kVariantSeparator = '~';
struct AtlasLookupEntry
{
    float u0 = 0, v0 = 0, scale = 0, flags = 0;
};
// Index = material * kTextureFaces + face, then the variant entries. Unknown texture ids map to the
// missing tile and add a warning to `warnings`.
std::vector<AtlasLookupEntry> buildAtlasLookup(const std::vector<BlockDef>& defs, const AtlasLayout& atlas,
    std::vector<std::string>* warnings = nullptr);

// Variant tiles of `id` in the atlas: "<id>~2", "<id>~3", ... up to the first gap (at most
// kMaxTextureVariants - 1). Their tile indices, in order.
std::vector<i32> textureVariants(const AtlasLayout& atlas, const std::string& id);

} // namespace bq
