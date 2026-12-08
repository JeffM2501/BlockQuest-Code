// Caves always connect to the surface (docs/WORLDGEN.md "Caves"): players can't dig, so every cave
// cell the generator makes must be reachable from the sky.
#include <doctest.h>

#include "TestWorld.h"

#include "bq/physics/CharacterController.h"
#include "bq/physics/VoxelCollision.h"
#include "bq/worldgen/WorldGenerator.h"

#include <format>
#include <queue>

using namespace bq;

namespace
{

// The voxels of a square of columns, as one grid (x fastest, then z, then y from kWorldMinY).
struct Block
{
    i32 x0, z0, size;
    std::vector<Voxel> v;
    Block(const WorldGenerator& g, i32 cx0, i32 cz0, i32 chunks) : x0(cx0 * kChunkSize), z0(cz0 * kChunkSize), size(chunks * kChunkSize)
    {
        const i32 h = kWorldMaxY - kWorldMinY;
        v.resize(static_cast<size_t>(size) * size * h);
        for (i32 cz = 0; cz < chunks; ++cz)
            for (i32 cx = 0; cx < chunks; ++cx)
            {
                const auto col = g.generateColumn({cx0 + cx, cz0 + cz});
                for (size_t ci = 0; ci < col.size(); ++ci)
                    for (i32 y = 0; y < kChunkSize; ++y)
                        for (i32 z = 0; z < kChunkSize; ++z)
                            for (i32 x = 0; x < kChunkSize; ++x)
                                v[index(cx * kChunkSize + x, static_cast<i32>(ci) * kChunkSize + y, cz * kChunkSize + z)] = col[ci].get(x, y, z);
            }
    }
    size_t index(i32 x, i32 y, i32 z) const { return (static_cast<size_t>(y) * size + z) * size + x; }
};

} // namespace

TEST_CASE("Every cave cell can be walked into from the surface")
{
    test::TestWorld w; // stamps on, water off; caves on (128 m regions)
    const WorldGenerator g(1337, w.data, w.blocks, w.stamps);
    REQUIRE(g.caves().enabled());

    u32 caves = 0, dropped = 0, entrances = 0, ramps = 0;
    u64 kept = 0, small = 0, deep = 0, blocked = 0, filled = 0, cutOff = 0, trapped = 0, raised = 0, low = 0;
    for (i32 r = 0; r < 3; ++r)
    {
        // One whole cave region (caves never cross a region's edge, so it can be checked alone).
        const i32 rx = r - 1, rz = 1 - r;
        const auto region = g.caves().regionAt(rx * 128, rz * 128);
        caves += region->caves;
        dropped += region->dropped;
        kept += region->keptCells;
        small += region->smallCells;
        deep += region->deepCells;
        blocked += region->blockedCells;
        filled += region->filledCells;
        cutOff += region->cutOffCells;
        trapped += region->trappedCells;
        raised += region->raisedCells;
        low += region->lowCells;
        for (const auto& c : region->columns)
        {
            entrances += c.entrance ? 1u : 0u;
            ramps += static_cast<u32>(c.ramps.size());
        }
        const Block b(g, rx * 4, rz * 4, 4);
        const i32 h = kWorldMaxY - kWorldMinY;
        auto open = [&](size_t i)
        {
            const Voxel v = b.v[i];
            return v.isEmpty() || !w.blocks.def(v.material()).solid || v.shape() != VoxelShape::Full;
        };
        // Flood from the sky through anything a character could pass (air, non-solid blocks, the
        // open half of ramps and partials).
        std::vector<u8> seen(b.v.size(), 0);
        std::vector<size_t> stack;
        for (i32 z = 0; z < b.size; ++z)
            for (i32 x = 0; x < b.size; ++x)
            {
                const size_t i = b.index(x, h - 1, z);
                seen[i] = 1;
                stack.push_back(i);
            }
        while (!stack.empty())
        {
            const size_t i = stack.back();
            stack.pop_back();
            const i32 x = static_cast<i32>(i % b.size), z = static_cast<i32>((i / b.size) % b.size), y = static_cast<i32>(i / (static_cast<size_t>(b.size) * b.size));
            auto go = [&](i32 nx, i32 ny, i32 nz)
            {
                if (nx < 0 || nz < 0 || ny < 0 || nx >= b.size || nz >= b.size || ny >= h) return;
                const size_t j = b.index(nx, ny, nz);
                if (!seen[j] && open(j))
                {
                    seen[j] = 1;
                    stack.push_back(j);
                }
            };
            go(x - 1, y, z);
            go(x + 1, y, z);
            go(x, y - 1, z);
            go(x, y + 1, z);
            go(x, y, z - 1);
            go(x, y, z + 1);
        }
        // Underground open cells: open, with a full solid block somewhere above in the column.
        size_t underground = 0, sealed = 0;
        for (i32 z = 0; z < b.size; ++z)
            for (i32 x = 0; x < b.size; ++x)
            {
                bool roofed = false;
                for (i32 y = h - 1; y >= 0; --y)
                {
                    const size_t i = b.index(x, y, z);
                    if (!open(i))
                    {
                        roofed = true;
                        continue;
                    }
                    if (!roofed || !b.v[i].isEmpty()) continue;
                    ++underground;
                    if (!seen[i])
                    {
                        if (sealed < 5) MESSAGE(std::format("sealed cave cell at ({}, {}, {})", b.x0 + x, kWorldMinY + y, b.z0 + z));
                        ++sealed;
                    }
                }
            }
        CHECK(underground > 0);
        CHECK(sealed == 0);
    }
    MESSAGE(std::format("{} caves kept, {} not carved, {} entrance columns, {} ramps", caves, dropped, entrances, ramps));
    MESSAGE(std::format("cells: {} carved; not carved: {} in small systems, {} too deep, {} no room for an entrance, {} filled as stairs out of pits, {} cut off by the stairs, {} in systems that couldn't be fixed",
        kept, small, deep, blocked, filled, cutOff, trapped));
    MESSAGE(std::format("min height {}: {} cells opened to raise ceilings, {} in runs too low to fit (filled)", w.data.params.caves.minHeight, raised, low));
    CHECK(caves > 0);
    CHECK(entrances > 0);
    CHECK(ramps > 0);
}

