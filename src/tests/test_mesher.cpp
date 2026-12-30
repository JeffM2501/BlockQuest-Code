#include <doctest.h>

#include "TestWorld.h"

#include "bq/mesh/ChunkMesher.h"
#include "bq/world/Water.h"

#include <glm/geometric.hpp>

#include <set>

using namespace bq;

namespace
{

struct MesherFixture
{
    test::TestWorld world{false};
    test::GridSampler grid;
    MaterialId stone() const { return *world.blocks.find("stone"); }
    MaterialId planks() const { return *world.blocks.find("planks"); }
    ChunkMesh mesh(ChunkCoord c = {0, 0, 0}) const
    {
        return meshChunk(MeshInput::fromSampler(grid, world.blocks, c), world.blocks);
    }
};

size_t quadCount(const ChunkMesh& m) { return m.indices.size() / 6; }

// Every triangle's winding must agree with its encoded normal (front faces are CCW).
void checkWinding(const ChunkMesh& m)
{
    for (size_t i = 0; i + 2 < m.indices.size(); i += 3)
    {
        const auto a = decodeVertex(m.vertices[m.indices[i]]);
        const auto b = decodeVertex(m.vertices[m.indices[i + 1]]);
        const auto c = decodeVertex(m.vertices[m.indices[i + 2]]);
        const glm::vec3 n = glm::cross(b.position - a.position, c.position - a.position);
        CHECK(glm::dot(n, kMeshNormals[static_cast<size_t>(a.normal)]) > 0.0f);
    }
}

} // namespace

TEST_CASE("A single cube produces six quads with outward winding")
{
    MesherFixture f;
    f.grid.set(5, 5, 5, Voxel::make(f.stone()));
    const auto m = f.mesh();
    CHECK(quadCount(m) == 6);
    CHECK(m.vertices.size() == 24);
    checkWinding(m);
    for (const auto& v : m.vertices)
    {
        const auto d = decodeVertex(v);
        CHECK(d.material == f.stone());
        CHECK(d.ao == 3); // nothing around it
        if (d.normal != static_cast<int>(Face::NegY)) CHECK(d.sky == 15); // the underside is covered by the cube itself
        CHECK(d.position.x >= 5.0f);
        CHECK(d.position.x <= 6.0f);
    }
}

TEST_CASE("Adjacent cubes cull their shared faces and greedy-merge")
{
    MesherFixture f;
    f.grid.set(5, 5, 5, Voxel::make(f.stone()));
    f.grid.set(6, 5, 5, Voxel::make(f.stone()));
    const auto m = f.mesh();
    CHECK(quadCount(m) == 6); // 2x1x1 box: each side merges into one quad
    checkWinding(m);
}

TEST_CASE("A flat 32 x 32 floor merges into one quad per side")
{
    MesherFixture f;
    for (i32 z = -1; z <= 32; ++z)
        for (i32 x = -1; x <= 32; ++x) f.grid.set(x, 3, z, Voxel::make(f.stone()));
    const auto m = f.mesh();
    // Top + bottom, no side faces (neighbours across the chunk border are solid too).
    CHECK(quadCount(m) == 2);
}

TEST_CASE("Different materials or AO do not merge")
{
    MesherFixture f;
    for (i32 x = 0; x < 4; ++x) f.grid.set(x, 0, 0, Voxel::make(x < 2 ? f.stone() : f.planks()));
    const auto m = f.mesh();
    // Top/bottom/front/back split by material (2 each = 8) + 2 ends.
    CHECK(quadCount(m) == 10);
}

TEST_CASE("Ambient occlusion darkens the corner next to a wall")
{
    MesherFixture f;
    for (i32 x = 0; x < 3; ++x)
        for (i32 z = 0; z < 3; ++z) f.grid.set(x, 0, z, Voxel::make(f.stone()));
    f.grid.set(0, 1, 0, Voxel::make(f.stone())); // a block sitting on the corner
    const auto m = f.mesh();
    int darkest = 3;
    for (const auto& v : m.vertices)
    {
        const auto d = decodeVertex(v);
        if (d.normal == static_cast<int>(Face::PosY) && d.position.y == doctest::Approx(1.0f) &&
            d.position.x == doctest::Approx(1.0f) && d.position.z == doctest::Approx(1.0f))
            darkest = std::min(darkest, d.ao);
    }
    CHECK(darkest < 3);
}

