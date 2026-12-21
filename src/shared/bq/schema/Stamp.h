#pragma once
// POI stamp schema (draft, Stage 0). Behaviour (placement, blending) arrives in Stage 1.
//
// A stamp is two files in assets/stamps/<id>/:
//   <id>.stamp.json   metadata (human-editable, diffable)
//   <id>.bqstamp      voxel body, binary "BQST" (Git LFS)
// See docs/SCHEMAS.md for the full field list.
#include "bq/core/Types.h"
#include "bq/schema/Voxel.h"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bq
{

inline constexpr u16 kStampFormatVersion = 1;

// Sentinel voxel in a stamp body meaning "leave the terrain here untouched" (material 4095,
// shape Empty). Anything else, including plain air, overwrites the terrain.
inline constexpr Voxel kStampKeepVoxel{0xFFFu};

// Interactive (Stage 5): a lever, door or plate that scripts find by tag (bq.findMarker).
enum class StampMarkerType : u8 { MobSpawn, LootChest, NpcAnchor, CraftingStation, Custom, Interactive };

struct StampMarker
{
    StampMarkerType type = StampMarkerType::Custom;
    glm::ivec3 pos{0};     // local voxel coords
    std::string tag;       // e.g. spawner table id, chest loot table
};

// Trigger / gameplay volume inside a stamp (e.g. dungeon entry and exit waiting rooms, script hooks, no-aggro regions).
enum class StampZoneType : u8 { DungeonEntry, DungeonExit, Trigger, NoAggro, Custom };

struct StampZone
{
    StampZoneType type = StampZoneType::Custom;
    glm::ivec3 min{0};     // inclusive local voxel coords
    glm::ivec3 max{0};     // inclusive local voxel coords (min <= max)
    std::string tag;       // dungeon_entry: dungeon id; dungeon_exit: "" or "cleared"; trigger / no_aggro: script tag
    // NoAggro zone options (ignored for other zone types).
    bool enabled = true;        // initial active state (scripts can toggle via bq.setNoAggroZone)
    bool noAggro = true;        // mobs inside do not aggro on players
    bool nonAttackable = false; // mobs inside are immune to damage / cannot be attacked
    bool immobile = false;      // mobs inside cannot move
    // DungeonEntry zone options (ignored for other zone types).
    std::vector<std::string> themeTags; // if non-empty, only dungeon parts matching these tags are used
    bool singleUse = false;             // if true, the portal closes permanently once its dungeon is completed

    friend bool operator==(const StampZone&, const StampZone&) = default;
};

std::string_view stampZoneTypeName(StampZoneType t);
std::optional<StampZoneType> stampZoneTypeFromString(std::string_view s);

// Optional dynamic point light carried by a stamp decoration (candles, braziers, sconces).
struct StampLight
{
    u32 color = 0xFFB858FFu; // 0xRRGGBBAA
    float radius = 6.0f;
    float intensity = 1.0f;
    glm::vec3 offset{0.0f};  // decoration-local metres (before yaw rotation)
};

// Simple collision primitive attached to a stamp decoration (multiple shapes form a compound volume).
enum class CollisionShapeType : u8 { Box, Sphere, Cylinder, Capsule };

struct DecorationCollider
{
    CollisionShapeType type = CollisionShapeType::Box;
    glm::vec3 offset{0.0f};  // centre in decoration-local metres
    glm::vec3 size{1.0f};    // Box full extents (x, y, z) in metres
    float radius = 0.5f;     // Sphere / Cylinder / Capsule radius in metres
    float height = 1.0f;     // Cylinder / Capsule total height in metres
    float yaw = 0.0f;        // local rotation (degrees clockwise from -Z)
    float pitch = 0.0f;      // local rotation (degrees around X)
    float roll = 0.0f;       // local rotation (degrees around Z)

    friend bool operator==(const DecorationCollider&, const DecorationCollider&) = default;
};

std::string_view collisionShapeTypeName(CollisionShapeType t);
std::optional<CollisionShapeType> collisionShapeTypeFromString(std::string_view s);
// Local transform matrix of one collider relative to its decoration: T(offset) * Ry(-yaw) * Rx(pitch) * Rz(roll).
glm::mat4 colliderLocalMatrix(const DecorationCollider& c);

// Freeform 3D decoration model placed in stamp-local or parent-local metres.
struct StampDecoration
{
    std::string name;                // optional display name in the Stamp Builder outliner
    i32 parent = -1;                 // index of parent decoration in StampMeta::decorations (-1 = stamp root)
    std::string model;               // assets/models/<id>.bqmodel (e.g. "props/table_wood")
    glm::vec3 pos{0.0f};             // metres relative to parent (or stamp origin if parent < 0)
    float yaw = 0.0f;                // degrees clockwise seen from above (0 = -Z)
    float pitch = 0.0f;              // degrees around local X
    float roll = 0.0f;               // degrees around local Z
    float scale = 1.0f;              // uniform scale
    u32 tint = 0xFFFFFFFFu;          // 0xRRGGBBAA multiply tint
    std::string vfx;                 // optional looping VFX effect id (e.g. "prop.candle_flame")
    std::string vfxSocket;           // optional socket name on the model for the VFX origin
    glm::vec3 vfxOffset{0.0f};       // local offset (metres) when vfxSocket is empty or missing
    std::optional<StampLight> light; // optional attached point light
    std::vector<DecorationCollider> colliders; // optional compound collision volume (empty = non-colliding)
};

// Standalone ambient particle system placed in stamp-local or parent-local metres (pure client presentation).
struct StampVfx
{
    std::string effect;              // VFX effect id in assets/vfx/*.json (e.g. "world.dust_motes")
    i32 parent = -1;                 // optional parent decoration index (-1 = stamp root)
    glm::vec3 pos{0.0f};             // metres relative to parent (or stamp origin if parent < 0)
    float yaw = 0.0f;                // degrees clockwise seen from above
    u32 tint = 0xFFFFFFFFu;          // 0xRRGGBBAA tint passed to ParticleSystem
    float radius = 1.0f;             // emitter radius parameter
};

// Local transform matrix of one decoration: T(pos) * Ry(-yaw) * Rx(pitch) * Rz(roll) * S(scale).
glm::mat4 decorationLocalMatrix(const StampDecoration& d);
// Decompose a TRS matrix back into decoration local fields (pos, yaw/pitch/roll in degrees, uniform scale).
void decomposeDecorationMatrix(const glm::mat4& m, glm::vec3& pos, float& yaw, float& pitch, float& roll, float& scale);
// Stamp-local world matrix for every decoration, resolving parent chains safely (cycles stop cleanly).
std::vector<glm::mat4> evaluateDecorations(std::span<const StampDecoration> decs);
// Stamp-local world matrix for a StampVfx (inheriting its parent decoration's transform when parent >= 0).
glm::mat4 evaluateStampVfx(const StampVfx& v, std::span<const glm::mat4> decMats);

struct StampBlendRules
{
    i32 foundationDepth = 4;   // skirt extends this far down below the anchor plane
    i32 levelingRadius = 3;    // terrain smoothing band around the footprint
    bool useRamps = true;      // blend with ramp/partial blocks instead of steps
    std::string foundationBlock; // block used for the skirt; empty = the stamp's own bottom layer
};

struct StampPlacementRules
{
    std::vector<std::string> biomes; // empty = any biome
    float weight = 1.0f;             // relative pick chance among eligible stamps
    i32 maxSlope = 3;                // max terrain height range (metres) across the footprint
    bool unique = false;             // if true, placed at most once in the world
    float minDistance = 0.0f;        // minimum centre-to-centre distance (m) from any other standalone POI
    std::map<std::string, float> minDistanceFromTags; // minimum centre-to-centre distance (m) from POIs with a given tag
};

// Dungeon room stamps (type "dungeon_room", Stage 5): what part they play in a layout and where
// their doorways are. A door is a 3 x 3 opening on the room's outer edge; `pos` is the local voxel
// at the bottom centre of the opening and `dir` the side it faces (N = -z, E = +x, S = +z, W = -x).
struct RoomDoor
{
    glm::ivec3 pos{0};
    Orientation dir = Orientation::North;
    std::vector<std::string> themeTags; // themes allowed to connect at this doorway (empty = inherit / any)
};
struct RoomInfo
{
    std::string role; // entrance, corridor, combat, treasure, boss
    std::vector<RoomDoor> doors;
};

// Town parts (type "town_part", docs/TOWNS.md): which district a part belongs to, free tags the
// layout scripts filter on, and the biomes whose towns may use it (empty = any).
struct TownPartInfo
{
    std::string district; // temple, market, crafting, farm, guild, guard, wall, house, ...
    std::vector<std::string> tags;
    std::vector<std::string> biomes;
    bool underground = false; // carved into rock: no leveling, no foundation skirt
};

struct StampMeta
{
    std::string id;
    std::string type;          // camp, ruin, shrine, outpost, village, dungeon_entrance
    std::vector<std::string> tags; // free-form tags for placement distance rules and scripting
    glm::ivec3 size{0};        // voxel bounds
    glm::ivec3 anchor{0};      // ground anchor (local), sits on terrain surface
    StampBlendRules blend;
    StampPlacementRules placement;
    std::vector<StampMarker> markers;
    std::vector<StampZone> zones;
    std::vector<StampDecoration> decorations;
    std::vector<StampVfx> vfx;
    std::optional<RoomInfo> room; // dungeon rooms only
    std::optional<TownPartInfo> town; // town parts only
    bool isDungeonRoom() const { return type == "dungeon_room"; }
    bool isTownPart() const { return type == "town_part"; }
    // Placed on its own as an overworld POI (not a dungeon room or a town part).
    bool isStandalonePoi() const { return !isDungeonRoom() && !isTownPart(); }
    bool hasTag(std::string_view tag) const;
};

struct StampBody
{
    glm::ivec3 size{0};
    std::vector<Voxel> voxels; // x + z*sx + y*sx*sz

    std::vector<u8> serialize() const;
    static std::optional<StampBody> deserialize(std::span<const u8> data);
};

struct StampParseResult
{
    std::optional<StampMeta> meta;
    std::string error;
};
StampParseResult parseStampMeta(std::string_view jsonText);

std::optional<StampMarkerType> stampMarkerTypeFromString(std::string_view s);

} // namespace bq