TEST_CASE("Every cave space is at least min_height blocks tall")
{
    test::TestWorld w;
    const WorldGenerator g(1337, w.data, w.blocks, w.stamps);
    const i32 minHeight = w.data.params.caves.minHeight;
    REQUIRE(minHeight == 3); // the default
    u64 runs = 0, short_ = 0;
    for (i32 r = 0; r < 4; ++r)
    {
        const auto region = g.caves().regionAt((r % 2 - 1) * 128, (r / 2) * 128);
        for (size_t c = 0; c < region->columns.size(); ++c)
        {
            const auto& col = region->columns[c];
            // Join touching runs; a run standing on an entrance ramp counts the ramp's open half too.
            for (size_t k = 0; k < col.air.size();)
            {
                i32 lo = col.air[k].first, hi = col.air[k].second;
                for (++k; k < col.air.size() && col.air[k].first == hi + 1; ++k) hi = col.air[k].second;
                ++runs;
                if (hi - lo + 1 < minHeight)
                {
                    if (short_ < 5)
                        MESSAGE(std::format("{} m run at ({}, {}..{}, {})", hi - lo + 1, region->x0 + static_cast<i32>(c) % region->size, lo, hi,
                            region->z0 + static_cast<i32>(c) / region->size));
                    ++short_;
                }
            }
        }
    }
    MESSAGE(runs, " air runs checked, ", short_, " under ", minHeight, " m");
    CHECK(runs > 0);
    CHECK(short_ == 0);
}

