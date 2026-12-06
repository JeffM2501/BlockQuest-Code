// Lakes and streams in world generation (docs/WATER.md).
#include <doctest.h>

#include "TestWorld.h"

#include "bq/core/Hash.h"
#include "bq/world/Water.h"
#include "bq/worldgen/WorldGenerator.h"

#include <format>
#include <string>
#include <unordered_map>

using namespace bq;

namespace
{

// A test world with lakes and streams wherever the terrain allows.
struct WetWorld
{
    test::TestWorld w{true, true};
    WetWorld()
    {
        auto& p = w.data.params.water;
        p.lakeChance = 1.0f;
        p.streamChance = 1.0f;
        p.springMinHeight = 2.0f;
        p.lakeMaxRelief = 10.0f;
    }
};

u64 columnHash(const std::vector<Chunk>& col)
{
    u64 h = 0;
    for (const auto& c : col)
    {
        const auto v = c.toVector();
        h = h * 31 + fnv1a64(std::span<const u8>(reinterpret_cast<const u8*>(v.data()), v.size() * sizeof(Voxel)));
    }
    return h;
}

// Voxels of a block of columns, addressable by world position.
struct ColumnGrid
{
    i32 cx0, cz0, n;
    std::vector<std::vector<Chunk>> cols;
    ColumnGrid(const WorldGenerator& g, i32 cx0_, i32 cz0_, i32 n_) : cx0(cx0_), cz0(cz0_), n(n_)
    {
        for (i32 cz = 0; cz < n; ++cz)
            for (i32 cx = 0; cx < n; ++cx) cols.push_back(g.generateColumn({cx0 + cx, cz0 + cz}));
    }
    bool inside(i32 x, i32 z) const
    {
        return x >= cx0 * kChunkSize && z >= cz0 * kChunkSize && x < (cx0 + n) * kChunkSize && z < (cz0 + n) * kChunkSize;
    }
    Voxel at(i32 x, i32 y, i32 z) const
    {
        if (y < kWorldMinY || y >= kWorldMaxY) return Voxel::air();
        const i32 cx = floorDiv(x, kChunkSize) - cx0, cz = floorDiv(z, kChunkSize) - cz0;
        const auto& col = cols[static_cast<size_t>(cz * n + cx)];
        const i32 ry = y - kWorldMinY;
        return col[static_cast<size_t>(ry / kChunkSize)].get(x - floorDiv(x, kChunkSize) * kChunkSize, ry % kChunkSize,
            z - floorDiv(z, kChunkSize) * kChunkSize);
    }
};

} // namespace

