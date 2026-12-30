#include <doctest.h>

#include "TestWorld.h"

#include "bq/core/Hash.h"
#include "bq/physics/CharacterController.h"
#include "bq/worldgen/Noise.h"
#include "bq/worldgen/WorldGenerator.h"

#include <bit>
#include <cmath>
#include <unordered_map>
#include <thread>

using namespace bq;

namespace
{

// Golden values lock the noise implementation across compilers/platforms (ADR-0006). If you change
// Noise.cpp on purpose, every world changes: update these and bump the protocol version.
constexpr u64 kGoldenHashCoords = 1721164831694308299ull;
constexpr u32 kGoldenGradient2 = 1052752363u; // float bit patterns
constexpr u32 kGoldenGradient3 = 1029892864u;
constexpr u32 kGoldenFbm2 = 3180553069u;
constexpr u32 kGoldenRidged2 = 1045063075u;
constexpr u64 kGoldenChunk = 1721034694892096964ull;     // hash of a generated chunk with the test content

u32 bits(float f) { return std::bit_cast<u32>(f); }

u64 chunkHash(const Chunk& c)
{
    const auto v = c.toVector();
    return fnv1a64(std::span<const u8>(reinterpret_cast<const u8*>(v.data()), v.size() * sizeof(Voxel)));
}

} // namespace

TEST_CASE("Noise is deterministic and matches golden values")
{
    CHECK(gen::mix64(0) == 0xE220A8397B1DCDAFull);
    CHECK(gen::hashCoords(1337, 10, -20, 30) == kGoldenHashCoords);
    CHECK(gen::gradient2(42, 0.0f, 0.0f) == 0.0f); // lattice points are zero
    CHECK(bits(gen::gradient2(42, 12.37f, -4.21f)) == kGoldenGradient2);
    CHECK(bits(gen::gradient3(42, 1.5f, -2.25f, 3.75f)) == kGoldenGradient3);
    CHECK(bits(gen::fbm2(7, 100.5f, 33.25f, 5)) == kGoldenFbm2);
    CHECK(bits(gen::ridged2(7, -50.5f, 9.75f, 5)) == kGoldenRidged2);

    for (float x = -20.0f; x < 20.0f; x += 0.37f)
    {
        const float n = gen::gradient2(99, x, x * 0.7f);
        CHECK(n >= -1.01f);
        CHECK(n <= 1.01f);
        CHECK(gen::gradient2(99, x, x * 0.7f) == n);
    }
}

TEST_CASE("Generated chunks are deterministic across runs, instances and threads")
{
    test::TestWorld w;
    const WorldGenerator a(1337, w.data, w.blocks, w.stamps);
    const WorldGenerator b(1337, w.data, w.blocks, w.stamps);
    const ColumnCoord cols[] = {{0, 0}, {-3, 5}, {7, -2}};
    for (auto col : cols)
    {
        const auto ca = a.generateColumn(col);
        const auto cb = b.generateColumn(col);
        REQUIRE(ca.size() == static_cast<size_t>(kChunkRows));
        for (size_t i = 0; i < ca.size(); ++i) CHECK(chunkHash(ca[i]) == chunkHash(cb[i]));
    }
    // Same chunk generated on several threads at once.
    std::vector<u64> hashes(4);
    std::vector<std::thread> threads;
    for (size_t t = 0; t < hashes.size(); ++t)
        threads.emplace_back([&, t]
        {
            hashes[t] = chunkHash(a.generateChunk({-3, 1, 5}));
        });
    for (auto& t : threads) t.join();
    for (u64 h : hashes) CHECK(h == hashes[0]);
    CHECK(hashes[0] == chunkHash(b.generateChunk({-3, 1, 5})));

    // Golden: the whole pipeline (terrain, shaping, caves, stamps) for one chunk.
    CHECK(chunkHash(a.generateChunk({0, 0, 0})) == kGoldenChunk);

    // A different seed gives a different world.
    const WorldGenerator c(1338, w.data, w.blocks, w.stamps);
    CHECK(chunkHash(c.generateChunk({0, 0, 0})) != chunkHash(a.generateChunk({0, 0, 0})));
}

