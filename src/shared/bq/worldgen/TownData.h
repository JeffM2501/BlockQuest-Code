#pragma once
// Town and city definitions (docs/TOWNS.md). A town type is data plus a Lua layout script:
//
//   assets/data/towns/types/<id>.town.json   the definition (biomes, size, districts, themes, params)
//   assets/data/towns/scripts/<x>.lua   layout scripts: `return { layout = function(ctx) ... end }`
//   assets/data/towns/lib/<x>.lua       helpers the scripts `require("<x>")`
//   assets/data/towns/themes.json       block swaps that re-skin parts per biome
//   assets/data/towns/names.json        name styles: towns get a seeded name from one
//
// The parts themselves are stamps of type "town_part" (assets/stamps/towns/). Everything here is
// under assets:/data, so it is covered by the content hash both sides compare.
#include "bq/core/Types.h"
#include "bq/schema/Voxel.h"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bq::vfs
{
class Vfs;
}

namespace bq
{

class BlockRegistry;
class StampLibrary;

// The districts town parts belong to (docs/TOWNS.md). Scripts may use others; these are the ones
// the shipped parts and the Editor know. "civic" is for inns and shared buildings, "connector" for
// tunnels and corridors that only join parts.
inline constexpr std::array<const char*, 10> kTownDistricts = {
    "house", "temple", "market", "crafting", "farm", "guild", "guard", "wall", "civic", "connector"};

// Block swaps applied to every part a town of this theme places: planks become sandstone in the
// desert, thatch becomes slate in the snow. A swap whose target can't take a voxel's shape (a
// ramp of a block that forbids ramps) keeps the original block for that voxel.
struct TownTheme
{
    std::string id;
    std::vector<std::pair<std::string, std::string>> swaps; // block name -> block name
    struct Swap
    {
        MaterialId from = 0, to = 0;
        bool partialOk = true, rampOk = true; // the target's allow_partial / allow_ramp
    };
    std::vector<Swap> ids; // resolved
    // The voxel re-skinned (shape, height and orientation kept).
    Voxel apply(Voxel v) const;
    MaterialId map(MaterialId m) const
    {
        for (const auto& s : ids)
            if (s.from == m) return s.to;
        return m;
    }
};

// How towns of a style are named (names.json). A form is text with {list} placeholders, each
// replaced by an entry of that list: "{start}{end}" with start "Ash" and end "ford" = "Ashford".
// A form listed twice is picked twice as often.
struct TownNameStyle
{
    std::string id;
    std::vector<std::string> forms;
    std::map<std::string, std::vector<std::string>> lists;
};

// The people who live in a town (docs/TOWNS.md, "Townsfolk"). The server spawns them the first
// time a player comes near; they are npc creatures.
struct TownFolk
{
    i32 pedestrians = 0;                       // walk the roads and squares, day and night
    std::vector<std::string> pedestrianCreatures;
    i32 farmWorkers = 0;                       // per farm-district part: tend it by day, go into town at night
    std::vector<std::string> farmWorkerCreatures;
    float workStart = 7.0f, workEnd = 19.0f;   // hours of the day (0..24) farm workers are in the fields
    i32 guards = 0;                            // Stage 11: guards who patrol the roads, day and night (docs/FACTIONS.md#guards)
    std::vector<std::string> guardCreatures;
    bool any() const { return pedestrians > 0 || farmWorkers > 0 || guards > 0; }
};

struct TownDef
{
    std::string id, name;
    std::string tier = "town";            // hamlet, village, town, city (free text for scripts and UI)
    std::string script;                   // layout script name (assets:/data/towns/scripts/<script>.lua)
    std::vector<std::string> biomes;      // where it may be founded (empty = any)
    float weight = 1.0f;                  // relative pick chance among the types allowed in a biome
    i32 radius = 64;                      // half the side of the square it is laid out in (metres)
    float minRelief = 0.0f, maxRelief = 12.0f; // natural height range over that square (metres)
    i32 minParts = 4;                     // a layout that places fewer parts is dropped
    std::vector<std::string> districts;   // districts every layout must contain (tests, Editor)
    std::map<std::string, std::string> themes; // biome name -> theme id ("*" = any other biome)
    std::string paramsJson = "{}";        // free parameters handed to the script as ctx.params
    std::string names;                    // name style in names.json ("" = every town is called `name`)
    TownFolk folk;

    // Resolved by TownDatabase.
    std::string source;                   // the script's text
    std::string scriptPath;               // its virtual path (error messages)
};

class TownDatabase
{
public:
    // Parse one town definition / the themes file. Errors are appended, prefixed with `sourceName`.
    void parseTown(std::string_view json, const std::string& sourceName, std::vector<std::string>& errors);
    void parseThemes(std::string_view json, const std::string& sourceName, std::vector<std::string>& errors);
    void parseNames(std::string_view json, const std::string& sourceName, std::vector<std::string>& errors);
    // Add a script or library source by name (tests, and load()).
    void addScript(const std::string& name, std::string source) { m_scripts[name] = std::move(source); }
    void addLibrary(const std::string& name, std::string source) { m_libs[name] = std::move(source); }

    // Reads everything under assets:/data/towns and validates it. No towns directory = no towns.
    bool load(const vfs::Vfs& vfs, const StampLibrary& stamps, const BlockRegistry& blocks, std::string* error);
    // Resolves scripts and theme blocks and checks every script compiles. False with error.
    bool resolve(const StampLibrary& stamps, const BlockRegistry& blocks, std::string* error);

    const std::vector<TownDef>& towns() const { return m_towns; }
    const TownDef* find(std::string_view id) const;
    const TownTheme* theme(std::string_view id) const;
    // The theme a town of `def` uses in `biome` (nullptr = none).
    const TownTheme* themeFor(const TownDef& def, std::string_view biome) const;
    const std::string* library(std::string_view name) const;
    std::vector<std::string> scriptNames() const; // sorted
    std::vector<std::string> themeIds() const;    // in file order
    std::vector<std::string> nameStyleIds() const; // in file order
    const TownNameStyle* nameStyle(std::string_view id) const;
    // The name of a town of `def` founded with `seed` (deterministic; def.name without a style).
    std::string townName(const TownDef& def, u64 seed) const;
    // Adds `def` or replaces the town type with its id, resolving its script and checking its
    // themes against this database (the Editor's Town tab lays out the definition being edited).
    bool upsert(TownDef def, std::string* error);
    bool empty() const { return m_towns.empty(); }
    // Keep only one town type (client --only-town, the Editor's "Test in game").
    // With anyBiome, it may be founded in every biome.
    void keepOnly(std::string_view id, bool anyBiome = false);
    // Block ids by name, captured by resolve() (road and plaza blocks named by scripts).
    std::optional<MaterialId> block(std::string_view name) const;

private:
    std::vector<TownDef> m_towns;
    std::vector<TownTheme> m_themes;
    std::vector<TownNameStyle> m_nameStyles;
    std::map<std::string, std::string, std::less<>> m_scripts, m_libs;
    std::map<std::string, MaterialId, std::less<>> m_blocks;
};

} // namespace bq
