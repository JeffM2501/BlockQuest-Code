#pragma once
// Factions (Stage 11; docs/FACTIONS.md). assets:/data/factions/factions.json lists every faction:
// how it treats players and which factions it fights. Creatures name their faction; the server's
// `hostile` asks this database instead of the Stage 6A rule "npcs fight nobody, creatures fight
// players". Enemies are symmetric: listing B in A's enemies makes A an enemy of B too.
// Milestone 2: each character has a standing with every faction that tracks reputation, from
// `standing.min` to `standing.max`, read as tiers (Hostile .. Exalted); kills and quests change it.
#include "bq/core/Types.h"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bq
{
namespace vfs
{
class Vfs;
}

// How a faction's members treat players (before reputation, Stage 11 milestone 2).
enum class FactionAttitude : u8
{
    Neutral, // leaves players alone; players can't attack it
    Hostile, // fights players; players can attack it
};

struct FactionDef
{
    std::string id, name, description;
    FactionAttitude players = FactionAttitude::Neutral;
    std::vector<std::string> enemies; // as listed in the file (the matrix is symmetric)
    bool reputation = true;           // milestone 2: players have a standing with it (false: monsters)
    std::map<std::string, i32> killReputation; // killing a member changes these standings
    // Stage 12 milestone 11: a world guild ("guild" in the file; docs/FACTIONS.md#world-guilds).
    // Players don't join one: their standing is their place in it.
    struct Guild
    {
        std::vector<std::string> halls; // the town parts and POIs its staff stand in (stamp ids)
        std::string where;              // for players: where those halls are
    };
    std::optional<Guild> guild;
};

// A band of standing (milestone 2): from `from` up to the next tier's `from`.
struct StandingTier
{
    std::string id, name; // "hostile", "Hostile"
    i32 from = 0;
    double discount = 0.0; // milestone 3: off what this faction's vendors charge (0 .. 0.5)
    bool service = true;   // false: its npcs won't trade, talk, bind or carry you (Hostile)
};

class FactionDatabase
{
public:
    // A faction index; 0 is "none" (players, and creatures that name no faction).
    using Index = u16;
    static constexpr Index kNone = 0;
    static constexpr size_t kMaxFactions = 256;

    // Loads assets:/data/factions/factions.json. A missing file leaves the database empty.
    bool load(const vfs::Vfs& vfs, std::string* error);
    // From JSON text (tests).
    bool parse(std::string_view json, std::string* error);

    const FactionDef* find(std::string_view id) const;
    const FactionDef* at(Index i) const { return i == kNone || i > m_factions.size() ? nullptr : &m_factions[i - 1]; }
    Index index(std::string_view id) const; // kNone when unknown
    const std::vector<FactionDef>& factions() const { return m_factions; }
    bool empty() const { return m_factions.empty(); }

    // Whether members of a and b fight each other (false when either is kNone).
    bool enemies(Index a, Index b) const;
    // Whether members of f fight players (false for kNone).
    bool hostileToPlayers(Index f) const;

    // ---- standing (milestone 2) ----
    i32 minStanding() const { return m_minStanding; }
    i32 maxStanding() const { return m_maxStanding; }
    i32 clampStanding(i64 v) const;
    // Tiers from the lowest up; never empty once parsed.
    const std::vector<StandingTier>& tiers() const { return m_tiers; }
    // The tier a standing falls in (index into tiers()).
    size_t tierOf(i32 standing) const;
    const StandingTier& tierAt(i32 standing) const { return m_tiers[tierOf(standing)]; }
    // A tier's index by id; -1 when unknown.
    int tierIndex(std::string_view id) const;
    // Factions players have a standing with.
    std::vector<const FactionDef*> tracked() const;
    // Stage 12 milestone 11: the world guilds, in file order.
    std::vector<const FactionDef*> guilds() const;
    // Milestone 3: whether `standing` reaches tier `tierId` (unknown tiers: false).
    bool reaches(i32 standing, std::string_view tierId) const;

private:
    std::vector<FactionDef> m_factions;
    // Hostile (no service), Neutral (from -1000), Friendly (500; 5 % off), Honored (1500; 10 %), Exalted (2500; 15 %)
    static std::vector<StandingTier> defaultTiers();
    std::vector<StandingTier> m_tiers = defaultTiers();
    i32 m_minStanding = -3000, m_maxStanding = 3000;
    std::vector<bool> m_matrix; // n x n
};

const char* factionAttitudeName(FactionAttitude a);

} // namespace bq
