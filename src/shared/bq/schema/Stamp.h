#pragma once
// POI stamp schema (draft, Stage 0). Behaviour (placement, blending) arrives in Stage 1.
//
// A stamp is two files in assets/stamps/<id>/:
//   <id>.stamp.json   metadata (human-editable, diffable)
//   <id>.bqstamp      voxel body, binary "BQST" (Git LFS)
// See docs/SCHEMAS.md for the full field list.
#include "bq/core/Types.h"
#include "bq/schema/Voxel.h"

#include <glm/vec3.hpp>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bq {

inline constexpr u16 kStampFormatVersion = 1;

// Sentinel voxel in a stamp body meaning "leave the terrain here untouched" (material 4095,
// shape Empty). Anything else, including plain air, overwrites the terrain.
inline constexpr Voxel kStampKeepVoxel{0xFFFu};

enum class StampMarkerType : u8 { MobSpawn, LootChest, NpcAnchor, CraftingStation, DungeonPortal, Custom };

struct StampMarker {
    StampMarkerType type = StampMarkerType::Custom;
    glm::ivec3 pos{0};     // local voxel coords
    std::string tag;       // e.g. spawner table id, chest loot table, portal target
};

struct StampBlendRules {
    i32 foundationDepth = 4;   // skirt extends this far down below the anchor plane
    i32 levelingRadius = 3;    // terrain smoothing band around the footprint
    bool useRamps = true;      // blend with ramp/partial blocks instead of steps
    std::string foundationBlock; // block used for the skirt; empty = the stamp's own bottom layer
};

struct StampPlacementRules {
    std::vector<std::string> biomes; // empty = any biome
    float weight = 1.0f;             // relative pick chance among eligible stamps
    i32 maxSlope = 3;                // max terrain height range (metres) across the footprint
};

struct StampMeta {
    std::string id;
    std::string type;          // camp, ruin, shrine, outpost, village, dungeon_entrance
    glm::ivec3 size{0};        // voxel bounds
    glm::ivec3 anchor{0};      // ground anchor (local), sits on terrain surface
    StampBlendRules blend;
    StampPlacementRules placement;
    std::vector<StampMarker> markers;
};

struct StampBody {
    glm::ivec3 size{0};
    std::vector<Voxel> voxels; // x + z*sx + y*sx*sz

    std::vector<u8> serialize() const;
    static std::optional<StampBody> deserialize(std::span<const u8> data);
};

struct StampParseResult {
    std::optional<StampMeta> meta;
    std::string error;
};
StampParseResult parseStampMeta(std::string_view jsonText);

std::optional<StampMarkerType> stampMarkerTypeFromString(std::string_view s);

} // namespace bq