TEST_CASE("A character walks out of every cave entrance without jumping")
{
    test::TestWorld w;
    const WorldGenerator g(1337, w.data, w.blocks, w.stamps);
    // Columns generated on demand, for physics on real terrain.
    struct Sampler : VoxelSampler
    {
        const WorldGenerator& gen;
        mutable std::unordered_map<ColumnCoord, std::vector<Chunk>, ColumnCoordHash> cache;
        explicit Sampler(const WorldGenerator& g_) : gen(g_) {}
        Voxel voxelAt(i32 x, i32 y, i32 z) const override
        {
            if (y < kWorldMinY || y >= kWorldMaxY) return Voxel::air();
            const ColumnCoord c{floorDiv(x, kChunkSize), floorDiv(z, kChunkSize)};
            auto it = cache.find(c);
            if (it == cache.end()) it = cache.emplace(c, gen.generateColumn(c)).first;
            const i32 ry = y - kWorldMinY;
            return it->second[static_cast<size_t>(ry / kChunkSize)].get(localOf(x), ry % kChunkSize, localOf(z));
        }
    } sampler(g);
    VoxelCollision world(sampler, &w.blocks);

    int tried = 0, out = 0;
    for (i32 r = 0; r < 4; ++r)
    {
        const auto region = g.caves().regionAt((r % 2 - 1) * 128, (r / 2 - 1) * 128);
        for (const auto& e : region->entrances)
        {
            ++tried;
            CharacterState s;
            s.position = {static_cast<float>(e.x) + 0.5f, static_cast<float>(e.y) + 0.05f, static_cast<float>(e.z) + 0.5f};
            CharacterInput in;
            in.yaw = static_cast<float>(e.dir) * 1.5707963f; // N = yaw 0 (-Z), E = +X, ...
            in.move = {0.0f, 1.0f};
            // Out: standing on the surface, past the end of the tunnel (checked every step: a walker
            // that keeps going may walk down into another entrance).
            bool ok = false;
            float ground = 0.0f;
            for (int i = 0; i < 20 * 60 && !ok; ++i)
            {
                stepCharacter(s, in, 1.0f / 60.0f, world);
                ground = g.surfaceHeight(floorToInt(s.position.x), floorToInt(s.position.z));
                const float dist = std::abs(s.position.x - (static_cast<float>(e.x) + 0.5f)) + std::abs(s.position.z - (static_cast<float>(e.z) + 0.5f));
                ok = s.onGround && s.position.y > ground - 0.5f && dist > static_cast<float>(e.steps);
            }
            if (ok) ++out;
            else
                MESSAGE(std::format("stuck: entrance at ({}, {}, {}) dir {} steps {} ended at ({:.1f}, {:.1f}, {:.1f}), ground {:.1f}", e.x, e.y, e.z, e.dir,
                    e.steps, s.position.x, s.position.y, s.position.z, ground));
        }
    }
    MESSAGE(out, " of ", tried, " entrances walked out of");
    REQUIRE(tried > 0);
    CHECK(out == tried);
}

