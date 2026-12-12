#pragma once
// What a character has explored (Stage 10; docs/WORLD_MAP_AND_TRAVEL.md#exploration): fog-of-war
// cells (64 x 64 m, revealed within 96 m of the player) and the towns they have visited (by town
// region, so anyone with the world seed can look up the town's name and centre). The server owns
// it and saves it; clients get a copy in MapState and draw the world map from it.
#include "bq/core/Types.h"

#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace bq
{

inline constexpr i32 kMapCell = 64;          // metres per fog-of-war cell side
inline constexpr float kRevealRadius = 96.0f; // a cell is revealed when any of it is this close
inline constexpr size_t kMaxExploredCells = 60000;
inline constexpr size_t kMaxVisitedTowns = 512;

struct MapCell
{
    i16 x = 0, z = 0;
    bool operator==(const MapCell&) const = default;
};
struct MapCellHash
{
    size_t operator()(const MapCell& c) const { return (static_cast<size_t>(static_cast<u16>(c.x)) << 16) | static_cast<u16>(c.z); }
};

// The cell holding world position (x, z); clamped to the i16 range (about ±2000 km).
MapCell mapCellOf(float x, float z);

struct TownKey
{
    i32 regionX = 0, regionZ = 0; // the town planner's region
    bool operator==(const TownKey&) const = default;
};

class Exploration
{
public:
    bool explored(MapCell c) const { return m_cells.contains(c); }
    bool add(MapCell c); // false: already explored, or full
    // Reveals every cell within `radius` of (x, z); returns the ones that are new.
    std::vector<MapCell> reveal(float x, float z, float radius = kRevealRadius);
    size_t cellCount() const { return m_cells.size(); }
    const std::unordered_set<MapCell, MapCellHash>& cells() const { return m_cells; }

    bool visit(TownKey t); // false: already visited, or full
    bool visited(TownKey t) const;
    const std::vector<TownKey>& towns() const { return m_towns; }

    void clear();

    // Save forms (characters.explored, characters.towns_visited): little-endian i16 pairs, and
    // "x,z;x,z". Loading skips anything malformed.
    std::vector<u8> cellsBlob() const;
    void loadCells(std::span<const u8> blob);
    std::string townsText() const;
    void loadTowns(std::string_view text);

private:
    std::unordered_set<MapCell, MapCellHash> m_cells;
    std::vector<TownKey> m_towns;
};

} // namespace bq