TEST_CASE("Sky visibility darkens faces under an overhang")
{
    MesherFixture f;
    f.grid.set(2, 0, 2, Voxel::make(f.stone()));
    for (i32 x = 0; x < 6; ++x)
        for (i32 z = 0; z < 6; ++z) f.grid.set(x, 8, z, Voxel::make(f.stone())); // roof 8 m up
    const auto m = f.mesh();
    bool found = false;
    for (const auto& v : m.vertices)
    {
        const auto d = decodeVertex(v);
        if (d.normal == static_cast<int>(Face::PosY) && d.position.y == doctest::Approx(1.0f))
        {
            CHECK(d.sky < 15);
            found = true;
        }
    }
    CHECK(found);
}

TEST_CASE("Ramps and partials emit sloped/partial geometry and cull against full blocks")
{
    MesherFixture f;
    // Ramp rising east, with a full block to its east: the ramp's high (east) face is hidden,
    // and the full block's west face is hidden behind the ramp's full-height back.
    f.grid.set(4, 0, 4, Voxel::make(f.stone(), VoxelShape::Ramp, HeightLevel::Full, Orientation::East));
    f.grid.set(5, 0, 4, Voxel::make(f.stone()));
    const auto m = f.mesh();
    checkWinding(m);
    int slopeTris = 0, sideTris = 0;
    bool eastFaceOfRamp = false, westFaceOfCube = false;
    for (size_t i = 0; i < m.indices.size(); i += 3)
    {
        const auto a = decodeVertex(m.vertices[m.indices[i]]);
        const auto b = decodeVertex(m.vertices[m.indices[i + 1]]);
        const auto c = decodeVertex(m.vertices[m.indices[i + 2]]);
        if (a.normal == 7) ++slopeTris; // (-1,1,0)/sqrt2: rises toward +X
        if ((a.normal == 4 || a.normal == 5) && a.position.x <= 5.0f && b.position.x <= 5.0f && c.position.x <= 5.0f) ++sideTris;
        if (a.normal == 0 && a.position.x == doctest::Approx(5.0f)) eastFaceOfRamp = true;
        if (a.normal == 1 && a.position.x == doctest::Approx(5.0f)) westFaceOfCube = true;
    }
    CHECK(slopeTris == 2);
    CHECK(sideTris == 2); // one triangle on each of the north/south sides
    CHECK_FALSE(eastFaceOfRamp);
    CHECK_FALSE(westFaceOfCube);

    // A half-height partial: top at y = 0.5 and four rectangular sides.
    MesherFixture g;
    g.grid.set(1, 0, 1, Voxel::make(g.stone(), VoxelShape::Partial, HeightLevel::Half));
    const auto pm = g.mesh();
    checkWinding(pm);
    float topY = 0.0f;
    for (const auto& v : pm.vertices) topY = std::max(topY, decodeVertex(v).position.y);
    CHECK(topY == doctest::Approx(0.5f));
    CHECK(pm.indices.size() == (2 * 3) + 4 * 6 + 6); // top tris + 4 side quads + bottom
}

TEST_CASE("A row of identical ramps doesn't shade its own slope")
{
    // Three ramps rising east side by side (a hillside): the slope is one plane, so the middle
    // ramp's corners see nothing above them. A full block beside a low corner still shades it.
    MesherFixture f;
    for (int z = 3; z <= 5; ++z) f.grid.set(4, 0, z, Voxel::make(f.stone(), VoxelShape::Ramp, HeightLevel::Full, Orientation::East));
    auto slopeAo = [](const ChunkMesh& m, float z0, float z1)
    {
        int darkest = 3;
        for (const auto& v : m.vertices)
        {
            const auto d = decodeVertex(v);
            if (d.normal == 7 && d.position.z >= z0 && d.position.z <= z1) darkest = std::min(darkest, d.ao);
        }
        return darkest;
    };
    CHECK(slopeAo(f.mesh(), 4.0f, 5.0f) == 3);
    f.grid.set(4, 0, 6, Voxel::make(f.stone())); // a block beside the north ramp
    CHECK(slopeAo(f.mesh(), 6.0f, 6.0f) < 3);

    // Flat ground at the foot of a ramp: the ramp starts at ground level and rises away, so the
    // ground's top stays unshaded. A full block in its place shades it.
    auto groundAo = [](const ChunkMesh& m)
    {
        int darkest = 3;
        for (const auto& v : m.vertices)
        {
            const auto d = decodeVertex(v);
            if (d.normal == 2 && d.position.y == doctest::Approx(1.0f) && d.position.x <= 5.0f) darkest = std::min(darkest, d.ao);
        }
        return darkest;
    };
    MesherFixture g;
    g.grid.set(4, 0, 4, Voxel::make(g.stone()));
    g.grid.set(5, 0, 4, Voxel::make(g.stone()));
    g.grid.set(5, 1, 4, Voxel::make(g.stone(), VoxelShape::Ramp, HeightLevel::Full, Orientation::East));
    CHECK(groundAo(g.mesh()) == 3);
    g.grid.set(5, 1, 4, Voxel::make(g.stone()));
    CHECK(groundAo(g.mesh()) < 3);
}

