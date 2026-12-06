#pragma once
// Lakes and streams for the world generator (docs/WATER.md). Pure and deterministic like the rest
// of generation: every lake and stream is decided from hash(seed, region) and the natural terrain,
// so any column can ask about the water near it without knowing what was generated before.
//
// A lake region (water.lake_region metres square) holds at most one lake: a centre, a radius and a
// noisy shore. Its water level is a whole block under the lowest ground around the shore; inside
// the shore the ground is dug into a bowl, and a rim just outside is raised to hold the water.
// Lakes keep clear of POIs (their footprint and leveling band) and of each other (one per region,
// centred well inside it).
//
// apply() turns a terrain height into the water-shaped height plus the level of the top water
// cell (kNoWater for dry land). The world generator fills water from the ground up to that level.
#include "bq/worldgen/StampPlacer.h"
#include "bq/worldgen/TerrainShaper.h"
#include "bq/worldgen/WorldGenData.h"

#include <climits>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

namespace bq
{

inline constexpr i32 kNoWater = INT_MIN / 2;

enum class WaterKind : u8 { None = 0, Lake = 1, Stream = 2 };

struct Lake
{
    float cx = 0.0f, cz = 0.0f; // centre, world metres
    float radius = 0.0f;        // the long semi-axis (the lake is an ellipse with a noisy shore)
    float minor = 0.0f;         // the short semi-axis
    float axisX = 1.0f, axisZ = 0.0f; // unit direction of the long axis
    i32 level = 0;              // world y of the top water cell (surface 7/8 up it)
    i32 depth = 1;              // blocks of water at the centre
    u64 shoreSeed = 0;
    float reach() const;        // metres from the centre the lake (with its rim) can affect
};

// One stretch of a stream between two path points: the water surface is `level` along it.
struct StreamSegment
{
    float ax = 0.0f, az = 0.0f, bx = 0.0f, bz = 0.0f;
    i32 level = 0;
};

struct Stream
{
    std::vector<StreamSegment> segments;
    float width = 1.2f; // half width of the water, metres (the spring biome's stream_width)
    i32 depth = 1;      // blocks of water in the middle of the channel (stream_depth)
    // Ends in a pond (it stopped before reaching a lake): a small round pool there.
    bool pond = false;
    float pondX = 0.0f, pondZ = 0.0f, pondRadius = 0.0f;
    i32 pondLevel = 0;
    float minX = 0.0f, minZ = 0.0f, maxX = 0.0f, maxZ = 0.0f; // bounds including the banks
};

class WaterPlanner
{
public:
    WaterPlanner(u64 seed, const WorldGenData& data, const TerrainShaper& shaper, const StampPlacer& placer);

    bool enabled() const { return m_params.enabled && m_params.waterId != 0; }

    // The lakes and streams that may touch a world rectangle (inclusive), gathered once per column.
    struct Area
    {
        std::vector<Lake> lakes;
        std::vector<const Stream*> streams;
    };
    Area gather(i32 minX, i32 minZ, i32 maxX, i32 maxZ) const;

    // Shape a (POI-levelled) terrain height at the column (x, z) for the water in `area`.
    // Returns the top water cell's y, or kNoWater.
    i32 apply(const Area& area, i32 x, i32 z, float& height, WaterKind* kind = nullptr) const;

    // The lake in a region, if any (cached, thread-safe).
    std::optional<Lake> lakeInRegion(i32 rx, i32 rz) const;
    // The stream springing in a region, if any (cached, thread-safe).
    const Stream* streamInRegion(i32 rx, i32 rz) const;

private:
    std::optional<Lake> computeLake(i32 rx, i32 rz) const;
    std::optional<Stream> computeStream(i32 rx, i32 rz) const;
    float shoreNoise(const Lake& l, float x, float z) const;
    // Terrain height before water (natural, POI-levelled), for tracing streams.
    float landHeight(float x, float z) const;

    u64 m_seedLake, m_seedShore, m_seedStream;
    const WaterParams& m_params;
    const WorldGenData& m_data;
    const TerrainShaper& m_shaper;
    const StampPlacer& m_placer;
    float m_maxStreamWidth = 0.0f; // widest / longest any biome's streams may be, for gather()
    i32 m_maxStreamLength = 0;
    mutable std::mutex m_mutex;
    mutable std::unordered_map<u64, std::optional<Lake>> m_lakes;
    mutable std::unordered_map<u64, std::optional<Stream>> m_streams;
};

} // namespace bq
