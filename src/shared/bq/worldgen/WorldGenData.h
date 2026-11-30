#pragma once
// Data-driven world generation settings, loaded from assets/data/worldgen/*.json.
// See docs/WORLDGEN.md for every field.
#include "bq/core/Types.h"
#include "bq/schema/Voxel.h"
#include "bq/world/WorldCoords.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bq {

class BlockRegistry;

// Terrain heights are clamped to this range so caves, stamps and trees always fit in the world.
inline constexpr i32 kMinTerrainY = kWorldMinY + 8;
inline constexpr i32 kMaxTerrainY = kWorldMaxY - 24;

struct BiomeDef {
    std::string name;
    float temperature = 0.0f, moisture = 0.0f; // position in climate space, -1..1
    u32 mapColor = 0x808080FF;                  // RGBA for --gen-preview maps
    // Terrain shape: height = sea_level + base + roll*rollAmp + detail*detailAmp + ridge*ridgeAmp
    float baseHeight = 0.0f;
    float rollAmp = 4.0f;
    float detailAmp = 1.0f;
    float ridgeAmp = 0.0f;
    // Materials (resolved to ids by resolve()).
    std::string surface = "grass", subsurface = "dirt";
    i32 subsurfaceDepth = 3;
    float treeDensity = 0.0f; // trees per column (0..0.1)
    std::string treeLog = "log", treeLeaves = "leaves";

    MaterialId surfaceId = 0, subsurfaceId = 0, treeLogId = 0, treeLeavesId = 0;
};

struct CaveParams {
    bool enabled = true;
    float scale = 36.0f;      // metres per noise feature
    float threshold = 0.075f; // tunnel radius in noise units (both fields must be within it)
    i32 minDepth = 5;         // never carve closer than this to the surface
    i32 floorY = -56;         // never carve below this
};

struct GenParams {
    float seaLevel = 24.0f;     // world Y of "zero" terrain height
    float climateScale = 700.0f;
    float biomeBlend = 0.25f;   // climate-space width of the biome transition band
    float rollScale = 220.0f, detailScale = 40.0f, ridgeScale = 260.0f;
    float partialMaxSlope = 0.45f; // below: smooth with 0.25 m partial blocks
    float rampMaxSlope = 1.35f;    // below (and above partialMax): integer steps with ramps; above: cliffs
    std::string stone = "stone";
    i32 poiRegionSize = 128;    // metres; at most one POI per region
    float poiDensity = 0.75f;   // chance a region tries to place a POI
    CaveParams caves;

    MaterialId stoneId = 0;
};

struct WorldGenData {
    GenParams params;
    std::vector<BiomeDef> biomes;

    // Resolves block names to ids. Returns false (with error) for unknown names.
    bool resolve(const BlockRegistry& blocks, std::string* error);
};

std::optional<GenParams> parseGenParams(std::string_view jsonText, std::string* error = nullptr);
std::optional<std::vector<BiomeDef>> parseBiomes(std::string_view jsonText, std::string* error = nullptr);

} // namespace bq
