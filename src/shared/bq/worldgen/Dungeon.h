#pragma once
// Instanced dungeons (Stage 5; docs/DUNGEONS.md, ADR-0021).
//
// A dungeon definition (assets/data/dungeons/<id>.json) names pools of room stamps by role. Each
// instance assembles a layout from them with a seed: an entrance, a main chain of corridors and
// combat rooms ending in the boss room (the farthest room), and treasure rooms branching off it.
// Rooms join door to door (rotated in quarter turns), never overlap, and doorways left unused are
// walled up. DungeonGenerator turns the layout into voxels: solid rock with the rooms carved in.
// Everything depends only on (definition, stamps, seed), so clients build the same columns
// locally from the seed the server sends, exactly like overworld terrain.
#include "bq/world/BlockRegistry.h"
#include "bq/worldgen/ColumnSource.h"
#include "bq/worldgen/StampPlacer.h"

#include <glm/vec3.hpp>

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bq::vfs
{
class Vfs;
}

namespace bq
{

struct DungeonDef
{
    std::string id, name;
    int level = 1;
    int maxPlayers = 5;
    int roomsMin = 7, roomsMax = 9; // including entrance, boss and treasure rooms
    int treasureRooms = 1;
    std::map<std::string, std::vector<std::string>> pool; // role -> room stamp ids
    std::string wallBlock = "stone";
    std::string chestBlock = "chest";
    std::string barrierBlock = "barrier";
    std::vector<std::string> rewards; // loot tables every player in the instance gets when the boss dies
    // Stage 15: loot tables a Heroic clear adds, once a day per character (docs/DUNGEONS.md#heroic)
    std::vector<std::string> heroicRewards;
    std::string boss;                 // creature id of the boss (its death clears the dungeon)
    std::string script;               // Lua: encounter hooks (docs/DUNGEONS.md)
    std::string onGenerateScript;     // optional Lua script run when an instance is generated (onGenerate hook)
};

class DungeonDatabase
{
public:
    void parse(std::string_view json, const std::string& sourceName, std::vector<std::string>& errors);
    void validate(const StampLibrary& stamps, const BlockRegistry& blocks, std::vector<std::string>& errors) const;
    bool load(const vfs::Vfs& vfs, const StampLibrary& stamps, const BlockRegistry& blocks, std::string* error);
    const DungeonDef* find(std::string_view id) const;
    const std::vector<DungeonDef>& dungeons() const { return m_dungeons; }

private:
    std::vector<DungeonDef> m_dungeons;
};

struct DungeonRoom
{
    const CookedStamp* stamp = nullptr;
    PlacedStamp placed;           // rotation, footprint and height (regionX/Z unused)
    std::string role;
    std::string tag;              // "<role>_<index>": how scripts and spawners name the room
    int depth = 0;                // rooms from the entrance
    int parent = -1;
    struct Door
    {
        glm::ivec3 cell{0};       // world voxel at the bottom centre of the opening
        Orientation dir = Orientation::North;
        bool used = false;
        std::vector<std::string> themeTags; // themes allowed to connect at this doorway
    };
    std::vector<Door> doors;
    std::vector<std::string> activeThemes; // inherited theme constraint for untagged doors
    glm::ivec3 min{0}, max{0};    // world bounds (max exclusive)
    int entryDoor = -1;           // the door it was attached through (sealed during the boss fight)
    bool contains(float x, float y, float z) const
    {
        return x >= static_cast<float>(min.x) && x < static_cast<float>(max.x) && z >= static_cast<float>(min.z) && z < static_cast<float>(max.z) &&
            y >= static_cast<float>(min.y) - 1.0f && y < static_cast<float>(max.y);
    }
};

struct DungeonMarker
{
    WorldMarker marker;
    int room = 0;
};

struct DungeonZone
{
    WorldZone zone;
    int room = 0;
};

struct DungeonLayout
{
    u64 seed = 0;
    int attempts = 0;
    std::vector<std::string> themeTags; // portal theme filter used when assembling this layout
    std::vector<DungeonRoom> rooms; // rooms[0] is the entrance; the boss room is `bossRoom`
    int bossRoom = -1;
    std::vector<DungeonMarker> markers;
    std::vector<DungeonZone> zones;
    glm::vec3 spawn{0.0f};          // where arriving players stand (feet)
    glm::ivec3 min{0}, max{0};
    int roomAt(const glm::vec3& feet) const; // -1 if outside every room
};

// Assemble a layout. Returns nullopt (with `error`) if the pools can't make one in 16 tries.
// If `themeTags` is non-empty, only rooms matching those tags are used (unless a doorway's own
// themeTags overrides the theme for that transition).
std::optional<DungeonLayout> assembleDungeon(const DungeonDef& def, const StampLibrary& stamps, u64 seed, std::string* error = nullptr,
    const std::vector<std::string>& themeTags = {});

// Rock band the rooms are carved into (world y). Rooms sit with layer 0 at y = 0.
inline constexpr i32 kDungeonRockMin = -16;
inline constexpr i32 kDungeonRockMax = 48;

class DungeonGenerator final : public ColumnSource
{
public:
    DungeonGenerator(const DungeonDef& def, DungeonLayout layout, const BlockRegistry& blocks);

    std::vector<Chunk> generateColumn(ColumnCoord column) const override;
    std::vector<WorldCollider> columnColliders(ColumnCoord column) const override;
    float surfaceHeight(i32 x, i32 z) const override;
    u64 seed() const override { return m_layout.seed; }

    const DungeonDef& def() const { return m_def; }
    const DungeonLayout& layout() const { return m_layout; }
    // The 3 x 3 cells of a room's door opening (bottom row first).
    static std::vector<glm::ivec3> doorCells(const DungeonRoom::Door& d);
    Voxel wall() const { return m_wall; }
    Voxel barrier() const { return m_barrier; }

private:
    const DungeonDef& m_def;
    DungeonLayout m_layout;
    const BlockRegistry& m_blocks;
    Voxel m_wall, m_chest, m_barrier, m_lever;
};

} // namespace bq
