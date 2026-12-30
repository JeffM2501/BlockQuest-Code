#include "bq/worldgen/WorldGenerator.h"

#include "bq/world/Water.h"
#include "bq/worldgen/Noise.h"
#include "bq/worldgen/TownPlanner.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace bq
{

namespace
{

constexpr i32 kMargin = 5;                       // grid border around the column (trees + slopes)
constexpr i32 kGrid = kChunkSize + 2 * kMargin;  // 40 x 40 height samples per column

inline i32 roundToInt(float v) { return static_cast<i32>(std::floor(v + 0.5f)); }

struct ColumnBuffer
{
    std::vector<Voxel> voxels;
    ColumnBuffer() : voxels(static_cast<size_t>(kChunkRows) * kChunkVolume) {}
    void clear() { std::fill(voxels.begin(), voxels.end(), Voxel::air()); }
    static bool inRange(i32 wy) { return wy >= kWorldMinY && wy < kWorldMaxY; }
    size_t index(i32 lx, i32 wy, i32 lz) const
    {
        const i32 ry = wy - kWorldMinY;
        return static_cast<size_t>(ry / kChunkSize) * kChunkVolume + static_cast<size_t>(Chunk::index(lx, ry % kChunkSize, lz));
    }
    Voxel get(i32 lx, i32 wy, i32 lz) const { return inRange(wy) ? voxels[index(lx, wy, lz)] : Voxel::air(); }
    void set(i32 lx, i32 wy, i32 lz, Voxel v)
    {
        if (inRange(wy)) voxels[index(lx, wy, lz)] = v;
    }
};

} // namespace

WorldGenerator::WorldGenerator(u64 seed, const WorldGenData& data, const BlockRegistry& blocks, const StampLibrary& stamps)
    : m_seed(seed), m_data(data), m_blocks(blocks), m_shaper(seed, data), m_placer(seed, m_shaper, stamps), m_water(seed, data, m_shaper, m_placer), m_roads(data, m_shaper, m_placer, m_water), m_caves(seed, data.params.caves, [this](i32 x0, i32 z0, i32 size, CavePlanner::Surface& out)
{ caveSurface(x0, z0, size, out); }),
      m_seedTrees(gen::subSeed(seed, 0x7EE5)),
      m_seedFeatures(gen::subSeed(seed, 0xFEA7)) {}

float WorldGenerator::shapeLand(float natural, const std::vector<PlacedStamp>& placements, const std::vector<TownMound>& mounds,
    const std::vector<TownRoad>& streets, const RoadPlanner::Area& roads, i32 x, i32 z, bool* noRamps, float* roadEdge) const
{
    float h = applyMounds(levelHeight(natural, placements, x, z, noRamps), mounds, x, z);
    float street = 0.0f;
    h = gradeTownRoads(h, streets, placements, x, z, &street);
    if (roadEdge) *roadEdge = 1e9f;
    if (roads.segments.empty()) return h;
    float poi = street; // town streets and POI ground keep their own height
    for (const auto& p : placements) poi = std::max(poi, p.blendWeight(x, z));
    const float edge = m_roads.apply(roads, x, z, h, poi);
    if (roadEdge) *roadEdge = edge;
    return h;
}

float WorldGenerator::landHeight(i32 x, i32 z) const
{
    const float h = m_shaper.naturalHeight(static_cast<float>(x), static_cast<float>(z));
    return shapeLand(h, m_placer.placementsTouching(x, z, x, z), m_placer.moundsTouching(x, z, x, z), m_placer.roadsTouching(x, z, x, z),
        m_roads.gather(x, z, x, z), x, z, nullptr, nullptr);
}

std::vector<WorldCollider> WorldGenerator::columnColliders(ColumnCoord column) const
{
    constexpr i32 kPad = 8;
    const i32 x0 = column.x * kChunkSize, z0 = column.z * kChunkSize;
    const auto placements = m_placer.placementsTouching(x0 - kPad, z0 - kPad, x0 + kChunkSize + kPad - 1, z0 + kChunkSize + kPad - 1);
    return buildColumnColliders(column, placements);
}

void WorldGenerator::caveSurface(i32 x0, i32 z0, i32 size, CavePlanner::Surface& out) const
{
    // The same height grid as generateColumn (POI leveling, water shaping), shaped by the same
    // shapeSurface, so the planner knows the exact top cell of every column. The 4 m border covers
    // the shaping's 2-cell reach and the caves' 2 m distance from water.
    constexpr i32 kPad = 4;
    const i32 n = size + 2 * kPad;
    const size_t nn = static_cast<size_t>(n * n);
    const auto placements = m_placer.placementsTouching(x0 - kPad, z0 - kPad, x0 + size + kPad - 1, z0 + size + kPad - 1);
    const auto waterArea = m_water.gather(x0 - kPad, z0 - kPad, x0 + size + kPad - 1, z0 + size + kPad - 1);
    const auto roadArea = m_roads.gather(x0 - kPad, z0 - kPad, x0 + size + kPad - 1, z0 + size + kPad - 1);
    const auto mounds = m_placer.moundsTouching(x0 - kPad, z0 - kPad, x0 + size + kPad - 1, z0 + size + kPad - 1);
    const auto streets = m_placer.roadsTouching(x0 - kPad, z0 - kPad, x0 + size + kPad - 1, z0 + size + kPad - 1);
    std::vector<float> height(nn);
    std::vector<int> biome(nn);
    std::vector<u8> wet(nn, 0), noRamps(nn, 0), poi(nn, 0);
    for (i32 gz = 0; gz < n; ++gz)
        for (i32 gx = 0; gx < n; ++gx)
        {
            const i32 wx = x0 - kPad + gx, wz = z0 - kPad + gz;
            const size_t g = static_cast<size_t>(gz * n + gx);
            const auto smp = m_shaper.sample(static_cast<float>(wx), static_cast<float>(wz));
            bool flat = false;
            float h = shapeLand(smp.height, placements, mounds, streets, roadArea, wx, wz, &flat, nullptr);
            if (flat) noRamps[g] = 1;
            for (const auto& p : placements)
            {
                if (p.distanceToFootprint(static_cast<float>(wx) + 0.5f, static_cast<float>(wz) + 0.5f) < static_cast<float>(p.levelingRadius()) + 3.0f) poi[g] = 1;
            }
            wet[g] = m_water.apply(waterArea, wx, wz, h) != kNoWater ? 1 : 0;
            height[g] = h;
            biome[g] = smp.biome;
        }
    std::vector<i32> quarters, surface;
    std::vector<u8> gentle;
    std::vector<Voxel> shape;
    shapeSurface(n, height, biome, wet, noRamps, quarters, gentle, shape, surface);

    out.top.assign(static_cast<size_t>(size * size), 0);
    out.blocked.assign(static_cast<size_t>(size * size), 0);
    const float clear = m_data.params.caves.spawnClearance;
    for (i32 lz = 0; lz < size; ++lz)
        for (i32 lx = 0; lx < size; ++lx)
        {
            const size_t g = static_cast<size_t>((lz + kPad) * n + lx + kPad);
            const size_t c = static_cast<size_t>(lz * size + lx);
            out.top[c] = topSolidOf(surface[g], shape[g], wet[g] != 0);
            // No caves near POIs, near water (2 m), or around world spawn (caves.spawn_clearance).
            bool blocked = poi[g] != 0;
            for (i32 dz = -2; dz <= 2 && !blocked; ++dz)
                for (i32 dx = -2; dx <= 2 && !blocked; ++dx) blocked = wet[static_cast<size_t>(static_cast<i64>(g) + dz * n + dx)] != 0;
            const float sx = static_cast<float>(x0 + lx) + 0.5f, sz = static_cast<float>(z0 + lz) + 0.5f;
            if (sx * sx + sz * sz < clear * clear) blocked = true;
            out.blocked[c] = blocked ? 1 : 0;
        }
}

float WorldGenerator::surfaceHeight(i32 x, i32 z) const
{
    float h = landHeight(x, z);
    if (m_water.enabled()) m_water.apply(m_water.gather(x, z, x, z), x, z, h);
    return h;
}

i32 WorldGenerator::waterLevelAt(i32 x, i32 z) const
{
    if (!m_water.enabled()) return kNoWater;
    float h = landHeight(x, z);
    return m_water.apply(m_water.gather(x, z, x, z), x, z, h);
}

bool WorldGenerator::wetAt(i32 x, i32 z) const { return waterLevelAt(x, z) != kNoWater; }

Chunk WorldGenerator::generateChunk(ChunkCoord coord) const
{
    if (coord.y < kMinChunkY || coord.y > kMaxChunkY) return Chunk(coord);
    auto column = generateColumn({coord.x, coord.z});
    return std::move(column[static_cast<size_t>(coord.y - kMinChunkY)]);
}

// Stages 2-2c of generateColumn on any square height grid (n x n, x fastest): quantised heights,
// surface shapes (ramps, corners) and step helpers. Cells within 2 of the grid edge are left
// unshaped. Shared with caveSurface, so caves are planned against the exact ground.
void WorldGenerator::shapeSurface(i32 gn, const std::vector<float>& height, const std::vector<int>& biome, const std::vector<u8>& wet,
    const std::vector<u8>& noRamps, std::vector<i32>& quarters, std::vector<u8>& gentle, std::vector<Voxel>& shape, std::vector<i32>& surface) const
{
    const auto& biomes = m_data.biomes;
    // ---- 2. Quantise the surface: quarter partials on gentle slopes, ramps on moderate ones ----
    quarters.assign(static_cast<size_t>(gn * gn), 0);
    gentle.assign(static_cast<size_t>(gn * gn), 0);
    std::vector<u8> rampOk(static_cast<size_t>(gn * gn), 0);
    for (i32 gz = 1; gz < gn - 1; ++gz)
        for (i32 gx = 1; gx < gn - 1; ++gx)
        {
            const size_t g = static_cast<size_t>(gz * gn + gx);
            const float slope = std::max(std::abs(height[g + 1] - height[g - 1]), std::abs(height[g + gn] - height[g - gn])) * 0.5f;
            const auto& def = m_blocks.def(biomes[static_cast<size_t>(biome[g])].surfaceId);
            if (wet[g])
            {
                // Under water: whole blocks only (the bed height is already a whole number).
                quarters[g] = roundToInt(height[g]) * 4;
                continue;
            }
            if (slope < m_data.params.partialMaxSlope && def.allowPartial)
            {
                quarters[g] = roundToInt(height[g] * 4.0f);
                gentle[g] = 1;
            }
            else
            {
                quarters[g] = roundToInt(height[g]) * 4;
            }
            rampOk[g] = (slope >= m_data.params.partialMaxSlope && slope < m_data.params.rampMaxSlope && def.allowRamp && !noRamps[g]) ? 1 : 0;
        }

    // ---- 2b. Surface shapes: ramps / corner ramps where one side rises by exactly a block ---------
    // Decided from the original quantised heights so every chunk agrees on its neighbours' shapes.
    shape.assign(static_cast<size_t>(gn * gn), Voxel::air());
    for (i32 gz = 2; gz < gn - 2; ++gz)
        for (i32 gx = 2; gx < gn - 2; ++gx)
        {
            const size_t g = static_cast<size_t>(gz * gn + gx);
            const i32 s = quarters[g];
            if (!rampOk[g] || (s & 3) != 0) continue;
            const MaterialId surfaceMat = biomes[static_cast<size_t>(biome[g])].surfaceId;
            const i32 hiLevel = s + 4;
            const bool n = quarters[g - gn] >= hiLevel, so = quarters[g + gn] >= hiLevel;
            const bool e = quarters[g + 1] >= hiLevel, w = quarters[g - 1] >= hiLevel;
            const int cardinals = int(n) + int(so) + int(e) + int(w);
            if (cardinals == 1)
            {
                const Orientation o = n ? Orientation::North : e ? Orientation::East :
                    so                                           ? Orientation::South :
                                                                   Orientation::West;
                shape[g] = Voxel::make(surfaceMat, VoxelShape::Ramp, HeightLevel::Full, o);
            }
            else if (cardinals == 2 && !(n && so) && !(e && w))
            {
                const Orientation o = (n && e) ? Orientation::North : (e && so) ? Orientation::East :
                    (so && w)                                                   ? Orientation::South :
                                                                                  Orientation::West;
                shape[g] = Voxel::make(surfaceMat, VoxelShape::InnerCorner, HeightLevel::Full, o);
            }
            else if (cardinals == 0)
            {
                const bool ne = quarters[g - gn + 1] >= hiLevel, se = quarters[g + gn + 1] >= hiLevel;
                const bool sw = quarters[g + gn - 1] >= hiLevel, nw = quarters[g - gn - 1] >= hiLevel;
                if (int(ne) + int(se) + int(sw) + int(nw) == 1)
                {
                    const Orientation o = ne ? Orientation::North : se ? Orientation::East :
                        sw                                             ? Orientation::South :
                                                                         Orientation::West;
                    shape[g] = Voxel::make(surfaceMat, VoxelShape::OuterCorner, HeightLevel::Full, o);
                }
            }
        }

    // ---- 2c. Step helpers: split rises the ramps didn't cover into walkable steps ------------
    // A cell at the foot of a 0.75 - 1.5 m rise is raised by up to 0.5 m with a partial block, so a
    // 1 m step becomes 0.5 + 0.5 and characters auto-step it instead of having to jump. Only
    // looks at the original heights (pure, chunk-independent). Cliffs (> 1.5 m) stay cliffs.
    surface.assign(static_cast<size_t>(gn * gn), 0);
    for (i32 gz = 2; gz < gn - 2; ++gz)
        for (i32 gx = 2; gx < gn - 2; ++gx)
        {
            const size_t g = static_cast<size_t>(gz * gn + gx);
            const i32 s = quarters[g];
            surface[g] = s;
            if (!shape[g].isEmpty() || wet[g]) continue;
            if (!m_blocks.def(biomes[static_cast<size_t>(biome[g])].surfaceId).allowPartial) continue;
            const i32 maxUp = std::max({quarters[g - gn] - s, quarters[g + gn] - s, quarters[g + 1] - s, quarters[g - 1] - s});
            if (maxUp > 2 && maxUp <= 6) surface[g] = s + std::min(2, maxUp - 2);
        }
}

i32 WorldGenerator::topSolidOf(i32 s, const Voxel& shape, bool wet)
{
    const i32 k = floorDiv(s, 4), f = s - 4 * k;
    if (f > 0) return k;                       // a partial block on top
    if (!wet && !shape.isEmpty()) return k;    // a ramp or corner on top
    return k - 1;
}

std::vector<Chunk> WorldGenerator::generateColumn(ColumnCoord col) const
{
    const auto& params = m_data.params;
    const auto& biomes = m_data.biomes;
    const i32 bx = col.x * kChunkSize, bz = col.z * kChunkSize;

    const auto placements = m_placer.placementsTouching(bx - kMargin, bz - kMargin, bx + kChunkSize + kMargin, bz + kChunkSize + kMargin);
    const auto waterArea = m_water.gather(bx - kMargin, bz - kMargin, bx + kChunkSize + kMargin, bz + kChunkSize + kMargin);
    const auto roadArea = m_roads.gather(bx - kMargin, bz - kMargin, bx + kChunkSize + kMargin, bz + kChunkSize + kMargin);
    const auto mounds = m_placer.moundsTouching(bx - kMargin, bz - kMargin, bx + kChunkSize + kMargin, bz + kChunkSize + kMargin);
    const auto streets = m_placer.roadsTouching(bx - kMargin, bz - kMargin, bx + kChunkSize + kMargin, bz + kChunkSize + kMargin);
    const WaterParams& wp = params.water;

    // ---- 1. Height grid with POI leveling ---------------------------------------------------
    std::vector<float> height(kGrid * kGrid);
    std::vector<int> biome(kGrid * kGrid);
    std::vector<u8> nearPoi(kGrid * kGrid, 0), noRamps(kGrid * kGrid, 0);
    std::vector<i32> waterLevel(kGrid * kGrid, kNoWater);
    std::vector<WaterKind> waterKind(kGrid * kGrid, WaterKind::None);
    std::vector<float> roadEdge(kGrid * kGrid, 1e9f); // metres from the nearest overworld road's edge (negative on it)
    for (i32 gz = 0; gz < kGrid; ++gz)
        for (i32 gx = 0; gx < kGrid; ++gx)
        {
            const i32 wx = bx - kMargin + gx, wz = bz - kMargin + gz;
            const auto s = m_shaper.sample(static_cast<float>(wx), static_cast<float>(wz));
            const size_t g = static_cast<size_t>(gz * kGrid + gx);
            bool flat = false;
            float h = shapeLand(s.height, placements, mounds, streets, roadArea, wx, wz, &flat, &roadEdge[g]);
            if (flat) noRamps[g] = 1;
            for (const auto& p : placements)
            {
                const float d = p.distanceToFootprint(static_cast<float>(wx) + 0.5f, static_cast<float>(wz) + 0.5f);
                if (d < static_cast<float>(p.levelingRadius()) + 3.0f) nearPoi[g] = 1;
            }
            waterLevel[g] = m_water.apply(waterArea, wx, wz, h, &waterKind[g]);
            height[g] = h;
            biome[g] = s.biome;
        }
    auto wet = [&](size_t g)
    { return waterLevel[g] != kNoWater; };
    // Columns with water within 2 m: caves stay away (a lake must not drain into a tunnel).
    std::vector<u8> nearWater(kGrid * kGrid, 0);
    for (i32 gz = 2; gz < kGrid - 2; ++gz)
        for (i32 gx = 2; gx < kGrid - 2; ++gx)
            for (i32 dz = -2; dz <= 2 && !nearWater[static_cast<size_t>(gz * kGrid + gx)]; ++dz)
                for (i32 dx = -2; dx <= 2; ++dx)
                    if (wet(static_cast<size_t>((gz + dz) * kGrid + gx + dx)))
                    {
                        nearWater[static_cast<size_t>(gz * kGrid + gx)] = 1;
                        break;
                    }

    // ---- 2. Quantise the surface, shapes and step helpers (shapeSurface) -------------------------
    std::vector<u8> wetGrid(kGrid * kGrid, 0);
    for (size_t g = 0; g < wetGrid.size(); ++g) wetGrid[g] = wet(g) ? 1 : 0;
    std::vector<i32> quarters, surface;
    std::vector<u8> gentle;
    std::vector<Voxel> shape;
    shapeSurface(kGrid, height, biome, wetGrid, noRamps, quarters, gentle, shape, surface);

    auto inChunkCell = [](i32 lx, i32 lz)
    { return lx >= 0 && lz >= 0 && lx < kChunkSize && lz < kChunkSize; };
    thread_local ColumnBuffer buf;
    buf.clear();
    std::vector<i32> topSolid(kChunkSize * kChunkSize);

    // A one-block step down to neighbouring water: the top cell slopes to meet it. A corner dips
    // when any column sharing it is one block lower; a bigger drop beside it stays a fall.
    auto stepRamp = [&](size_t g)
    {
        const i32 lvl = waterLevel[g];
        auto lower = [&](i32 dx, i32 dz)
        {
            const size_t n = static_cast<size_t>(static_cast<i64>(g) + dz * kGrid + dx);
            return wet(n) && waterLevel[n] == lvl - 1;
        };
        for (const auto& d : {std::array<i32, 2>{1, 0}, {-1, 0}, {0, 1}, {0, -1}})
        {
            const size_t n = static_cast<size_t>(static_cast<i64>(g) + d[1] * kGrid + d[0]);
            if (wet(n) && waterLevel[n] < lvl - 1) return water::make(wp.waterId, 0);
        }
        unsigned low = 0;
        for (unsigned k = 0; k < 4; ++k)
        {
            const i32 sx = (k & 1) ? 1 : -1, sz = (k & 2) ? 1 : -1;
            if (lower(sx, 0) || lower(0, sz) || lower(sx, sz)) low |= 1u << k;
        }
        return water::slopedSource(wp.waterId, low);
    };

    // A drop of two or more blocks from neighbouring water: the column at the foot of it holds
    // water up to the upper surface, so the stream pours down the face as a fall instead of
    // stopping at the edge with the bed bare below it.
    auto fallTop = [&](size_t g)
    {
        i32 t = waterLevel[g];
        for (const auto& d : {std::array<i32, 2>{1, 0}, {-1, 0}, {0, 1}, {0, -1}})
        {
            const size_t n = static_cast<size_t>(static_cast<i64>(g) + d[1] * kGrid + d[0]);
            if (wet(n) && waterLevel[n] > waterLevel[g] + 1) t = std::max(t, waterLevel[n]);
        }
        return t;
    };

    // ---- 3. Terrain columns ----------------------------------------------------------------
    const MaterialId stone = params.stoneId;
    for (i32 lz = 0; lz < kChunkSize; ++lz)
        for (i32 lx = 0; lx < kChunkSize; ++lx)
        {
            const size_t g = static_cast<size_t>((lz + kMargin) * kGrid + (lx + kMargin));
            const auto& b = biomes[static_cast<size_t>(biome[g])];
            const i32 s = surface[g];
            const i32 k = floorDiv(s, 4), f = s - 4 * k;
            const i32 top = f > 0 ? k : k - 1;
            topSolid[static_cast<size_t>(lz * kChunkSize + lx)] = top;
            for (i32 wy = kWorldMinY; wy <= top; ++wy)
            {
                MaterialId m = stone;
                if (wy == top) m = b.surfaceId;
                else if (wy >= top - b.subsurfaceDepth) m = b.subsurfaceId;
                buf.set(lx, wy, lz, Voxel::make(m));
            }
            if (wet(g))
            {
                // Lake or stream bed, then still water up to the level.
                buf.set(lx, top, lz, Voxel::make(waterKind[g] == WaterKind::Lake ? wp.lakeBedId : wp.streamBedId));
                const i32 fall = fallTop(g);
                for (i32 wy = top + 1; wy <= fall; ++wy) buf.set(lx, wy, lz, water::make(wp.waterId, 0));
                if (top < waterLevel[g] && fall == waterLevel[g])
                    if (const Voxel ramp = stepRamp(g); ramp.shape() != VoxelShape::Full)
                    {
                        buf.set(lx, waterLevel[g], lz, ramp);
                        if (top == waterLevel[g] - 1)
                        {
                            // The slope dips below its cell: dig the bed a block deeper under it.
                            buf.set(lx, top, lz, water::make(wp.waterId, 0));
                            buf.set(lx, top - 1, lz, Voxel::make(waterKind[g] == WaterKind::Lake ? wp.lakeBedId : wp.streamBedId));
                            topSolid[static_cast<size_t>(lz * kChunkSize + lx)] = top - 1;
                        }
                    }
            }
            else if (f > 0)
            {
                buf.set(lx, k, lz, Voxel::make(b.surfaceId, VoxelShape::Partial, static_cast<HeightLevel>(f - 1)));
                buf.set(lx, k - 1, lz, Voxel::make(b.subsurfaceId));
            }
            else if (!shape[g].isEmpty())
            {
                buf.set(lx, k, lz, shape[g]);
                buf.set(lx, k - 1, lz, Voxel::make(b.subsurfaceId));
                topSolid[static_cast<size_t>(lz * kChunkSize + lx)] = k;
            }
        }

    // ---- 4. Caves: only systems that reach the surface, planned per region (CavePlanner) -------
    std::shared_ptr<const CaveRegion> caves;
    if (m_caves.enabled())
    {
        caves = m_caves.regionAt(bx, bz); // caves.region is a multiple of the chunk size
        for (i32 lz = 0; lz < kChunkSize; ++lz)
            for (i32 lx = 0; lx < kChunkSize; ++lx)
            {
                const CaveColumn* cc = caves->column(bx + lx, bz + lz);
                if (!cc) continue;
                for (const auto& [a, b] : cc->air)
                    for (i32 wy = a; wy <= b; ++wy) buf.set(lx, wy, lz, Voxel::air());
                for (const auto& [wy, o] : cc->ramps)
                {
                    // Entrance ramps keep the ground's material where they cut through it.
                    const Voxel was = buf.get(lx, wy, lz);
                    MaterialId m = was.isEmpty() ? params.stoneId : was.material();
                    if (!m_blocks.def(m).solid || !m_blocks.def(m).allowRamp) m = params.stoneId;
                    buf.set(lx, wy, lz, Voxel::make(m, VoxelShape::Ramp, HeightLevel::Full, static_cast<Orientation>(o)));
                }
                if (cc->entrance)
                {
                    i32& top = topSolid[static_cast<size_t>(lz * kChunkSize + lx)];
                    while (top > kWorldMinY && buf.get(lx, top, lz).isEmpty()) --top;
                }
            }
        // A surface ramp whose high side a cave mouth opened would lean on air: it goes (the ground
        // there drops a block, like the mouth beside it). Neighbours in other chunks are read from
        // the plan, so both sides agree.
        static constexpr i32 kHighX[4] = {0, 1, 0, -1}, kHighZ[4] = {-1, 0, 1, 0}; // Orientation order
        auto carved = [&](i32 wx, i32 wy, i32 wz)
        {
            const CaveColumn* cc = caves->column(wx, wz);
            if (!cc) return false;
            for (const auto& [a, b] : cc->air)
                if (wy >= a && wy <= b) return true;
            return false;
        };
        for (i32 lz = 0; lz < kChunkSize; ++lz)
            for (i32 lx = 0; lx < kChunkSize; ++lx)
            {
                i32& top = topSolid[static_cast<size_t>(lz * kChunkSize + lx)];
                const Voxel v = buf.get(lx, top, lz);
                if (v.shape() != VoxelShape::Ramp) continue;
                const int o = static_cast<int>(v.orientation());
                if (!carved(bx + lx + kHighX[o], top, bz + lz + kHighZ[o])) continue;
                buf.set(lx, top, lz, Voxel::air());
                while (top > kWorldMinY && buf.get(lx, top, lz).isEmpty()) --top;
            }
    }
    // ---- 4b. Town roads and plazas: the top block takes the road's material (docs/TOWNS.md) -------
    // Decided on the whole grid (margin too), so no tree root in the margin stands on a road.
    const auto roads = m_placer.roadsTouching(bx - kMargin, bz - kMargin, bx + kChunkSize + kMargin, bz + kChunkSize + kMargin);
    if (!roads.empty())
        for (i32 gz = 0; gz < kGrid; ++gz)
            for (i32 gx = 0; gx < kGrid; ++gx)
            {
                const size_t g = static_cast<size_t>(gz * kGrid + gx);
                const i32 wx = bx - kMargin + gx, wz = bz - kMargin + gz;
                const TownRoad* road = nullptr;
                for (const auto& r : roads)
                    if (r.covers(wx, wz))
                    {
                        road = &r;
                        break;
                    }
                if (!road || wet(g)) continue;
                nearPoi[g] = 1; // no trees, plants or ore on the road
                const i32 lx = gx - kMargin, lz = gz - kMargin;
                if (!inChunkCell(lx, lz)) continue;
                const i32 top = topSolid[static_cast<size_t>(lz * kChunkSize + lx)];
                const Voxel v = buf.get(lx, top, lz);
                if (v.isEmpty() || v.material() != biomes[static_cast<size_t>(biome[g])].surfaceId) continue; // only the ground itself
                const auto& def = m_blocks.def(road->block);
                const bool shapeOk = v.shape() == VoxelShape::Full || (v.shape() == VoxelShape::Partial ? def.allowPartial : def.allowRamp);
                if (shapeOk) buf.set(lx, top, lz, Voxel::make(road->block, v.shape(), v.height(), v.orientation()));
            }

    // ---- 4c. Overworld roads (docs/WORLDGEN.md#roads): the ground on the road takes the road's block,
    // except under water (fords) and under a bridge's deck. Nothing grows on or right beside them.
    if (!roadArea.empty())
        for (i32 gz = 0; gz < kGrid; ++gz)
            for (i32 gx = 0; gx < kGrid; ++gx)
            {
                const size_t g = static_cast<size_t>(gz * kGrid + gx);
                const i32 wx = bx - kMargin + gx, wz = bz - kMargin + gz;
                const bool bridged = RoadPlanner::bridgeAt(roadArea, wx, wz) != nullptr;
                if (roadEdge[g] < 1.5f || bridged) nearPoi[g] = 1;
                if (bridged || roadEdge[g] > 0.0f || wet(g)) continue;
                const i32 lx = gx - kMargin, lz = gz - kMargin;
                if (!inChunkCell(lx, lz)) continue;
                const i32 top = topSolid[static_cast<size_t>(lz * kChunkSize + lx)];
                const Voxel v = buf.get(lx, top, lz);
                if (v.isEmpty() || v.material() != biomes[static_cast<size_t>(biome[g])].surfaceId) continue; // only the ground itself
                const MaterialId block = m_roads.blockFor(biome[g]);
                const auto& def = m_blocks.def(block);
                const bool shapeOk = v.shape() == VoxelShape::Full || (v.shape() == VoxelShape::Partial ? def.allowPartial : def.allowRamp);
                if (shapeOk) buf.set(lx, top, lz, Voxel::make(block, v.shape(), v.height(), v.orientation()));
            }

    // No trees on or right beside a cave mouth (decided on the grid, so chunks agree; entrances
    // stay inside their region, so a margin column in another region is never one).
    auto nearEntrance = [&](i32 wx, i32 wz)
    {
        if (!caves) return false;
        for (i32 dz = -1; dz <= 1; ++dz)
            for (i32 dx = -1; dx <= 1; ++dx)
                if (const CaveColumn* cc = caves->column(wx + dx, wz + dz); cc && cc->entrance) return true;
        return false;
    };

    // ---- 5. Trees (roots may sit in the margin so canopies cross chunk borders) -------------
    struct Tree { i32 lx, lz, base, trunk; u64 hash; TreeStyle style; MaterialId logId, leavesId; };
    std::vector<Tree> trees;
    for (i32 gz = kMargin - 4; gz <= kMargin + kChunkSize + 3; ++gz)
        for (i32 gx = kMargin - 4; gx <= kMargin + kChunkSize + 3; ++gx)
        {
            const size_t g = static_cast<size_t>(gz * kGrid + gx);
            const auto& b = biomes[static_cast<size_t>(biome[g])];
            if (b.treeDensity <= 0.0f || nearPoi[g]) continue;
            // Allow trees on flat ground AND gentle-to-moderate slopes (like mountain/hill sides),
            // just skip ramps and wet/adjacent-wet cells.
            if (!shape[g].isEmpty()) continue;
            const bool gentleFlat = gentle[g] && surface[g] == quarters[g] && (quarters[g] & 3) == 0;
            if (!gentleFlat)
            {
                const i32 sx = quarters[g + 1] - quarters[g - 1];
                const i32 sz = quarters[g + kGrid] - quarters[g - kGrid];
                if (std::abs(sx) > 8 || std::abs(sz) > 8) continue; // skip sheer cliffs
            }
            if (wet(g) || wet(g - 1) || wet(g + 1) || wet(g - kGrid) || wet(g + kGrid)) continue;
            const i32 wx = bx - kMargin + gx, wz = bz - kMargin + gz;
            if (nearEntrance(wx, wz)) continue;
            const u64 h = gen::hashCoords(m_seedTrees, wx, wz);
            if (gen::hashToUnit(h) >= b.treeDensity) continue;

            // Pick a tree variant from the biome's weighted list (or legacy defaults).
            TreeStyle style = TreeStyle::Oak;
            MaterialId logId = b.treeLogId;
            MaterialId leavesId = b.treeLeavesId;
            i32 hMin = 4, hMax = 6;
            if (!b.trees.empty())
            {
                float total = 0.0f;
                for (const auto& tv : b.trees) total += tv.weight;
                const TreeVariant* picked = &b.trees[0];
                if (total > 0.0f)
                {
                    float roll = static_cast<float>(gen::hashToUnit(gen::mix64(h ^ 0xA51B5E3ull))) * total;
                    for (const auto& tv : b.trees)
                    {
                        if (tv.weight <= 0.0f) continue;
                        picked = &tv;
                        if ((roll -= tv.weight) < 0.0f) break;
                    }
                }
                style = picked->style;
                logId = picked->logId;
                leavesId = picked->leavesId;
                hMin = picked->heightMin;
                hMax = picked->heightMax;
            }
            const i32 span = std::max(1, hMax - hMin + 1);
            const i32 trunk = hMin + static_cast<i32>((h >> 8) % static_cast<u64>(span));
            // The first cell above whole ground. On a partial top that's the partial's own cell: the
            // lowest log replaces it (placeRoot), so the trunk reaches the ground.
            const i32 base = floorDiv(surface[g], 4);
            trees.push_back({gx - kMargin, gz - kMargin, base, trunk, h, style, logId, leavesId});
        }
    auto inChunk = [](i32 lx, i32 lz)
    { return lx >= 0 && lz >= 0 && lx < kChunkSize && lz < kChunkSize; };
    auto placeLog = [&](i32 lx, i32 wy, i32 lz, MaterialId logId)
    {
        if (inChunk(lx, lz) && buf.get(lx, wy, lz).isEmpty()) buf.set(lx, wy, lz, Voxel::make(logId));
    };
    auto placeRoot = [&](const Tree& t)
    {
        if (inChunk(t.lx, t.lz) && buf.get(t.lx, t.base, t.lz).shape() == VoxelShape::Partial) buf.set(t.lx, t.base, t.lz, Voxel::make(t.logId));
    };
    auto placeLeaf = [&](i32 lx, i32 wy, i32 lz, MaterialId leavesId)
    {
        if (inChunk(lx, lz) && buf.get(lx, wy, lz).isEmpty()) buf.set(lx, wy, lz, Voxel::make(leavesId));
    };
    auto blob = [&](i32 cx, i32 cy, i32 cz, i32 rx, i32 ry, i32 rz, u64 seed, MaterialId leavesId, float trim = 0.25f)
    {
        for (i32 dy = -ry; dy <= ry; ++dy)
            for (i32 dz = -rz; dz <= rz; ++dz)
                for (i32 dx = -rx; dx <= rx; ++dx)
                {
                    const float nx = static_cast<float>(dx) / std::max(1.0f, static_cast<float>(rx) + 0.35f);
                    const float ny = static_cast<float>(dy) / std::max(1.0f, static_cast<float>(ry) + 0.35f);
                    const float nz = static_cast<float>(dz) / std::max(1.0f, static_cast<float>(rz) + 0.35f);
                    const float d2 = nx * nx + ny * ny + nz * nz;
                    if (d2 > 1.0f) continue;
                    const u64 lh = gen::mix64(seed ^ (static_cast<u64>(dx + 8) * 73856093u) ^ (static_cast<u64>(dy + 8) * 19349663u) ^ (static_cast<u64>(dz + 8) * 83492791u));
                    if (d2 > 1.0f - trim && gen::hashToUnit(lh) < 0.45f) continue;
                    placeLeaf(cx + dx, cy + dy, cz + dz, leavesId);
                }
    };

    // Pass 1: trunks and branches (always take priority over leaves).
    for (const auto& t : trees)
    {
        const i32 dirX = (t.hash & 1u) ? 1 : -1;
        const i32 dirZ = (t.hash & 2u) ? 1 : -1;
        placeRoot(t);
        switch (t.style)
        {
            case TreeStyle::Oak:
            case TreeStyle::Maple:
            {
                for (i32 y = 0; y < t.trunk; ++y) placeLog(t.lx, t.base + y, t.lz, t.logId);
                // Optional spreading limb on taller oaks/maples.
                if (t.trunk >= 5 && ((t.hash >> 16) % 3u) != 0u)
                {
                    const i32 by = t.base + t.trunk - 2;
                    placeLog(t.lx + dirX, by, t.lz, t.logId);
                    placeLog(t.lx + dirX, by + 1, t.lz, t.logId);
                }
                if (t.style == TreeStyle::Maple && t.trunk >= 6)
                {
                    const i32 by = t.base + t.trunk - 3;
                    placeLog(t.lx, by, t.lz + dirZ, t.logId);
                }
                break;
            }
            case TreeStyle::Beech:
            {
                // Graceful trunk with a gentle lean near the top.
                const i32 lean = ((t.hash >> 14) % 3u == 0u) ? dirX : 0;
                for (i32 y = 0; y < t.trunk; ++y)
                {
                    const i32 ox = (lean != 0 && y >= t.trunk * 2 / 3) ? lean : 0;
                    placeLog(t.lx + ox, t.base + y, t.lz, t.logId);
                }
                break;
            }
            case TreeStyle::Eucalyptus:
            {
                // Tall slender curving trunk.
                i32 ox = 0, oz = 0;
                for (i32 y = 0; y < t.trunk; ++y)
                {
                    if (y == t.trunk / 2) ox = dirX;
                    if (y == t.trunk * 3 / 4 && ((t.hash >> 18) & 1u)) oz = dirZ;
                    placeLog(t.lx + ox, t.base + y, t.lz + oz, t.logId);
                }
                break;
            }
            case TreeStyle::Pine:
            case TreeStyle::Spruce:
            case TreeStyle::Scrub:
            default:
                for (i32 y = 0; y < t.trunk; ++y) placeLog(t.lx, t.base + y, t.lz, t.logId);
                break;
        }
    }

    // Pass 2: canopies shaped by each tree's species/style.
    for (const auto& t : trees)
    {
        const i32 top = t.base + t.trunk;
        const i32 dirX = (t.hash & 1u) ? 1 : -1;
        const i32 dirZ = (t.hash & 2u) ? 1 : -1;
        switch (t.style)
        {
            case TreeStyle::Oak:
            {
                // Broad, slightly asymmetric multi-lobe rounded crown.
                blob(t.lx, top - 1, t.lz, 2, 2, 2, t.hash ^ 11u, t.leavesId, 0.3f);
                if (t.trunk >= 5 && ((t.hash >> 16) % 3u) != 0u)
                    blob(t.lx + dirX, top, t.lz, 2, 1, 2, t.hash ^ 29u, t.leavesId, 0.35f);
                if ((t.hash >> 22) & 1u)
                    blob(t.lx - dirX, top - 1, t.lz + dirZ, 1, 1, 1, t.hash ^ 53u, t.leavesId, 0.25f);
                break;
            }
            case TreeStyle::Maple:
            {
                // Full, wide layered dome with warm spreading lobes.
                blob(t.lx, top - 1, t.lz, 3, 2, 3, t.hash ^ 17u, t.leavesId, 0.35f);
                blob(t.lx, top + 1, t.lz, 2, 1, 2, t.hash ^ 31u, t.leavesId, 0.3f);
                blob(t.lx + dirX, top - 2, t.lz + dirZ, 2, 1, 2, t.hash ^ 61u, t.leavesId, 0.4f);
                break;
            }
            case TreeStyle::Beech:
            {
                // High airy rounded canopy perched on a tall smooth trunk.
                const i32 ox = ((t.hash >> 14) % 3u == 0u) ? dirX : 0;
                blob(t.lx + ox, top - 1, t.lz, 3, 2, 3, t.hash ^ 23u, t.leavesId, 0.4f);
                blob(t.lx + ox, top + 1, t.lz, 2, 1, 2, t.hash ^ 41u, t.leavesId, 0.3f);
                break;
            }
            case TreeStyle::Eucalyptus:
            {
                // Sparse high tuft(s) at the tip of the curving trunk.
                const i32 ox = dirX;
                const i32 oz = ((t.hash >> 18) & 1u) ? dirZ : 0;
                blob(t.lx + ox, top, t.lz + oz, 2, 2, 2, t.hash ^ 37u, t.leavesId, 0.4f);
                blob(t.lx + ox - dirX, top - 2, t.lz + oz, 1, 1, 1, t.hash ^ 71u, t.leavesId, 0.3f);
                break;
            }
            case TreeStyle::Pine:
            {
                // Classic tiered evergreen cone starting well up the trunk.
                const i32 start = std::max(2, t.trunk / 3);
                const i32 crownH = (top + 1) - (t.base + start);
                for (i32 y = t.base + start; y <= top + 1; ++y)
                {
                    const i32 rel = y - (t.base + start);
                    const float frac = crownH > 0 ? static_cast<float>(rel) / static_cast<float>(crownH) : 1.0f;
                    // Alternating wider/narrower bough tiers tapering to a tip.
                    i32 r = std::max(0, static_cast<i32>(std::round((1.0f - frac) * 2.8f)));
                    if (rel % 2 == 1 && r > 1) --r;
                    if (y == top + 1) r = 0;
                    for (i32 dz = -r; dz <= r; ++dz)
                        for (i32 dx = -r; dx <= r; ++dx)
                        {
                            if (r >= 2 && std::abs(dx) == r && std::abs(dz) == r) continue;
                            if (r >= 2 && std::abs(dx) + std::abs(dz) > r + 1) continue;
                            placeLeaf(t.lx + dx, y, t.lz + dz, t.leavesId);
                        }
                }
                break;
            }
            case TreeStyle::Spruce:
            {
                // Tall, narrow, drooping spire whorls.
                const i32 start = 2;
                const i32 crownH = (top + 2) - (t.base + start);
                for (i32 y = t.base + start; y <= top + 2; ++y)
                {
                    const i32 rel = y - (t.base + start);
                    const float frac = crownH > 0 ? static_cast<float>(rel) / static_cast<float>(crownH) : 1.0f;
                    i32 r = (rel % 2 == 0) ? std::max(1, static_cast<i32>(std::round((1.0f - frac) * 2.3f))) : std::max(0, static_cast<i32>(std::round((1.0f - frac) * 1.2f)));
                    if (y >= top + 1) r = 0;
                    for (i32 dz = -r; dz <= r; ++dz)
                        for (i32 dx = -r; dx <= r; ++dx)
                        {
                            if (r >= 2 && std::abs(dx) + std::abs(dz) > r) continue;
                            if (r == 1 && std::abs(dx) == 1 && std::abs(dz) == 1) continue;
                            placeLeaf(t.lx + dx, y, t.lz + dz, t.leavesId);
                        }
                }
                break;
            }
            case TreeStyle::Scrub:
            {
                // Small gnarled desert/dryland shrub-tree with a sparse flat crown.
                blob(t.lx, top, t.lz, 2, 1, 2, t.hash ^ 47u, t.leavesId, 0.55f);
                if ((t.hash >> 20) & 1u)
                    placeLeaf(t.lx + dirX, top - 1, t.lz, t.leavesId);
                break;
            }
        }
    }

    // ---- 5b. Resource features (ore, clay, plants, crystals), in-chunk only ---------------------
    // One coordinate hash per column; each feature mixes in its salt (cheap even with many features).
    std::array<u64, kChunkSize * kChunkSize> columnHash{};
    if (!m_data.features.empty())
        for (i32 lz = 0; lz < kChunkSize; ++lz)
            for (i32 lx = 0; lx < kChunkSize; ++lx) columnHash[static_cast<size_t>(lz * kChunkSize + lx)] = gen::hashCoords(m_seedFeatures, bx + lx, bz + lz);
    for (size_t fi = 0; fi < m_data.features.size(); ++fi)
    {
        const auto& f = m_data.features[fi];
        auto isOn = [&](Voxel v)
        {
            return !v.isEmpty() && v.shape() == VoxelShape::Full && std::find(f.onIds.begin(), f.onIds.end(), v.material()) != f.onIds.end();
        };
        auto touchesAir = [&](i32 lx, i32 wy, i32 lz)
        {
            if (buf.get(lx, wy + 1, lz).isEmpty() || buf.get(lx, wy - 1, lz).isEmpty()) return true;
            const i32 d[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            for (const auto& o : d)
            {
                const i32 x = lx + o[0], z = lz + o[1];
                if (inChunk(x, z) && buf.get(x, wy, z).isEmpty()) return true;
            }
            return false;
        };
        for (i32 lz = 0; lz < kChunkSize; ++lz)
            for (i32 lx = 0; lx < kChunkSize; ++lx)
            {
                const u64 h = gen::mix64(columnHash[static_cast<size_t>(lz * kChunkSize + lx)] ^ f.salt);
                const size_t g = static_cast<size_t>((lz + kMargin) * kGrid + (lx + kMargin));
                // The biome scales the density (foliage_density, resource_density, feature_density).
                const auto& mul = biomes[static_cast<size_t>(biome[g])].featureMul;
                const float density = fi < mul.size() ? f.density * mul[fi] : f.density;
                if (gen::hashToUnit(h) >= density) continue;
                if (nearPoi[g]) continue;
                if (!f.biomeIndices.empty() &&
                    std::find(f.biomeIndices.begin(), f.biomeIndices.end(), static_cast<u8>(biome[g])) == f.biomeIndices.end())
                    continue;
                const i32 top = topSolid[static_cast<size_t>(lz * kChunkSize + lx)];
                switch (f.placement)
                {
                    case FeaturePlacement::Ground:
                    {
                        // Plants may stand on partial tops too (the mesher lowers them onto the surface).
                        const Voxel ground = buf.get(lx, top, lz);
                        const bool partialOn = ground.shape() == VoxelShape::Partial &&
                            std::find(f.onIds.begin(), f.onIds.end(), ground.material()) != f.onIds.end();
                        if ((isOn(ground) || partialOn) && buf.get(lx, top + 1, lz).isEmpty()) buf.set(lx, top + 1, lz, Voxel::make(f.blockId));
                        break;
                    }
                    case FeaturePlacement::ReplaceSurface:
                        if (isOn(buf.get(lx, top, lz)) && buf.get(lx, top + 1, lz).isEmpty()) buf.set(lx, top, lz, Voxel::make(f.blockId));
                        break;
                    case FeaturePlacement::Embedded:
                    {
                        const i32 y = top - static_cast<i32>((h >> 24) % static_cast<u64>(f.depth + 1));
                        if (y > kWorldMinY && isOn(buf.get(lx, y, lz)) && touchesAir(lx, y, lz)) buf.set(lx, y, lz, Voxel::make(f.blockId));
                        break;
                    }
                    case FeaturePlacement::CaveFloor:
                        for (i32 y = top - 3; y >= std::max(kWorldMinY + 1, top - f.depth); --y)
                            if (buf.get(lx, y + 1, lz).isEmpty() && isOn(buf.get(lx, y, lz)))
                            {
                                buf.set(lx, y + 1, lz, Voxel::make(f.blockId));
                                break;
                            }
                        break;
                }
            }
    }

    // ---- 5c. Bridges: a deck over the water and its banks, rails, and piers down to the ground -------
    for (const auto& b : roadArea.bridges)
    {
        const auto& rp = params.roads;
        const Bridge::Cells c = b.cells();
        for (i32 along = c.along0; along <= c.along1; ++along)
            for (i32 across = c.across0 - 1; across <= c.across1 + 1; ++across)
            {
                const i32 lx = (b.alongX() ? along : across) - bx, lz = (b.alongX() ? across : along) - bz;
                if (!inChunk(lx, lz)) continue;
                const bool rail = across < c.across0 || across > c.across1;
                const bool end = along == c.along0 || along == c.along1;
                // Clear the way over the deck: the banks (and what grows on them) may rise into it.
                for (i32 y = b.deckY + 1; y <= b.deckY + 4; ++y) buf.set(lx, y, lz, Voxel::air());
                buf.set(lx, b.deckY, lz, Voxel::make(rail ? rp.railId : rp.deckId));
                if (rail)
                {
                    const bool post = end || (along - c.along0) % 3 == 0;
                    buf.set(lx, b.deckY + 1, lz, post ? Voxel::make(rp.railId) : Voxel::make(rp.railId, VoxelShape::Partial, HeightLevel::Half));
                }
                // Stone piers under both ends, timber posts under the rails every 4 m: down to solid ground.
                if (!end && !(rail && (along - c.along0) % 4 == 2)) continue;
                const MaterialId m = end ? rp.pierId : rp.railId;
                for (i32 y = b.deckY - 1; y > b.deckY - 24; --y)
                {
                    const Voxel v = buf.get(lx, y, lz);
                    if (!v.isEmpty() && m_blocks.solid(v.material()) && v.shape() == VoxelShape::Full) break;
                    buf.set(lx, y, lz, Voxel::make(m));
                }
            }
    }

    // ---- 6. POI stamps + foundation skirts -------------------------------------------------
    for (const auto& p : placements)
    {
        const i32 x0 = std::max(bx, p.minX), x1 = std::min(bx + kChunkSize - 1, p.minX + p.sizeX - 1);
        const i32 z0 = std::max(bz, p.minZ), z1 = std::min(bz + kChunkSize - 1, p.minZ + p.sizeZ - 1);
        const i32 baseY = p.baseY();
        for (i32 wz = z0; wz <= z1; ++wz)
            for (i32 wx = x0; wx <= x1; ++wx)
            {
                const i32 lx = wx - bx, lz = wz - bz;
                for (i32 ly = 0; ly < p.stamp->meta.size.y; ++ly)
                {
                    const Voxel v = p.voxelAt(wx, baseY + ly, wz);
                    if (v != kStampKeepVoxel) buf.set(lx, baseY + ly, lz, v);
                }
                const Voxel bottom = p.voxelAt(wx, baseY, wz);
                if (!p.level || bottom == kStampKeepVoxel || bottom.isEmpty() || !m_blocks.opaqueCube(bottom.material())) continue;
                const MaterialId fm = p.stamp->foundationId != 0 ? p.stamp->foundationId : bottom.material();
                for (i32 d = 1; d <= p.stamp->meta.blend.foundationDepth; ++d) buf.set(lx, baseY - d, lz, Voxel::make(fm));
            }
        // Markers that become blocks: loot chests, and crafting stations whose tag names a block.
        for (const auto& m : p.markers())
        {
            const i32 lx = m.pos.x - bx, lz = m.pos.z - bz;
            if (!inChunk(lx, lz)) continue;
            MaterialId id = 0;
            if (m.type == StampMarkerType::LootChest) id = m_data.lootChestId;
            else if (m.type == StampMarkerType::CraftingStation)
                if (auto b = m_blocks.find(m.tag)) id = *b;
            if (id != 0) buf.set(lx, m.pos.y, lz, Voxel::make(id));
        }
    }

    // ---- 7. Pack into compact chunks ---------------------------------------------------------
    std::vector<Chunk> out;
    out.reserve(kChunkRows);
    for (i32 row = 0; row < kChunkRows; ++row)
    {
        const std::span<const Voxel> slice(buf.voxels.data() + static_cast<size_t>(row) * kChunkVolume, kChunkVolume);
        out.push_back(Chunk::fromVoxels({col.x, kMinChunkY + row, col.z}, slice));
    }
    return out;
}

} // namespace bq