TEST_CASE("Lakes and streams are generated, and hold their water")
{
    WetWorld ww;
    const WorldGenerator g(1337, ww.w.data, ww.w.blocks, ww.w.stamps);
    REQUIRE(g.water().enabled());
    const MaterialId waterId = *ww.w.blocks.find("water");
    constexpr i32 kN = 12; // 384 m square
    const ColumnGrid grid(g, -6, -6, kN);

    const auto area = g.water().gather(-6 * kChunkSize, -6 * kChunkSize, 6 * kChunkSize - 1, 6 * kChunkSize - 1);
    CHECK(!area.lakes.empty());
    CHECK(!area.streams.empty());

    size_t waterCells = 0, leaks = 0, ramps = 0, falls = 0, bareDrops = 0;
    const i32 lo = -6 * kChunkSize, hi = 6 * kChunkSize;
    for (i32 z = lo + 1; z < hi - 1; ++z)
        for (i32 x = lo + 1; x < hi - 1; ++x)
            for (i32 y = kMinTerrainY; y < kMaxTerrainY; ++y)
            {
                const Voxel v = grid.at(x, y, z);
                if (v.material() != waterId) continue;
                ++waterCells;
                CHECK(water::isSource(v)); // generated water is still: sources only
                if (water::sloped(v))
                {
                    // A ramp down a one-block step: the top cell, over more water.
                    ++ramps;
                    CHECK(grid.at(x, y - 1, z).material() == waterId);
                    CHECK(grid.at(x, y + 1, z).material() != waterId);
                }
                // Over the column's own level: a fall at the foot of a bigger drop.
                const i32 level = g.waterLevelAt(x, z);
                if (y > level) ++falls;
                // At the column's surface, a neighbour two or more blocks lower holds water up to
                // here (the fall), so the stream doesn't stop at the edge.
                if (y == level)
                    for (const auto& o : {std::array<i32, 2>{1, 0}, {-1, 0}, {0, 1}, {0, -1}})
                    {
                        const i32 nl = g.waterLevelAt(x + o[0], z + o[1]);
                        if (nl != kNoWater && nl <= y - 2 && grid.at(x + o[0], y, z + o[1]).material() != waterId) ++bareDrops;
                    }
                // Below: a solid bed or more water.
                const Voxel below = grid.at(x, y - 1, z);
                const bool bedOk = below.material() == waterId || ww.w.blocks.solid(below.material());
                // Sides: solid, water, or the open edge of a fall over lower water.
                bool sidesOk = true;
                std::string why;
                const i32 d[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                for (const auto& o : d)
                {
                    const Voxel s = grid.at(x + o[0], y, z + o[1]);
                    if (s.material() == waterId || ww.w.blocks.solid(s.material())) continue;
                    // A fall: open air down to lower water.
                    i32 fy = y - 1;
                    while (fy > kMinTerrainY && grid.at(x + o[0], fy, z + o[1]).isEmpty()) --fy;
                    if (grid.at(x + o[0], fy, z + o[1]).material() == waterId) continue;
                    sidesOk = false;
                    why += std::format(" side {},{}: {} shape {} (ground there {:.2f}, water {})", o[0], o[1], ww.w.blocks.def(s.material()).name,
                        static_cast<int>(s.shape()), g.surfaceHeight(x + o[0], z + o[1]), g.waterLevelAt(x + o[0], z + o[1]));
                }
                if (!bedOk || !sidesOk)
                {
                    if (leaks < 6)
                        MESSAGE(std::format("leak at {} {} {} (ground {:.2f}){}{}", x, y, z, g.surfaceHeight(x, z), bedOk ? "" : " no bed", why));
                    ++leaks;
                }
            }
    MESSAGE(waterCells, " water cells, ", area.lakes.size(), " lakes, ", area.streams.size(), " streams");
    CHECK(waterCells > 500);
    CHECK(leaks == 0);
    CHECK(ramps > 0); // streams step down
    MESSAGE(falls, " fall cells");
    CHECK(falls > 0);
    CHECK(bareDrops == 0);

    // Streams never run uphill: each segment's level is at most the one before.
    for (const Stream* s : area.streams)
        for (size_t i = 1; i < s->segments.size(); ++i) CHECK(s->segments[i].level <= s->segments[i - 1].level);

    // No water inside a POI footprint.
    for (const auto& p : g.placer().placementsTouching(lo, lo, hi - 1, hi - 1))
        for (i32 z = p.minZ; z < p.minZ + p.sizeZ; ++z)
            for (i32 x = p.minX; x < p.minX + p.sizeX; ++x)
            {
                if (!grid.inside(x, z)) continue;
                CHECK(g.waterLevelAt(x, z) == kNoWater);
            }

    // The point queries agree with the generated voxels.
    for (const auto& l : area.lakes)
    {
        const i32 x = static_cast<i32>(std::floor(l.cx)), z = static_cast<i32>(std::floor(l.cz));
        if (!grid.inside(x, z)) continue;
        CHECK(g.waterLevelAt(x, z) == l.level);
        CHECK(grid.at(x, l.level, z).material() == waterId);
        CHECK(grid.at(x, l.level + 1, z).isEmpty());
        CHECK(g.surfaceHeight(x, z) < static_cast<float>(l.level) + 0.01f);
    }
}

TEST_CASE("Water generation is deterministic whatever order columns are asked for")
{
    WetWorld ww;
    const WorldGenerator a(77, ww.w.data, ww.w.blocks, ww.w.stamps);
    const WorldGenerator b(77, ww.w.data, ww.w.blocks, ww.w.stamps);
    std::vector<ColumnCoord> cols;
    for (i32 z = -3; z <= 3; ++z)
        for (i32 x = -3; x <= 3; ++x) cols.push_back({x, z});
    std::unordered_map<u64, u64> first;
    for (const auto& c : cols) first[(static_cast<u64>(static_cast<u32>(c.x)) << 32) | static_cast<u32>(c.z)] = columnHash(a.generateColumn(c));
    for (auto it = cols.rbegin(); it != cols.rend(); ++it)
        CHECK(columnHash(b.generateColumn(*it)) == first[(static_cast<u64>(static_cast<u32>(it->x)) << 32) | static_cast<u32>(it->z)]);
}