TEST_CASE("Corner ramps produce both slope planes")
{
    MesherFixture f;
    f.grid.set(3, 0, 3, Voxel::make(f.stone(), VoxelShape::InnerCorner, HeightLevel::Full, Orientation::North));
    f.grid.set(6, 0, 3, Voxel::make(f.stone(), VoxelShape::OuterCorner, HeightLevel::Full, Orientation::South));
    const auto m = f.mesh();
    checkWinding(m);
    std::set<int> slopeNormals;
    for (const auto& v : m.vertices)
    {
        const int n = decodeVertex(v).normal;
        if (n >= 6) slopeNormals.insert(n);
    }
    CHECK(slopeNormals.size() == 4); // inner N: (0,1,1) + (-1,1,0); outer S: (0,1,-1) + (1,1,0)
}

TEST_CASE("Emissive posts become lights and do not cull neighbours")
{
    MesherFixture f;
    f.grid.set(2, 0, 2, Voxel::make(f.stone()));
    f.grid.set(2, 1, 2, Voxel::make(*f.world.blocks.find("torch")));
    const auto m = f.mesh();
    REQUIRE(m.lights.size() == 1);
    CHECK(m.lights[0].position.x == doctest::Approx(2.5f));
    CHECK(m.lights[0].position.y > 1.0f);
    // The stone's top face is still drawn under the torch.
    bool top = false;
    for (const auto& v : m.vertices)
    {
        const auto d = decodeVertex(v);
        if (d.normal == 2 && d.material == f.stone()) top = true;
    }
    CHECK(top);
}

TEST_CASE("Blocks with particles and emissive model blocks emit mesh entries")
{
    const BlockRegistry blocks(parseBlockDefs(R"({"blocks":[
        {"id":0,"name":"air","solid":false,"render":"none"},
        {"id":1,"name":"campfire","solid":false,"render":"model","model":"campfire_simiple",
         "light":{"color":[1.0,0.55,0.22],"radius":14.0,"intensity":2.4,"flicker":0.6},
         "particles":{"effect":"block.campfire","offset":[0.0,0.25,0.0]}},
        {"id":2,"name":"smoke_stone","particles":"block.smoke"}
    ]})")
            .items);
    const MaterialId campfire = *blocks.find("campfire");
    const MaterialId smokeStone = *blocks.find("smoke_stone");
    test::GridSampler grid;
    grid.set(2, 1, 3, Voxel::make(campfire));
    grid.set(4, 1, 3, Voxel::make(smokeStone));
    const ChunkMesh m = meshChunk(MeshInput::fromSampler(grid, blocks, {0, 0, 0}), blocks);
    REQUIRE(m.lights.size() == 1);
    CHECK(m.lights[0].material == campfire);
    REQUIRE(m.particles.size() == 2);
    CHECK(m.particles[0].material == campfire);
    CHECK(m.particles[0].position.x == doctest::Approx(2.5f));
    CHECK(m.particles[0].position.y == doctest::Approx(1.25f));
    CHECK(m.particles[0].position.z == doctest::Approx(3.5f));
    CHECK(m.particles[1].material == smokeStone);
    CHECK(m.particles[1].position.x == doctest::Approx(4.5f));
    CHECK(m.particles[1].position.y == doctest::Approx(1.5f));
    CHECK(m.particles[1].position.z == doctest::Approx(3.5f));
}

TEST_CASE("Chunk border faces use neighbour voxels")
{
    MesherFixture f;
    f.grid.set(31, 0, 0, Voxel::make(f.stone()));
    f.grid.set(32, 0, 0, Voxel::make(f.stone())); // lives in the next chunk
    const auto m = f.mesh();
    CHECK(quadCount(m) == 5); // +X face hidden by the neighbour chunk's block
    const auto empty = f.mesh({5, 5, 5});
    CHECK(empty.empty());
}

