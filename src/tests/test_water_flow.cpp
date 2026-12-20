// Server water flow (docs/WATER.md, ADR-0028): spills spread three cells from a source and drain
// when the gap is closed, falls drop straight down and spread where they land, sources never move
// or multiply, and the per-tick budget and unloaded columns are respected.
#include <doctest.h>

#include "TestWorld.h"

#include "bq/sim/WaterFlow.h"
#include "bq/world/Water.h"

#include <map>
#include <tuple>

using namespace bq;
using namespace bq::sim;

namespace
{

struct FlowWorld
{
    test::TestWorld tw{false};
    std::map<std::tuple<int, int, int>, Voxel> cells;
    int loadedMaxX = 1 << 20; // cells with x above this are "unloaded"
    WaterFlow flow{tw.blocks};

    static Voxel stone() { return Voxel::make(1); }
    static Voxel source() { return Voxel::make(9); }

    Voxel at(int x, int y, int z) const
    {
        const auto it = cells.find({x, y, z});
        return it == cells.end() ? Voxel::air() : it->second;
    }
    void put(int x, int y, int z, Voxel v) { cells[{x, y, z}] = v; }
    // An edit, as GameServer::editVoxel does it: change it, then queue it and its neighbours.
    void edit(int x, int y, int z, Voxel v)
    {
        put(x, y, z, v);
        flow.touch({x, y, z});
    }
    WaterFlow::Get get()
    {
        return [this](const glm::ivec3& c) -> std::optional<Voxel>
        {
            if (c.x > loadedMaxX) return std::nullopt;
            return at(c.x, c.y, c.z);
        };
    }
    WaterFlow::Set set()
    {
        return [this](const glm::ivec3& c, Voxel v)
        {
            if (c.x > loadedMaxX) return false;
            put(c.x, c.y, c.z, v);
            return true;
        };
    }
    int settle(size_t budget = 512)
    {
        int ticks = 0;
        while (flow.pending() > 0 && ticks < 500)
        {
            flow.tick(get(), set(), budget);
            ++ticks;
        }
        return ticks;
    }
    // -1 = no water, 0 = source, 1..3 = flowing level.
    int level(int x, int y, int z) const
    {
        const Voxel v = at(x, y, z);
        return tw.blocks.liquid(v) ? water::level(v) : -1;
    }
    // A pool of sources at x <= 0 (z -3..3, y = 1) on a stone floor, walled at x = 1.
    void pool()
    {
        for (int z = -6; z <= 6; ++z)
            for (int x = -6; x <= 10; ++x) put(x, 0, z, stone());
        for (int z = -3; z <= 3; ++z)
        {
            for (int x = -3; x <= 0; ++x) put(x, 1, z, source());
            put(1, 1, z, stone());
        }
    }
};

} // namespace

TEST_CASE_FIXTURE(FlowWorld, "water flow: an opened wall spills three cells, closing it drains them")
{
    pool();
    edit(1, 1, 0, Voxel::air());
    settle();
    CHECK(level(1, 1, 0) == 1);
    CHECK(level(2, 1, 0) == 2);
    CHECK(level(3, 1, 0) == 3);
    CHECK(level(4, 1, 0) == -1);
    CHECK(level(2, 1, 1) == 3);
    CHECK(level(2, 1, -1) == 3);
    CHECK(level(3, 1, 1) == -1);
    CHECK(level(1, 2, 0) == -1); // nothing piles up
    for (int z = -3; z <= 3; ++z)
        for (int x = -3; x <= 0; ++x) CHECK(level(x, 1, z) == 0); // sources stay put

    // Fill the gap: the spill drains away completely.
    edit(1, 1, 0, stone());
    settle();
    for (int z = -6; z <= 6; ++z)
        for (int x = 1; x <= 10; ++x) CHECK(level(x, 1, z) == -1);
    CHECK(level(0, 1, 0) == 0);
}

TEST_CASE_FIXTURE(FlowWorld, "water flow: two sources never make a third")
{
    for (int x = -2; x <= 2; ++x) put(x, 0, 0, stone());
    put(-1, 1, 0, source());
    put(1, 1, 0, source());
    flow.touch({0, 1, 0});
    settle();
    CHECK(level(0, 1, 0) == 1); // flowing, not a source
    edit(-1, 1, 0, Voxel::air());
    edit(1, 1, 0, Voxel::air());
    settle();
    CHECK(level(0, 1, 0) == -1); // and it drains once they're gone
}

