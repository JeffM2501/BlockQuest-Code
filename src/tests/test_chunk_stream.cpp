#include <doctest.h>

#include "TestWorld.h"

#include "bq/core/JobSystem.h"
#include "bq/sim/ChunkStreamer.h"
#include "bq/sim/ServerWorld.h"
#include "bq/worldgen/WorldGenerator.h"

#include <thread>
#include <unordered_map>

using namespace bq;
using namespace bq::sim;

namespace
{

struct StreamFixture
{
    test::TestWorld content{false};
    WorldGenerator gen{77, content.data, content.blocks, content.stamps};
    JobSystem jobs{4};
    ServerWorld world{gen, jobs};
    std::vector<net::Packet> sent;
    size_t bytesThisTick = 0, maxBytesPerTick = 0;

    void tick(ChunkStreamer& s, glm::vec3 pos, double now, u8 simRadius = 2)
    {
        const ColumnCoord c{floorDiv(floorToInt(pos.x), kChunkSize), floorDiv(floorToInt(pos.z), kChunkSize)};
        for (i32 dz = -simRadius; dz <= simRadius; ++dz)
            for (i32 dx = -simRadius; dx <= simRadius; ++dx) world.require({c.x + dx, c.z + dz}, now);
        jobs.waitIdle();
        world.update(now);
        bytesThisTick = 0;
        s.update({{1u, pos}}, now, [&](u32, const net::Packet& p)
        {
            sent.push_back(p);
            bytesThisTick += p.size(); }, [](u32)
        {
            return 0u;
        });
        maxBytesPerTick = std::max(maxBytesPerTick, bytesThisTick);
    }
};

} // namespace

TEST_CASE("Columns are announced nearest-first; hashes match what a client generates")
{
    StreamFixture f;
    StreamConfig cfg;
    cfg.radiusMax = 4;
    cfg.auditInterval = 1000.0;
    ChunkStreamer s(f.world, cfg);
    s.addClient(1, 4, 0.0);
    for (int t = 0; t < 20; ++t) f.tick(s, {16, 40, 16}, t * 0.05);

    size_t tokens = 0, hashed = 0;
    std::vector<ColumnCoord> order;
    for (const auto& p : f.sent)
    {
        auto info = net::decodeColumnInfo(p);
        if (!info) continue;
        if (info->hasHashes)
        {
            ++hashed;
            // The client generates the column from the seed and must get the same hashes.
            const auto local = f.gen.generateColumn({info->cx, info->cz});
            for (size_t i = 0; i < local.size(); ++i) CHECK(local[i].contentHash() == info->hashes[i]);
        }
        else
        {
            ++tokens;
            order.push_back({info->cx, info->cz});
        }
    }
    CHECK(tokens == 49); // circle of radius 4: 49 columns
    CHECK(hashed == 25); // simulation radius 2: 5 x 5 verified
    CHECK(order.front() == ColumnCoord{0, 0});
    // Nearest first: distances never shrink much along the announcement order.
    auto d2 = [](ColumnCoord c)
    { return c.x * c.x + c.z * c.z; };
    for (size_t i = 1; i < order.size(); ++i) CHECK(d2(order[i]) >= d2(order[i - 1]));
    CHECK(f.maxBytesPerTick <= cfg.budgetBytesPerTick + 100);
}