TEST_CASE("Cross plants sink onto partial blocks below them")
{
    const BlockRegistry blocks(parseBlockDefs(R"({"blocks":[
        {"id":0,"name":"air","solid":false,"render":"none"},
        {"id":1,"name":"dirt"},
        {"id":2,"name":"flower","solid":false,"render":"cross","replaceable":true}]})")
            .items);
    test::GridSampler grid;
    grid.set(5, 4, 5, Voxel::make(1, VoxelShape::Partial, HeightLevel::Quarter)); // top at y = 4.25
    grid.set(5, 5, 5, Voxel::make(2));
    grid.set(9, 4, 9, Voxel::make(1));                                            // full block: top at 5
    grid.set(9, 5, 9, Voxel::make(2));
    const auto m = meshChunk(MeshInput::fromSampler(grid, blocks, {0, 0, 0}), blocks);
    float lowOnPartial = 99.0f, lowOnFull = 99.0f;
    for (const auto& v : m.vertices)
    {
        const auto d = decodeVertex(v);
        if (!d.cross) continue;
        if (d.position.x < 7.0f) lowOnPartial = std::min(lowOnPartial, d.position.y);
        else lowOnFull = std::min(lowOnFull, d.position.y);
    }
    CHECK(lowOnPartial == doctest::Approx(4.25f));
    CHECK(lowOnFull == doctest::Approx(5.0f));
}

TEST_CASE("A plant at a chunk's floor sinks too: the chunk below draws it")
{
    const BlockRegistry blocks(parseBlockDefs(R"({"blocks":[
        {"id":0,"name":"air","solid":false,"render":"none"},
        {"id":1,"name":"dirt"},
        {"id":2,"name":"flower","solid":false,"render":"cross","replaceable":true}]})")
            .items);
    test::GridSampler grid;
    grid.set(5, 31, 5, Voxel::make(1, VoxelShape::Partial, HeightLevel::Quarter)); // top at y = 31.25
    grid.set(5, 32, 5, Voxel::make(2));
    grid.set(9, 31, 9, Voxel::make(1)); // full block: this plant stays in its own chunk
    grid.set(9, 32, 9, Voxel::make(2));
    auto plants = [&](ChunkCoord c, float& low)
    {
        size_t n = 0;
        low = 99.0f;
        for (const auto& v : meshChunk(MeshInput::fromSampler(grid, blocks, c), blocks).vertices)
            if (const auto d = decodeVertex(v); d.cross)
            {
                ++n;
                low = std::min(low, d.position.y);
            }
        return n;
    };
    float below = 0.0f, above = 0.0f;
    const size_t n = plants({0, 0, 0}, below);
    CHECK(n > 0);
    CHECK(below == doctest::Approx(31.25f));
    CHECK(plants({0, 1, 0}, above) == n); // the one on the full block, and only that
    CHECK(above == doctest::Approx(0.0f));
}

TEST_CASE("Water goes in its own range: surfaces against air, steps down to lower water")
{
    const BlockRegistry blocks(parseBlockDefs(R"({"blocks":[
        {"id":0,"name":"air","solid":false,"render":"none"},
        {"id":1,"name":"stone"},
        {"id":2,"name":"water","render":"liquid"}]})")
            .items);
    CHECK(blocks.liquid(MaterialId{2}));
    CHECK_FALSE(blocks.solid(MaterialId{2}));
    test::GridSampler grid;
    // A 2 x 1 pool of sources on a stone floor, walled on every side but +X, where flowing water
    // (level 1) continues one cell lower down the wall.
    for (int x = 4; x <= 7; ++x)
        for (int z = 4; z <= 6; ++z) grid.set(x, 3, z, Voxel::make(1));
    for (int z = 4; z <= 6; ++z) grid.set(3, 4, z, Voxel::make(1));
    for (int x = 3; x <= 6; ++x)
    {
        grid.set(x, 4, 4, Voxel::make(1));
        grid.set(x, 4, 6, Voxel::make(1));
    }
    grid.set(4, 4, 5, water::make(2, 0));
    grid.set(5, 4, 5, water::make(2, 0));
    grid.set(6, 4, 5, water::make(2, 1));
    const auto m = meshChunk(MeshInput::fromSampler(grid, blocks, {0, 0, 0}), blocks);
    REQUIRE_FALSE(m.waterIndices.empty());
    int tops = 0, sides = 0;
    float sourceTop = 0.0f, flowTop = 0.0f;
    for (size_t i = 0; i < m.waterIndices.size(); i += 6)
    {
        const auto d = decodeVertex(m.vertices[m.waterIndices[i]]);
        CHECK(d.material == 2);
        if (d.normal == static_cast<int>(Face::PosY))
        {
            ++tops;
            (d.position.x < 6.0f ? sourceTop : flowTop) = d.position.y;
        }
        else if (d.normal != static_cast<int>(Face::NegY)) ++sides;
    }
    CHECK(tops == 3);                                   // one per water cell
    CHECK(sourceTop == doctest::Approx(4.875f));        // 1/8 m under the block top
    CHECK(flowTop == doctest::Approx(4.625f));          // level 1: 5/8
    // Sides: the step from the sources down to the flowing cell, and the flowing cell's open +X face.
    // Nothing between the two sources, nothing against the stone walls.
    CHECK(sides == 2);
    for (u32 idx : m.indices) CHECK(decodeVertex(m.vertices[idx]).material != 2); // no water in the opaque range
    // The stone faces behind the water still draw (water hides nothing).
    bool floorUnderWater = false;
    for (size_t i = 0; i < m.indices.size(); i += 3)
    {
        const auto d = decodeVertex(m.vertices[m.indices[i]]);
        if (d.material == 1 && d.normal == static_cast<int>(Face::PosY) && d.position.y == doctest::Approx(4.0f)) floorUnderWater = true;
    }
    CHECK(floorUnderWater);

    // Faces under water carry the surface height for the caustics; dry faces carry 0.
    int wetFloor = 0;
    for (const auto& v : m.vertices)
    {
        const auto d = decodeVertex(v);
        if (d.material != 1 || d.normal != static_cast<int>(Face::PosY)) continue;
        if (d.position.y == doctest::Approx(5.0f)) CHECK(d.waterTop == 0); // wall tops: dry
        if (d.waterTop == 0) continue;
        ++wetFloor;
        CHECK(d.position.y == doctest::Approx(4.0f));
        const float surface = static_cast<float>(d.waterTop - 1) * 0.25f;
        CHECK(surface > 4.5f);
        CHECK(surface <= 5.0f);
    }
    CHECK(wetFloor > 0);
}