TEST_CASE("No spot in a cave is a trap: every place a player can get to has a walk out")
{
    test::TestWorld w;
    const WorldGenerator g(1337, w.data, w.blocks, w.stamps);
    const i32 h = kWorldMaxY - kWorldMinY;
    size_t checked = 0, trapped = 0;
    for (i32 r = 0; r < 3; ++r)
    {
        const i32 rx = r - 1, rz = r == 1 ? -1 : 1;
        const Block b(g, rx * 4, rz * 4, 4);
        // Solid for walking: any solid block, including ramps and partials (they are floors).
        auto solid = [&](size_t i)
        {
            const Voxel v = b.v[i];
            return !v.isEmpty() && w.blocks.def(v.material()).solid;
        };
        const size_t layer = static_cast<size_t>(b.size) * b.size;
        auto standable = [&](size_t i)
        {
            const size_t y = i / layer;
            return y > 0 && y + 1 < static_cast<size_t>(h) && !solid(i) && solid(i - layer) && !solid(i + layer);
        };
        // Nodes, the walker's moves (as in CavePlanner), and the way back from open sky.
        std::vector<i32> id(b.v.size(), -1);
        std::vector<size_t> nodes;
        for (size_t i = layer; i + layer < b.v.size(); ++i)
            if (standable(i))
            {
                id[i] = static_cast<i32>(nodes.size());
                nodes.push_back(i);
            }
        std::vector<std::pair<i32, i32>> inEdges;
        std::vector<u8> back(nodes.size(), 0);
        std::vector<i32> queue;
        for (size_t a = 0; a < nodes.size(); ++a)
        {
            const size_t i = nodes[a];
            const i32 x = static_cast<i32>(i % b.size), z = static_cast<i32>((i / b.size) % b.size), y = static_cast<i32>(i / layer);
            bool sky = true;
            for (i32 yy = y + 1; yy < h && sky; ++yy) sky = !solid(i + static_cast<size_t>(yy - y) * layer);
            if (sky)
            {
                back[a] = 1;
                queue.push_back(static_cast<i32>(a));
            }
            const bool canJump = y + 2 < h && !solid(i + 2 * layer);
            for (const auto& o : {std::array<i32, 2>{1, 0}, {-1, 0}, {0, 1}, {0, -1}})
            {
                const i32 nx = x + o[0], nz = z + o[1];
                if (nx < 0 || nz < 0 || nx >= b.size || nz >= b.size) continue;
                const size_t j = b.index(nx, y, nz);
                auto edge = [&](size_t t)
                {
                    if (id[t] >= 0) inEdges.emplace_back(id[t], static_cast<i32>(a));
                };
                if (standable(j)) edge(j);
                else if (!solid(j) && !solid(j + layer))
                {
                    size_t k = j;
                    while (k >= layer && !solid(k - layer)) k -= layer;
                    edge(k);
                }
                if (canJump && standable(j + layer)) edge(j + layer);
            }
        }
        // Where a walker can get to from the sky (forward along the moves).
        std::vector<std::pair<i32, i32>> outEdges;
        outEdges.reserve(inEdges.size());
        for (const auto& [to, from] : inEdges) outEdges.emplace_back(from, to);
        std::sort(outEdges.begin(), outEdges.end());
        std::vector<u8> reach = back;
        std::vector<i32> fq = queue;
        while (!fq.empty())
        {
            const i32 f = fq.back();
            fq.pop_back();
            for (auto it = std::lower_bound(outEdges.begin(), outEdges.end(), std::pair<i32, i32>{f, INT32_MIN}); it != outEdges.end() && it->first == f; ++it)
                if (!reach[static_cast<size_t>(it->second)])
                {
                    reach[static_cast<size_t>(it->second)] = 1;
                    fq.push_back(it->second);
                }
        }
        std::sort(inEdges.begin(), inEdges.end());
        while (!queue.empty())
        {
            const i32 t = queue.back();
            queue.pop_back();
            for (auto it = std::lower_bound(inEdges.begin(), inEdges.end(), std::pair<i32, i32>{t, INT32_MIN}); it != inEdges.end() && it->first == t; ++it)
                if (!back[static_cast<size_t>(it->second)])
                {
                    back[static_cast<size_t>(it->second)] = 1;
                    queue.push_back(it->second);
                }
        }
        // Every spot under the terrain surface that a walker can get to must have a way out.
        for (size_t a = 0; a < nodes.size(); ++a)
        {
            const size_t i = nodes[a];
            const i32 x = static_cast<i32>(i % b.size), z = static_cast<i32>((i / b.size) % b.size), y = static_cast<i32>(i / layer);
            if (!reach[a] || static_cast<float>(kWorldMinY + y) >= g.surfaceHeight(b.x0 + x, b.z0 + z) - 1.0f) continue;
            ++checked;
            if (!back[a])
            {
                if (trapped < 5) MESSAGE(std::format("trapped at ({}, {}, {})", b.x0 + x, kWorldMinY + y, b.z0 + z));
                ++trapped;
            }
        }
    }
    MESSAGE(checked, " underground spots checked, ", trapped, " trapped");
    CHECK(checked > 1000);
    CHECK(trapped == 0);
}

TEST_CASE("Cave settings are validated")
{
    for (const char* bad : {R"({"caves":{"region":100}})", R"({"caves":{"region":32}})", R"({"caves":{"min_volume":0}})",
             R"({"caves":{"entrance_max_depth":2}})", R"({"caves":{"edge_taper":0}})", R"({"caves":{"min_height":1}})", R"({"caves":{"min_height":9}})"})
        CHECK_FALSE(parseGenParams(bad));
    CHECK(parseGenParams("{}")->caves.minHeight == 3);
    auto p = parseGenParams(R"({"caves":{"region":256,"min_volume":50,"entrance_max_depth":30,"edge_taper":6,"min_height":4}})");
    REQUIRE(p);
    CHECK(p->caves.region == 256);
    CHECK(p->caves.minVolume == 50);
    CHECK(p->caves.entranceMaxDepth == 30);
    CHECK(p->caves.edgeTaper == 6.0f);
    CHECK(p->caves.minHeight == 4);
}