TEST_CASE("Terrain fills columns: solid below the surface, air above")
{
    test::TestWorld w(/*withStamps=*/false);
    const WorldGenerator g(5, w.data, w.blocks, w.stamps);
    auto column = g.generateColumn({2, 3});
    for (i32 lx = 0; lx < kChunkSize; lx += 7)
        for (i32 lz = 0; lz < kChunkSize; lz += 7)
        {
            const float h = g.surfaceHeight(2 * kChunkSize + lx, 3 * kChunkSize + lz);
            const i32 top = static_cast<i32>(std::floor(h + 0.5f));
            auto at = [&](i32 wy)
            {
                const i32 ry = wy - kWorldMinY;
                return column[static_cast<size_t>(ry / kChunkSize)].get(lx, ry % kChunkSize, lz);
            };
            CHECK(at(top + 3).isEmpty());          // well above the surface (no trees in the test biome)
            CHECK_FALSE(at(top - 2).isEmpty());    // just below the surface (caves start 5 m down)
            CHECK_FALSE(at(kWorldMinY).isEmpty()); // bedrock-level stone below cave floor
        }
}

TEST_CASE("Slope smoother turns a one-block rise into ramps, gentle slopes into partials")
{
    test::TestWorld w;
    const WorldGenerator g(1337, w.data, w.blocks, w.stamps);
    // Scan a large area and count shaped surface voxels: a real terrain must produce all kinds.
    int partial = 0, ramps = 0, inner = 0, outer = 0;
    for (i32 cx = -4; cx < 4; ++cx)
        for (i32 cz = -4; cz < 4; ++cz)
            for (const auto& chunk : g.generateColumn({cx, cz}))
            {
                if (chunk.isUniform()) continue;
                for (i32 i = 0; i < kChunkVolume; ++i)
                {
                    switch (chunk.at(i).shape())
                    {
                        case VoxelShape::Partial: ++partial; break;
                        case VoxelShape::Ramp: ++ramps; break;
                        case VoxelShape::InnerCorner: ++inner; break;
                        case VoxelShape::OuterCorner: ++outer; break;
                        default: break;
                    }
                }
            }
    MESSAGE("partial ", partial, " ramps ", ramps, " inner ", inner, " outer ", outer);
    CHECK(partial > 1000);
    CHECK(ramps > 100);
    CHECK(inner > 10);
    CHECK(outer > 10);
}

TEST_CASE("Tree trunks stand on whole ground, also where the surface is a partial block")
{
    test::TestWorld bare(/*withStamps=*/false), wooded(/*withStamps=*/false);
    const MaterialId log = 6, leaves = 7;
    for (auto& b : wooded.data.biomes)
    {
        b.treeDensity = 0.05f;
        TreeVariant pine; // a straight trunk: no branches to mistake for roots
        pine.style = TreeStyle::Pine;
        pine.log = "log";
        pine.leaves = "leaves";
        b.trees = {pine};
    }
    std::string err;
    REQUIRE_MESSAGE(wooded.data.resolve(wooded.blocks, &err), err);
    const WorldGenerator before(1337, bare.data, bare.blocks, bare.stamps), g(1337, wooded.data, wooded.blocks, wooded.stamps);
    int roots = 0, onPartial = 0, floating = 0;
    for (i32 cx = -2; cx < 2; ++cx)
        for (i32 cz = -2; cz < 2; ++cz)
        {
            const auto ground = before.generateColumn({cx, cz}), column = g.generateColumn({cx, cz});
            auto at = [](const std::vector<Chunk>& c, i32 x, i32 y, i32 z)
            { return c[static_cast<size_t>(y / kChunkSize)].get(x, y % kChunkSize, z); };
            for (i32 y = 1; y < kChunkRows * kChunkSize; ++y)
                for (i32 z = 0; z < kChunkSize; ++z)
                    for (i32 x = 0; x < kChunkSize; ++x)
                    {
                        if (at(column, x, y, z).material() != log || at(column, x, y - 1, z).material() == log) continue;
                        ++roots;
                        const Voxel under = at(column, x, y - 1, z);
                        if (under.shape() != VoxelShape::Full || under.material() == leaves) ++floating;
                        if (at(ground, x, y, z).shape() == VoxelShape::Partial) ++onPartial;
                    }
        }
    CHECK(roots > 100);
    CHECK(onPartial > 10);
    CHECK(floating == 0);
}