TEST_CASE("Edited columns are streamed as data; moving away unloads; requests are served")
{
    StreamFixture f;
    StreamConfig cfg;
    cfg.radiusMax = 3;
    cfg.auditInterval = 1000.0;
    ChunkStreamer s(f.world, cfg);
    s.addClient(1, 3, 0.0);
    for (int t = 0; t < 10; ++t) f.tick(s, {16, 40, 16}, t * 0.05);
    f.sent.clear();

    // Edit a voxel in the client's own column.
    REQUIRE(f.world.setVoxel(5, 10, 5, Voxel::make(4)));
    CHECK(f.world.version({0, 0}) == 1);
    for (int t = 10; t < 14; ++t) f.tick(s, {16, 40, 16}, t * 0.05);
    bool gotInfo = false, gotData = false;
    for (const auto& p : f.sent)
    {
        if (auto info = net::decodeColumnInfo(p); info && info->cx == 0 && info->cz == 0)
        {
            gotInfo = info->hasHashes && info->version == 1;
        }
        if (auto d = net::decodeChunkData(p))
        {
            auto c = Chunk::deserialize(d->blob);
            REQUIRE(c);
            CHECK(c->coord() == chunkOf(5, 10, 5));
            CHECK(c->get(5, localOf(10), 5) == Voxel::make(4));
            gotData = true;
        }
    }
    CHECK(gotInfo);
    CHECK(gotData);

    // With nothing left to send, an edit is still noticed (Stage 17: quiet ticks skip the search).
    for (int t = 0; t < 40; ++t) f.tick(s, {16, 40, 16}, 0.7);
    f.sent.clear();
    for (int t = 0; t < 5; ++t) f.tick(s, {16, 40, 16}, 0.7);
    CHECK(f.sent.empty());
    REQUIRE(f.world.setVoxel(5, 11, 5, Voxel::make(4)));
    f.tick(s, {16, 40, 16}, 0.7);
    CHECK(std::count_if(f.sent.begin(), f.sent.end(), [](const net::Packet& p)
    { return net::decodeColumnInfo(p) && net::decodeColumnInfo(p)->version == 2; }) == 1);

    // A client asking for a chunk (hash mismatch) gets it.
    f.sent.clear();
    s.onChunkRequest(1, {1, 0, 1});
    for (int t = 14; t < 17; ++t) f.tick(s, {16, 40, 16}, t * 0.05);
    bool served = false;
    for (const auto& p : f.sent)
        if (auto d = net::decodeChunkData(p)) served |= Chunk::deserialize(d->blob)->coord() == ChunkCoord{1, 0, 1};
    CHECK(served);

    // Walk 10 columns east: the old columns are unloaded.
    f.sent.clear();
    for (int t = 17; t < 30; ++t) f.tick(s, {16 + 32 * 10, 40, 16}, t * 0.05);
    size_t unloaded = 0;
    for (const auto& p : f.sent)
        if (auto u = net::decodeColumnUnload(p)) unloaded += u->columns.size();
    CHECK(unloaded > 20);
}

TEST_CASE("A client can ask to see further or less far while it plays")
{
    StreamFixture f;
    StreamConfig cfg;
    cfg.radiusMax = 5;
    cfg.auditInterval = 1000.0;
    ChunkStreamer s(f.world, cfg);
    s.addClient(1, 2, 0.0);
    double now = 0.0;
    auto run = [&]
    {
        for (int t = 0; t < 20; ++t) f.tick(s, {16, 40, 16}, now += 0.05);
    };
    run();
    CHECK(s.sentColumns(1) == 13); // the cells of a circle of radius 2
    s.setRadius(1, 5);
    run();
    CHECK(s.sentColumns(1) == 81);
    s.setRadius(1, 99); // clamped to the server's own most
    CHECK(s.radiusFor(1) == 5);
    // Nearer: what is past radius + 2 is unloaded, and nothing nearer is sent twice.
    f.sent.clear();
    s.setRadius(1, 2);
    run();
    size_t unloaded = 0, tokens = 0;
    for (const auto& p : f.sent)
    {
        if (auto u = net::decodeColumnUnload(p)) unloaded += u->columns.size();
        else if (auto i = net::decodeColumnInfo(p); i && !i->hasHashes) ++tokens;
    }
    CHECK(unloaded > 0);
    CHECK(tokens == 0);
    CHECK(s.sentColumns(1) == 81 - unloaded);
    CHECK(s.sentColumns(1) < 81);
    s.setRadius(7, 3); // nobody: nothing happens
}

TEST_CASE("Spot audits send real hashes for columns outside the simulation radius")
{
    StreamFixture f;
    StreamConfig cfg;
    cfg.radiusMax = 4;
    cfg.auditInterval = 0.05; // every tick, for the test
    ChunkStreamer s(f.world, cfg);
    s.addClient(1, 4, 0.0);
    for (int t = 0; t < 30; ++t) f.tick(s, {16, 40, 16}, t * 0.05);
    for (int t = 30; t < 34; ++t) f.tick(s, {16, 40, 16}, t * 0.05); // let audit jobs land
    size_t farHashed = 0;
    for (const auto& p : f.sent)
        if (auto info = net::decodeColumnInfo(p); info && info->hasHashes && (std::abs(info->cx) > 2 || std::abs(info->cz) > 2))
        {
            ++farHashed;
            const auto local = f.gen.generateColumn({info->cx, info->cz});
            for (size_t i = 0; i < local.size(); ++i) CHECK(local[i].contentHash() == info->hashes[i]);
        }
    CHECK(farHashed > 5);
    CHECK(s.stats().audits >= farHashed); // early audits may also cover simulation-radius columns
}