TEST_CASE("Water ramps: a one-block step in water slopes down to the lower surface")
{
    // The shapes for each set of low corners (index x + 2 * z); none fits two opposite ones.
    CHECK(water::slopedSource(2, 0b1010).shape() == VoxelShape::Ramp); // +X side low
    CHECK(water::slopedSource(2, 0b0011).shape() == VoxelShape::Ramp); // -Z side low
    CHECK(water::slopedSource(2, 0b1000).shape() == VoxelShape::InnerCorner);
    CHECK(water::slopedSource(2, 0b1110).shape() == VoxelShape::OuterCorner);
    CHECK(water::slopedSource(2, 0b1001).shape() == VoxelShape::Full);
    CHECK(water::slopedSource(2, 0).shape() == VoxelShape::Full);
    const Voxel ramp = water::slopedSource(2, 0b1010);
    CHECK(water::isSource(ramp));
    CHECK(water::sloped(ramp));
    CHECK(water::cornerEighths(ramp, false, Voxel::air()) == std::array<int, 4>{7, -1, 7, -1});
    CHECK(water::cornerEighths(water::make(2, 0), true, ramp) == std::array<int, 4>{8, 7, 8, 7}); // under it
    CHECK(water::surfaceMetres(ramp, false, 0.0f, 0.5f) == doctest::Approx(0.875f));
    CHECK(water::surfaceMetres(ramp, false, 1.0f, 0.5f) == doctest::Approx(-0.125f));
    CHECK(water::surfaceMetres(ramp, false, 0.5f, 0.5f) == doctest::Approx(0.375f));

    const BlockRegistry blocks(parseBlockDefs(R"({"blocks":[
        {"id":0,"name":"air","solid":false,"render":"none"},
        {"id":1,"name":"stone"},
        {"id":2,"name":"water","render":"liquid"}]})")
            .items);
    test::GridSampler grid;
    // A channel along +X between stone walls (z = 4 and 6, x = 3 and 8). Water at x = 4..5
    // stands a block higher than at x = 6..7; x = 5's top cell is the ramp down to it.
    for (int x = 3; x <= 8; ++x)
        for (int y = 3; y <= 5; ++y)
        {
            grid.set(x, y, 4, Voxel::make(1));
            grid.set(x, y, 6, Voxel::make(1));
        }
    for (int y = 3; y <= 5; ++y)
    {
        grid.set(3, y, 5, Voxel::make(1));
        grid.set(8, y, 5, Voxel::make(1));
    }
    for (int x = 4; x <= 7; ++x) grid.set(x, 3, 5, Voxel::make(1));
    grid.set(4, 4, 5, Voxel::make(1)); // the upper bed
    grid.set(4, 5, 5, water::make(2, 0));
    grid.set(5, 4, 5, water::make(2, 0));
    grid.set(5, 5, 5, ramp);
    grid.set(6, 4, 5, water::make(2, 0));
    grid.set(7, 4, 5, water::make(2, 0));
    const auto m = meshChunk(MeshInput::fromSampler(grid, blocks, {0, 0, 0}), blocks);
    REQUIRE_FALSE(m.waterIndices.empty());
    for (u32 idx : m.indices) CHECK(decodeVertex(m.vertices[idx]).material != 2); // the slope is in the water range too
    bool slope = false;
    for (size_t i = 0; i + 2 < m.waterIndices.size(); i += 3)
    {
        const auto d = decodeVertex(m.vertices[m.waterIndices[i]]);
        const glm::vec3 n = kMeshNormals[static_cast<size_t>(d.normal)];
        // Nothing faces +X: no wall of water at the step.
        CHECK(d.normal != static_cast<int>(Face::PosX));
        if (n.y > 0.0f && n.x > 0.0f) slope = true;
    }
    CHECK(slope);
    // The slope runs from the upper surface (5 7/8) down to the lower one (4 7/8), and no water
    // stands above the lower surface beyond the step.
    bool high = false, low = false;
    for (u32 idx : m.waterIndices)
    {
        const auto d = decodeVertex(m.vertices[idx]);
        if (d.position.x == doctest::Approx(5.0f) && d.position.y == doctest::Approx(5.875f)) high = true;
        if (d.position.x == doctest::Approx(6.0f) && d.position.y == doctest::Approx(4.875f)) low = true;
        if (d.position.x >= 6.0f) CHECK(d.position.y <= 4.876f);
    }
    CHECK(high);
    CHECK(low);
}

