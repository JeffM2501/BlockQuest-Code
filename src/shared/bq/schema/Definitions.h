#pragma once
// Data-driven definitions loaded from assets/data/*.json. Stage 0 covers loading + validation;
// gameplay use arrives in later stages. See docs/SCHEMAS.md.
#include "bq/core/Types.h"
#include "bq/schema/Voxel.h"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bq {

// ---- game.json --------------------------------------------------------------------
struct NetworkConfig {
    float aoiRadius = 128.0f;          // metres: players see entities within this
    u32 snapshotBudgetBytes = 1100;    // entity-update bytes per client per tick
    u8 streamRadiusMax = 12;           // chunk columns streamed around a player (cap)
    u8 simRadius = 2;                  // columns the server keeps loaded (and hashes) around a player
    u32 streamBudgetBytes = 4096;      // chunk-stream bytes per client per tick
    double auditIntervalSeconds = 1.0; // per client: re-hash one random streamed column
    u32 spawnRadius = 6;               // players spawn spread around world spawn
};

// Pass/fail targets for scripts/run_load_test.ps1 (Stage 2 Definition of Done).
struct LoadTestTargets {
    double tickAvgMs = 10.0;
    double tickP99Ms = 25.0;
    double downKBps = 32.0;  // per player, steady state
    double upKBps = 4.0;
    double clientFrameP99Ms = 16.7;
};

struct GameConfig {
    std::string name = "BlockQuest";
    u32 protocolVersion = 1;
    u16 defaultPort = 27015;
    u32 maxPlayers = 128;
    u32 tickRate = 20;
    u64 worldSeed = 0;
    NetworkConfig network;
    LoadTestTargets loadTest;
};

// ---- blocks/*.json ----------------------------------------------------------------
// How a block is drawn. Cube blocks use the voxel shape bits (full/partial/ramp/corner) and hide
// their neighbours' faces; Post blocks are small centred props (torch, campfire) that hide nothing.
enum class BlockRender : u8 { None, Cube, Post };

struct BlockLight {
    float color[3] = {1.0f, 0.8f, 0.5f}; // linear RGB
    float radius = 8.0f;                 // metres; no light beyond this
    float intensity = 1.0f;
    float flicker = 0.0f;                // 0 = steady, 1 = strong campfire flicker
};

struct BlockDef {
    MaterialId id = 0;
    std::string name;
    bool solid = true;           // collides with players/creatures
    bool allowPartial = true;    // may appear as partial-height block
    bool allowRamp = true;       // may appear as ramp / corner ramp
    u32 debugColor = 0xFF00FFFF; // RGBA, 0xRRGGBBAA, until textures exist
    float tintNoise = 0.08f;     // per-voxel brightness variation (0..0.5)
    BlockRender render = BlockRender::Cube;
    float postWidth = 0.2f, postHeight = 0.7f; // metres, for BlockRender::Post
    std::optional<BlockLight> light;           // emissive blocks become point lights
};

// ---- items/*.json -----------------------------------------------------------------
enum class EquipSlot : u8 { None, Weapon, Offhand, Helm, Chest, Legs, Boots, Ring, Amulet };

struct ItemDef {
    std::string id;
    std::string name;
    EquipSlot slot = EquipSlot::None;
    u32 tier = 1;
    std::map<std::string, float> stats;   // e.g. { "damage": 12 }
    std::vector<std::string> parts;       // component part ids (blade, hilt, ...)
    std::string script;                   // optional Lua hook, "assets:/scripts/items/x.lua"
};

template <class T>
struct ParseResult {
    std::vector<T> items;
    std::vector<std::string> errors;
    bool ok() const { return errors.empty(); }
};

std::optional<GameConfig> parseGameConfig(std::string_view jsonText, std::string* error = nullptr);
ParseResult<BlockDef> parseBlockDefs(std::string_view jsonText);
ParseResult<ItemDef> parseItemDefs(std::string_view jsonText);

std::optional<EquipSlot> equipSlotFromString(std::string_view s);
// "#RRGGBB" or "#RRGGBBAA" -> 0xRRGGBBAA.
std::optional<u32> parseColor(std::string_view s);

} // namespace bq
