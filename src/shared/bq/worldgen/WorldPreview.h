#pragma once
// Debug views of the generator without a GPU: a top-down map (biome colour x hill shading with
// POI footprints) and a stable digest of POI placements for client/server determinism checks.
#include "bq/worldgen/WorldGenerator.h"

#include <filesystem>
#include <string>
#include <vector>

namespace bq {

struct PreviewImage {
    i32 width = 0, height = 0;
    std::vector<u8> rgb; // width * height * 3
};

// Map of the square [-radius, radius) around (centerX, centerZ), `metresPerPixel` per pixel.
PreviewImage renderWorldPreview(const WorldGenerator& gen, i32 centerX, i32 centerZ, i32 radius, i32 metresPerPixel);
bool writePpm(const PreviewImage& img, const std::filesystem::path& path);
// Uncompressed (stored-deflate) PNG: no zlib dependency, opens in any image viewer.
bool writePng(const PreviewImage& img, const std::filesystem::path& path);

// All POIs in regions overlapping the square [-radius, radius) around the origin, region order.
std::vector<PlacedStamp> placementsAround(const WorldGenerator& gen, i32 centerX, i32 centerZ, i32 radius);
// Order-independent-input, order-stable hash of the placements (id, rotation, position, ground).
u64 placementDigest(const std::vector<PlacedStamp>& placements);
std::string describePlacement(const PlacedStamp& p);

} // namespace bq