TEST_CASE("Gather nodes with a model list the faces open to the air")
{
    const BlockRegistry blocks(parseBlockDefs(R"({"blocks":[
        {"id":0,"name":"air","solid":false,"render":"none"},
        {"id":1,"name":"stone"},
        {"id":2,"name":"ore","gather":{"drops":[{"item":"coal"}],"model":"nodes/coal_ore","depleted":"stone"}},
        {"id":3,"name":"plain_ore","gather":{"drops":[{"item":"coal"}],"depleted":"stone"}},
        {"id":4,"name":"fence","render":"post"}]})")
            .items);
    REQUIRE(blocks.nodeModel(2));
    CHECK_FALSE(blocks.nodeModel(3));
    test::GridSampler grid;
    // Two layers of stone with the ore set into the top one: only its top is open.
    for (int x = 2; x <= 6; ++x)
        for (int y = 2; y <= 3; ++y)
            for (int z = 2; z <= 6; ++z) grid.set(x, y, z, Voxel::make(1));
    grid.set(4, 3, 4, Voxel::make(2));
    // Ore buried all round: no node at all.
    for (int x = 9; x <= 11; ++x)
        for (int y = 2; y <= 4; ++y)
            for (int z = 9; z <= 11; ++z) grid.set(x, y, z, Voxel::make(1));
    grid.set(10, 3, 10, Voxel::make(2));
    // Ore without a model, in the open: no node either.
    grid.set(20, 3, 20, Voxel::make(3));
    // Ore on its own, a fence post on its east side (doesn't cover the face), stone below.
    grid.set(15, 8, 15, Voxel::make(2));
    grid.set(16, 8, 15, Voxel::make(4));
    grid.set(15, 7, 15, Voxel::make(1));
    const auto m = meshChunk(MeshInput::fromSampler(grid, blocks, {0, 0, 0}), blocks);
    REQUIRE(m.nodes.size() == 2);
    const MeshNode* floor = nullptr;
    const MeshNode* lone = nullptr;
    for (const auto& n : m.nodes) (n.cell.y == 3 ? floor : lone) = &n;
    REQUIRE(floor);
    REQUIRE(lone);
    CHECK(floor->cell == glm::ivec3(4, 3, 4));
    CHECK(floor->material == 2);
    CHECK(floor->faces == (1u << static_cast<int>(Face::PosY)));
    CHECK(floor->sky[static_cast<size_t>(Face::PosY)] > 0);
    CHECK(lone->faces == (0x3Fu & ~(1u << static_cast<int>(Face::NegY))));
}