TEST_CASE_FIXTURE(FlowWorld, "water flow: falls drop straight down and spread where they land")
{
    for (int z = -5; z <= 5; ++z)
        for (int x = -5; x <= 5; ++x) put(x, 0, z, stone());
    put(0, 6, 0, stone()); // the overhang the spring hangs under
    edit(0, 5, 0, source());
    settle();
    for (int y = 1; y <= 4; ++y) CHECK(level(0, y, 0) == 1); // a column of falling water
    CHECK(level(1, 3, 0) == -1);                              // no sheets beside it in mid-air
    CHECK(level(1, 1, 0) == 1);                               // it spreads where it lands
    CHECK(level(2, 1, 0) == 2);
    CHECK(level(3, 1, 0) == 3);
    CHECK(level(4, 1, 0) == -1);
    CHECK(level(0, 5, 0) == 0);

    // Remove the spring: the whole fall and its pool drain.
    edit(0, 5, 0, Voxel::air());
    settle();
    for (int y = 1; y <= 5; ++y)
        for (int x = -4; x <= 4; ++x) CHECK(level(x, y, 0) == -1);
}

TEST_CASE_FIXTURE(FlowWorld, "water flow: the per-tick budget holds and unloaded cells are left alone")
{
    pool();
    loadedMaxX = 2;
    edit(1, 1, 0, Voxel::air());
    const size_t before = flow.pending();
    REQUIRE(before > 2);
    const size_t changed = flow.tick(get(), set(), 2);
    CHECK(changed <= 2);
    CHECK(flow.pending() >= before - 2);
    settle(2);
    CHECK(level(2, 1, 0) == 2);
    CHECK(level(3, 1, 0) == -1); // its column isn't loaded
}

TEST_CASE_FIXTURE(FlowWorld, "lava flow: spreads with a smaller range (2 cells) than water and drains cleanly")
{
    const MaterialId lavaId = *tw.blocks.find("lava");
    const Voxel lavaSource = Voxel::make(lavaId);
    CHECK(tw.blocks.flowRange(lavaId) == 2);
    CHECK(tw.blocks.flowRange(*tw.blocks.find("water")) == 3);

    for (int z = -6; z <= 6; ++z)
        for (int x = -6; x <= 10; ++x) put(x, 0, z, stone());
    for (int z = -3; z <= 3; ++z)
    {
        for (int x = -3; x <= 0; ++x) put(x, 1, z, lavaSource);
        put(1, 1, z, stone());
    }

    // Open the wall: lava spills 2 cells sideways (levels 1 and 2), stopping short of cell 3.
    edit(1, 1, 0, Voxel::air());
    settle();
    CHECK(at(1, 1, 0).material() == lavaId);
    CHECK(level(1, 1, 0) == 1);
    CHECK(at(2, 1, 0).material() == lavaId);
    CHECK(level(2, 1, 0) == 2);
    CHECK(level(3, 1, 0) == -1); // shorter range than water
    CHECK(level(2, 1, 1) == -1); // water reaches (2, 1, +-1) at level 3; lava stops at level 2
    CHECK(level(2, 1, -1) == -1);

    // Close the wall: the lava spill drains away completely.
    edit(1, 1, 0, stone());
    settle();
    for (int z = -6; z <= 6; ++z)
        for (int x = 1; x <= 10; ++x) CHECK(level(x, 1, z) == -1);
    CHECK(at(0, 1, 0) == lavaSource);

    // Falling lava drops straight down and spreads 2 cells where it lands.
    put(7, 5, 0, stone());
    edit(7, 4, 0, lavaSource);
    settle();
    for (int y = 1; y <= 3; ++y) CHECK(level(7, y, 0) == 1);
    CHECK(level(8, 2, 0) == -1); // no mid-air sheets
    CHECK(level(8, 1, 0) == 1);
    CHECK(level(9, 1, 0) == 2);
    CHECK(level(8, 1, 1) == 2);  // diagonal fan at Manhattan distance 2
    CHECK(level(8, 1, -1) == 2);
    CHECK(level(9, 1, 1) == -1);
    CHECK(level(10, 1, 0) == -1);
    edit(7, 4, 0, Voxel::air());
    settle();
    for (int y = 1; y <= 4; ++y)
        for (int x = 4; x <= 10; ++x) CHECK(level(x, y, 0) == -1);
}
