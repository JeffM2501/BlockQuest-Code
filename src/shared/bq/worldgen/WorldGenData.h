#pragma once
// Data-driven world generation settings, loaded from assets/data/worldgen/*.json.
// See docs/WORLDGEN.md for every field.
#include "bq/core/Types.h"
#include "bq/schema/Voxel.h"
#include "bq/world/WorldCoords.h"
#include "bq/worldgen/TownData.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bq
{

class BlockRegistry;

// Terrain heights are clamped to this range so caves, stamps and trees always fit in the world.
inline constexpr i32 kMinTerrainY = kWorldMinY + 8;
inline constexpr i32 kMaxTerrainY = kWorldMaxY - 24;

// A creature that wanders this biome (biomes.json "mobs"; docs/AI_AND_NAVIGATION.md). Its odds
// are its weight over the sum of the list's weights; `count` creatures spawn together. Stage 14:
// an entry may need the spot to be remote (`min_distance` metres from the world's centre) or, in
// the cave list, deep (`min_depth` metres under the surface); the others' weights share the odds.
struct BiomeMob
{
    std::string creature;
    float weight = 1.0f;
    i32 countMin = 1, countMax = 1;
    float minDistance = 0.0f, minDepth = 0.0f;
    bool fits(float distance, float depth) const { return distance >= minDistance && depth >= minDepth; }
};
// The entry a roll in [0, 1) picks by weight among those that fit a spot `distance` metres from the
// world's centre and `depth` metres under the surface (0 on it); null when none has weight.
const BiomeMob* pickBiomeMob(const std::vector<BiomeMob>& list, float distance, float depth, double roll);

// Growth form of a procedurally generated tree (biomes.json "trees").
enum class TreeStyle : u8 { Oak, Pine, Spruce, Beech, Maple, Eucalyptus, Scrub };

struct TreeVariant
{
    TreeStyle style = TreeStyle::Oak;
    std::string log = "log", leaves = "leaves";
    float weight = 1.0f;
    i32 heightMin = 4, heightMax = 6;
    MaterialId logId = 0, leavesId = 0;
};

struct BiomeDef
{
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
    std::vector<TreeVariant> trees; // optional weighted species/shape list; falls back to treeLog/treeLeaves/Oak
    float lakeWeight = 1.0f;   // multiplies water.lake_chance for lakes centred in this biome (0 = none)
    float streamWeight = 1.0f; // multiplies water.stream_chance for springs in this biome
    // Streams springing in this biome (0 / negative = use world.json water settings).
    float streamWidth = 0.0f;  // half width of the water, metres
    i32 streamDepth = 1;       // blocks of water in the middle of the channel (1..4)
    i32 streamMaxLength = 0;   // metres before it ends in a pond
    // Densities (multipliers, default 1).
    float foliageDensity = 1.0f;  // ground features (plants)
    float resourceDensity = 1.0f; // replace_surface, embedded and cave_floor features (clay, ore, crystals)
    float stampDensity = 1.0f;    // world.json poi_density for regions centred in this biome
    std::vector<std::pair<std::string, float>> featureDensity; // per feature name, replaces the multiplier above
    std::vector<std::pair<std::string, float>> stampWeights;   // per stamp name, multiplies its weight
    float townDensity = 1.0f;     // world.json towns.density for town sites in this biome
    std::vector<std::pair<std::string, float>> townWeights;    // per town type id, multiplies its weight
    // Neighbour rules: biomes this one may touch (empty = any). Two biomes may touch only if each
    // allows the other; where they would, the generator puts a buffer biome between them.
    std::vector<std::string> neighbors;
    // Wandering mobs: picked by where they spawn (the surface, or caves under this biome).
    float mobDensity = 1.0f;          // multiplies game.json wandering_mobs.per_player (0 = none)
    std::vector<BiomeMob> surfaceMobs, caveMobs;

    MaterialId surfaceId = 0, subsurfaceId = 0, treeLogId = 0, treeLeavesId = 0;
    std::vector<float> featureMul; // resolved per FeatureDef index
};

// Two biomes that may not touch, and the biome generated between them (resolved by WorldGenData).
struct BiomeBuffer
{
    u8 a = 0, b = 0, buffer = 0;
    float gap = 0.0f; // squared-distance gap below which the buffer wins: |ab| * biome_buffer
};

struct CaveParams
{
    bool enabled = true;
    float scale = 36.0f;      // metres per noise feature
    float threshold = 0.075f; // tunnel radius in noise units (both fields must be within it)
    i32 minDepth = 5;         // never carve closer than this to the surface
    i32 floorY = -56;         // never carve below this
    // Every cave connects to the surface (players can't dig; docs/WORLDGEN.md "Caves").
    i32 region = 128;         // metres; caves are planned per region and never cross its edge
    float edgeTaper = 8.0f;   // metres inside the region edge over which tunnels pinch shut
    i32 minVolume = 120;      // cave systems with fewer cells are not carved
    i32 entranceMaxDepth = 24; // a system whose top is deeper than this under the surface is not carved
    i32 maxEntrances = 4;     // entrances per cave system: more are added for parts with no walk out
    i32 minHeight = 3;        // every cave space and entrance tunnel is at least this many blocks tall
    float spawnClearance = 64.0f; // metres around world spawn (0, 0) with no caves (no mouth where players arrive)
};

// Lakes and streams (assets:/data/worldgen/world.json "water"; docs/WATER.md). Generated water is
// still: sources at a whole-block level, held in by raised rims and banks.
struct WaterParams
{
    bool enabled = true;
    std::string block = "water", lakeBed = "sand", streamBed = "gravel";
    i32 lakeRegion = 96;           // metres; at most one lake per region
    float lakeChance = 0.45f;      // chance a region holds a lake (times the centre biome's lake_weight)
    float lakeRadiusMin = 7.0f, lakeRadiusMax = 16.0f;
    i32 lakeDepthMin = 2, lakeDepthMax = 4; // blocks of water at the deepest point
    float lakeMaxRelief = 6.0f;    // a site whose ground varies more than this around the shore is skipped
    float rimWidth = 3.0f;         // metres of bank blended back into the land outside the shore
    i32 streamRegion = 128;        // metres; at most one spring per region
    float streamChance = 0.6f;     // chance a region has a spring (times the biome's stream_weight)
    float springMinHeight = 6.0f;  // metres above sea_level a spring must sit
    i32 streamMaxLength = 320;     // metres a stream may run before it ends in a pond
    float streamWidth = 1.2f;      // half width of the water, metres (1.2 = 2-3 blocks wide)
    float bankWidth = 2.5f;        // metres of bank blended back into the land beside the water

    MaterialId waterId = 0, lakeBedId = 0, streamBedId = 0;
};

// Towns and cities (world.json "towns"; docs/TOWNS.md): at most one town per town region.
struct TownParams
{
    bool enabled = true;
    i32 region = 1024;        // metres per town region (256..4096, a multiple of poi_region_size)
    float density = 0.5f;     // chance a region tries to hold a town (times the biome's town_density)
    float spawnClearance = 0; // metres around world spawn (0, 0) a town's area may not cover
    float minDistance = 0;    // minimum metres between town centres (0 = region margin only)
};

// Roads between towns, and from some POIs to the nearest road (world.json "roads"; docs/WORLDGEN.md#roads).
struct RoadParams
{
    bool enabled = true;
    std::string block = "gravel";        // the road's surface
    std::vector<std::pair<std::string, std::string>> biomeBlocks; // biome name -> its own road block
    float halfWidth = 1.5f;              // metres from the centre line to the edge (1.5 = 3 blocks wide)
    float band = 4.0f;                   // metres beside the road over which its grading blends back
    float maxGrade = 0.25f;              // steepest rise per metre along the road (cuts and fills keep to it)
    i32 townLinks = 2;                   // each town is linked to this many of its nearest towns
    float townReach = 2000.0f;           // metres: towns further apart are never linked
    std::vector<std::string> poiTypes;   // stamp types that get a road to the nearest road or town
    float poiReach = 360.0f;             // metres: a POI further than this from any road gets none
    float bridgeMinWidth = 2.0f;         // metres of water (2 x a stream's half width) from which a crossing is bridged
    float maxBridge = 40.0f;             // metres: wider water is not bridged (the road fords it)
    i32 clearance = 1;                   // blocks of air between the water and a bridge's deck
    std::string deck = "wood_planks", rail = "planks_dark", pier = "stone_bricks";

    MaterialId blockId = 0, deckId = 0, railId = 0, pierId = 0;
    std::vector<MaterialId> blockByBiome; // resolved: the road block for each biome index
};

struct GenParams
{
    float seaLevel = 24.0f;     // world Y of "zero" terrain height
    float climateScale = 700.0f;
    float biomeBlend = 0.25f;   // climate-space width of the biome transition band
    float biomeBuffer = 0.3f;   // climate-space width of the buffer biome between biomes that may not touch
    float rollScale = 220.0f, detailScale = 40.0f, ridgeScale = 260.0f;
    float partialMaxSlope = 0.45f; // below: smooth with 0.25 m partial blocks
    float rampMaxSlope = 1.35f;    // below (and above partialMax): integer steps with ramps; above: cliffs
    std::string stone = "stone";
    i32 poiRegionSize = 128;    // metres; at most one POI per region
    float poiDensity = 0.75f;   // chance a region tries to place a POI
    CaveParams caves;
    WaterParams water;
    TownParams towns;
    RoadParams roads;

    MaterialId stoneId = 0;
};

// Resource / decoration features (assets:/data/worldgen/features.json, Stage 3). Placed after
// trees, deterministically per column from the seed, never inside POI footprints.
//   ground          on top of a full `on` block with air above (plants)
//   replace_surface swap a full `on` surface block (clay patches)
//   embedded        swap an `on` block within `depth` of the surface that touches air (ore on
//                   cliffs, mountain faces and cave walls)
//   cave_floor      on an `on` block below the surface with cave air above (crystals)
enum class FeaturePlacement : u8 { Ground, ReplaceSurface, Embedded, CaveFloor };

struct FeatureDef
{
    std::string name, block;
    FeaturePlacement placement = FeaturePlacement::Ground;
    std::vector<std::string> on, biomes; // biomes empty = all
    float density = 0.01f;               // attempts per column (0..1)
    i32 depth = 24;                      // embedded / cave_floor: how far below the surface
    // Resolved.
    MaterialId blockId = 0;
    std::vector<MaterialId> onIds;
    std::vector<u8> biomeIndices;
    u64 salt = 0;
};

struct WorldGenData
{
    GenParams params;
    std::vector<BiomeDef> biomes;
    std::vector<FeatureDef> features;
    std::vector<BiomeBuffer> biomeBuffers; // resolved from the biomes' neighbor rules
    TownDatabase towns;             // assets:/data/towns (docs/TOWNS.md); loaded after the stamps
    std::string lootChestBlock;     // placed at stamp loot_chest markers ("" = none)
    MaterialId lootChestId = 0;

    // Resolves block names to ids, feature and neighbour rules. Returns false (with error) for
    // unknown names, or two biomes that may not touch with no biome that may sit between them.
    bool resolve(const BlockRegistry& blocks, std::string* error);
    // May biomes a and b touch?
    bool biomesMayTouch(size_t a, size_t b) const;
};

std::optional<GenParams> parseGenParams(std::string_view jsonText, std::string* error = nullptr);
std::optional<std::vector<BiomeDef>> parseBiomes(std::string_view jsonText, std::string* error = nullptr);
// Parses features.json into `out` (features + loot chest block). False with error on bad data.
bool parseFeatures(std::string_view jsonText, WorldGenData& out, std::string* error = nullptr);

} // namespace bq