TEST_CASE("Gather node faces are never merged and carry their corners")
{
    const BlockRegistry blocks(parseBlockDefs(R"({"blocks":[
        {"id":0,"name":"air","solid":false,"render":"none"},
        {"id":1,"name":"stone"},
        {"id":2,"name":"ore","gather":{"drops":[{"item":"coal"}],"depleted":"stone"}}]})")
            .items);
    test::GridSampler grid;
    // A 3 x 3 slab of ore and one of stone beside it: the stone's top merges, the ore's doesn't.
    for (int x = 2; x <= 4; ++x)
        for (int z = 2; z <= 4; ++z)
        {
            grid.set(x, 3, z, Voxel::make(2));
            grid.set(x + 6, 3, z, Voxel::make(1));
        }
    const auto m = meshChunk(MeshInput::fromSampler(grid, blocks, {0, 0, 0}), blocks);
    auto topQuads = [&](MaterialId mat)
    {
        int quads = 0;
        for (size_t i = 0; i + 3 < m.vertices.size(); i += 4)
        {
            const MeshVertex& v = m.vertices[i];
            if ((v.b & 0xFFFu) == mat && ((v.a >> 27) & 15u) == static_cast<u32>(Face::PosY)) ++quads;
        }
        return quads;
    };
    CHECK(topQuads(1) == 1);
    CHECK(topQuads(2) == 9);
    // Every ore vertex's corner bits put it back at its cell's centre (as voxel.vert.hlsl does).
    for (const auto& v : m.vertices)
    {
        if ((v.b & 0xFFFu) != 2u) continue;
        const u32 ni = (v.a >> 27) & 15u;
        REQUIRE(ni < 6u);
        const glm::vec3 p = glm::vec3(static_cast<float>(v.a & 511u), static_cast<float>((v.a >> 9) & 511u), static_cast<float>((v.a >> 18) & 511u)) * 0.125f;
        const int d = static_cast<int>(ni / 2u);
        glm::vec3 n(0.0f), u(0.0f), w(0.0f);
        n[d] = (ni % 2u) == 0u ? 1.0f : -1.0f;
        u[(d + 1) % 3] = 1.0f;
        w[(d + 2) % 3] = 1.0f;
        const glm::vec3 c = p - n * 0.5f + u * (((v.b >> 22) & 1u) ? -0.5f : 0.5f) + w * (((v.b >> 23) & 1u) ? -0.5f : 0.5f);
        CHECK(c.y == doctest::Approx(3.5f));
        CHECK(c.x == doctest::Approx(std::floor(c.x) + 0.5f));
        CHECK(c.z == doctest::Approx(std::floor(c.z) + 0.5f));
        CHECK(c.x > 2.0f);
        CHECK(c.x < 5.0f);
    }
}

TEST_CASE("Model blocks are listed with their facing and the sides they join")
{
    const auto parsed = parseBlockDefs(R"({"blocks":[
        {"id":0,"name":"air","solid":false,"render":"none"},
        {"id":1,"name":"stone"},
        {"id":2,"name":"fence","render":"model","model":"props/fence_post","connect":{"model":"props/fence_rail","group":"fence"}},
        {"id":3,"name":"gate","render":"model","model":"props/gate","connect":{"model":"props/fence_rail","group":"fence","solid":false}},
        {"id":4,"name":"bench","render":"model","model":"props/bench"},
        {"id":5,"name":"torch","solid":false,"render":"post"}]})");
    REQUIRE(parsed.ok());
    const BlockRegistry blocks(parsed.items);
    CHECK(blocks.def(2).connectGroup == "fence");
    CHECK_FALSE(blocks.def(2).allowPartial);
    CHECK(blocks.def(4).connectModel.empty());

    test::GridSampler grid;
    // Two fences in a row (x 1, 2), a gate on (3) that ignores the stone wall past it, a stone
    // block south of the first fence, and a bench facing east on its own.
    grid.set(1, 0, 1, Voxel::make(2));
    grid.set(2, 0, 1, Voxel::make(2));
    grid.set(3, 0, 1, Voxel::make(3));
    grid.set(4, 0, 1, Voxel::make(1));
    grid.set(1, 0, 2, Voxel::make(1));
    grid.set(1, 1, 1, Voxel::make(5)); // a torch on the post: neither joined nor hidden
    grid.set(8, 0, 8, Voxel::make(4, VoxelShape::Full, HeightLevel::Full, Orientation::East));
    const ChunkMesh m = meshChunk(MeshInput::fromSampler(grid, blocks, {0, 0, 0}), blocks);
    auto at = [&](glm::ivec3 c) -> const MeshNode*
    {
        for (const auto& n : m.nodes)
            if (n.cell == c) return &n;
        return nullptr;
    };
    constexpr u8 N = 1, E = 2, S = 4, W = 8;
    REQUIRE(m.nodes.size() == 4);
    REQUIRE(at({1, 0, 1}));
    CHECK(at({1, 0, 1})->modelBlock);
    CHECK((at({1, 0, 1})->connect & N) == 0);
    CHECK(at({1, 0, 1})->connect == (E | S)); // the next fence, and the stone (a full solid cube)
    CHECK(at({2, 0, 1})->connect == (E | W)); // fence and gate share the group
    CHECK(at({3, 0, 1})->connect == W);       // "solid": false: not to the stone
    CHECK(at({8, 0, 8})->connect == 0);
    CHECK(at({8, 0, 8})->orient == Orientation::East);
    CHECK(at({1, 0, 1})->sky[0] == 15);
    // Not cubes: the stone's faces toward the fence are still drawn (5 open faces of 6 + ...).
    bool westFace = false;
    for (const auto& v : m.vertices)
    {
        const auto d = decodeVertex(v);
        if (d.normal == 1 && d.material == 1 && d.position.x == doctest::Approx(4.0f)) westFace = true;
    }
    CHECK(westFace);
    // Collision: a solid model block is a whole cell.
    CHECK(blocks.collisionGeom(Voxel::make(2)).isFullCube());
}