TEST_CASE("Every ramp leans against a higher neighbour (no floating wedges)")
{
    test::TestWorld w;
    const WorldGenerator g(77, w.data, w.blocks, w.stamps);
    auto column = g.generateColumn({1, 1});
    int checked = 0;
    for (size_t row = 0; row < column.size(); ++row)
    {
        const auto& c = column[row];
        if (c.isUniform()) continue;
        for (i32 y = 0; y < kChunkSize; ++y)
            for (i32 z = 1; z < kChunkSize - 1; ++z)
                for (i32 x = 1; x < kChunkSize - 1; ++x)
                {
                    const Voxel v = c.get(x, y, z);
                    if (v.shape() != VoxelShape::Ramp) continue;
                    // The cell the ramp rises toward must be solid at the same level.
                    static constexpr int dx[] = {0, 1, 0, -1}, dz[] = {-1, 0, 1, 0};
                    const int o = static_cast<int>(v.orientation());
                    CHECK_FALSE(c.get(x + dx[o], y, z + dz[o]).isEmpty());
                    // And the cell below must be solid.
                    if (y > 0) CHECK_FALSE(c.get(x, y - 1, z).isEmpty());
                    ++checked;
                }
    }
    CHECK(checked > 0);
}

namespace
{

// Lazily generates columns from a WorldGenerator so physics can run on real terrain.
struct GeneratedSampler : VoxelSampler
{
    const WorldGenerator& gen;
    mutable std::unordered_map<ColumnCoord, std::vector<Chunk>, ColumnCoordHash> cache;
    explicit GeneratedSampler(const WorldGenerator& g) : gen(g) {}
    Voxel voxelAt(i32 x, i32 y, i32 z) const override
    {
        if (y < kWorldMinY || y >= kWorldMaxY) return Voxel::air();
        const ColumnCoord c{floorDiv(x, kChunkSize), floorDiv(z, kChunkSize)};
        auto it = cache.find(c);
        if (it == cache.end()) it = cache.emplace(c, gen.generateColumn(c)).first;
        const i32 ry = y - kWorldMinY;
        return it->second[static_cast<size_t>(ry / kChunkSize)].get(localOf(x), ry % kChunkSize, localOf(z));
    }
};

} // namespace

namespace
{

struct WalkResult
{
    float covered = 0.0f, ideal = 0.0f;
    int steppedUp = 0;
};

// Walk 25 s in 8 directions from the origin with no jump input.
WalkResult walkStar(const WorldGenerator& g, const BlockRegistry& blocks)
{
    GeneratedSampler sampler(g);
    VoxelCollision world(sampler, &blocks);
    WalkResult r;
    for (int dir = 0; dir < 8; ++dir)
    {
        CharacterState s;
        const float x0 = 0.5f, z0 = 0.5f;
        s.position = {x0, g.surfaceHeight(0, 0) + 1.0f, z0};
        CharacterInput in;
        in.yaw = static_cast<float>(dir) * 0.7853982f;
        in.move = {0.0f, 1.0f};
        float lastY = s.position.y;
        for (int i = 0; i < 25 * 60; ++i)
        {
            stepCharacter(s, in, 1.0f / 60.0f, world);
            if (s.onGround && s.position.y > lastY + 0.2f) ++r.steppedUp;
            lastY = s.position.y;
        }
        r.covered += std::sqrt((s.position.x - x0) * (s.position.x - x0) + (s.position.z - z0) * (s.position.z - z0));
        r.ideal += 25.0f * CharacterParams{}.walkSpeed;
    }
    return r;
}

} // namespace

TEST_CASE("A character walks across generated terrain without jumping")
{
    // Gentle terrain (one rolling biome): partial blocks and ramps keep every slope walkable.
    test::TestWorld gentle(false);
    gentle.data.biomes.resize(1);
    gentle.data.biomes[0].rollAmp = 10.0f;
    const WorldGenerator g1(1337, gentle.data, gentle.blocks, gentle.stamps);
    const WalkResult a = walkStar(g1, gentle.blocks);
    MESSAGE("gentle: covered ", a.covered, " of ", a.ideal, " m, ", a.steppedUp, " auto step-ups");
    CHECK(a.covered > a.ideal * 0.95f);
    CHECK(a.steppedUp > 20); // the ground really is uneven

    // Steep ridged hills: real cliffs may stop a straight-line walker, but most ground is walkable.
    test::TestWorld w(false);
    const WorldGenerator g(1337, w.data, w.blocks, w.stamps);
    const WalkResult b = walkStar(g, w.blocks);
    MESSAGE("hills: covered ", b.covered, " of ", b.ideal, " m, ", b.steppedUp, " auto step-ups");
    CHECK(b.covered > b.ideal * 0.55f);
}
