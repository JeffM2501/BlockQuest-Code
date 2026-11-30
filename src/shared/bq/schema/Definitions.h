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
struct GameConfig {
    std::string name = "BlockQuest";
    u32 protocolVersion = 1;
    u16 defaultPort = 27015;
    u32 maxPlayers = 128;
    u32 tickRate = 20;
    u64 worldSeed = 0;
};

// ---- blocks/*.json ----------------------------------------------------------------
struct BlockDef {
    MaterialId id = 0;
    std::string name;
    bool solid = true;
    bool allowPartial = true; // may appear as partial-height block
    bool allowRamp = true;    // may appear as ramp / corner ramp
    u32 debugColor = 0xFF00FFFF; // RGBA until textures exist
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

} // namespace bq