TEST_CASE("Model block definitions are checked")
{
    auto bad = [](const char* block)
    {
        const auto r = parseBlockDefs(std::string(R"({"blocks":[{"id":0,"name":"air","solid":false,"render":"none"},)") + block + "]}");
        return !r.ok();
    };
    CHECK(bad(R"({"id":1,"name":"a","render":"model"})"));                                  // no model
    CHECK(bad(R"({"id":1,"name":"a","model":"props/x"})"));                                 // not render model
    CHECK(bad(R"({"id":1,"name":"a","render":"model","model":"props/x","connect":"y"})"));  // connect not an object
    CHECK(bad(R"({"id":1,"name":"a","render":"model","model":"props/x","connect":{"model":""}})")); // an empty model
    CHECK(bad(R"({"id":1,"name":"a","render":"model","model":"props/x","toggle":{"to":"a"}})"));  // toggles to itself
    CHECK(bad(R"({"id":1,"name":"a","render":"model","model":"props/x","toggle":{"to":"b","revert_seconds":-1}})"));
    CHECK_FALSE(bad(R"({"id":1,"name":"a","render":"model","model":"props/x","connect":{"group":"fence"}})")); // joins, draws nothing
    CHECK_FALSE(bad(R"({"id":1,"name":"a","render":"model","model":"props/x","connect":{"model":"props/y"}})"));
    CHECK(bad(R"({"id":1,"name":"a","flow_range":2})"));                                 // flow_range requires render liquid
    CHECK(bad(R"({"id":1,"name":"a","render":"liquid","flow_range":4})"));               // flow_range max is 3
    CHECK(bad(R"({"id":1,"name":"a","render":"liquid","flow_range":-1})"));              // flow_range min is 0
    CHECK(bad(R"({"id":1,"name":"a","contact_damage":-5})"));                            // negative contact_damage
    CHECK_FALSE(bad(R"({"id":1,"name":"lava","render":"liquid","flow_range":2,"contact_damage":30})"));
}

TEST_CASE("Emissive liquids (lava) emit lights and surface particles without buried duplicates or water caustics")
{
    const BlockRegistry blocks(parseBlockDefs(R"({"blocks":[
        {"id":0,"name":"air","solid":false,"render":"none"},
        {"id":1,"name":"stone"},
        {"id":2,"name":"lava","render":"liquid","flow_range":2,"contact_damage":30,
         "light":{"color":[1.0,0.45,0.12],"radius":12.0,"intensity":2.2},
         "particles":{"effect":"block.lava","offset":[0.0,0.85,0.0]}}
    ]})")
            .items);
    const MaterialId stone = *blocks.find("stone");
    const MaterialId lava = *blocks.find("lava");
    test::GridSampler grid;
    // A 1 x 2 x 1 stone pit: buried lava at y = 1 (surrounded by stone and covered by lava at y = 2),
    // and surface lava at y = 2 open to the air at the top.
    for (i32 y = 0; y <= 2; ++y)
        for (i32 z = 4; z <= 6; ++z)
            for (i32 x = 4; x <= 6; ++x)
                if (y == 0 || x != 5 || z != 5) grid.set(x, y, z, Voxel::make(stone));
    grid.set(5, 1, 5, water::make(lava, 0)); // buried: no exposed faces
    grid.set(5, 2, 5, water::make(lava, 0)); // exposed top face

    const ChunkMesh m = meshChunk(MeshInput::fromSampler(grid, blocks, {0, 0, 0}), blocks);
    REQUIRE_FALSE(m.waterIndices.empty());
    // Only the exposed surface cell emits a point light and particles; the buried cell does not.
    REQUIRE(m.lights.size() == 1);
    CHECK(m.lights[0].material == lava);
    CHECK(m.lights[0].position.x == doctest::Approx(5.5f));
    CHECK(m.lights[0].position.z == doctest::Approx(5.5f));
    CHECK(m.lights[0].position.y > 2.875f); // slightly above the lava surface so adjacent banks are lit
    REQUIRE(m.particles.size() == 1);
    CHECK(m.particles[0].material == lava);
    CHECK(m.particles[0].position.y == doctest::Approx(2.875f));
    // Stone faces touching lava do not receive underwater sunlight caustics.
    for (u32 idx : m.indices) CHECK(decodeVertex(m.vertices[idx]).waterTop == 0);
}
