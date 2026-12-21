#pragma once
// Fishing (Stage 15 milestone 10; docs/SKILLS.md#fishing). assets:/data/fishing/*.json: the timings
// and the catch tables. A table covers some biomes and a range of water depths (cells of water
// under the surface where the bobber lands); its catches are fish, junk and rare finds, each with
// the fishing level it needs, a weight, the skill XP it pays and how hard it pulls when reeled.
#include "bq/core/Types.h"

#include <string>
#include <string_view>
#include <vector>

namespace bq
{
namespace vfs
{
class Vfs;
}

struct FishCatch
{
    std::string item;      // the item caught ("" with rumor: nothing but the note)
    u32 weight = 1;
    int skill = 1;         // the fishing level it needs
    u32 xp = 0;            // fishing skill XP
    float strength = 1.0f; // how fast the line strains while pulling (0.3..3)
    bool rumor = false;    // a bottle: its note tells a rumour
    bool rare = false;     // counts as a rare catch (OnFishCaught, achievements)
};

struct FishTable
{
    std::string id;
    std::vector<std::string> biomes; // biome names
    int minDepth = 1, maxDepth = 64; // water cells under the surface, inclusive
    std::vector<FishCatch> catches;
};

struct FishingConfig
{
    float range = 12.0f;                 // metres from the eye to the water
    double biteMin = 4.0, biteMax = 15.0; // seconds after the cast
    double hookWindow = 1.0;             // seconds to hook a bite
    double pullSeconds = 3.0;            // holding the whole time lands a fish this fast
    double strainRate = 0.45;            // line tension per second while pulling, x the catch's strength
    double easeRate = 0.6;               // tension per second let go while not pulling
    double slipRate = 0.08;              // progress lost per second while not pulling
    double reelTimeout = 12.0;           // a fish not landed by then gets away
    float moveTolerance = 1.0f;          // metres the angler may drift before the line comes in
};

class FishingDatabase
{
public:
    // Loads every assets:/data/fishing/*.json. None: an empty database (no fishing).
    bool load(const vfs::Vfs& vfs, std::string* error);
    bool parse(std::string_view json, std::string_view file, std::string* error); // adds one file
    // The table for this biome and depth (the first that fits), or null.
    const FishTable* table(std::string_view biome, int depth) const;
    const std::vector<FishTable>& tables() const { return m_tables; }
    const FishingConfig& config() const { return m_config; }
    void setConfig(const FishingConfig& c) { m_config = c; } // tests: faster bites
    bool empty() const { return m_tables.empty(); }

private:
    std::vector<FishTable> m_tables;
    FishingConfig m_config;
};

} // namespace bq
