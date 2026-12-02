#include <doctest.h>

#include "bq/world/BlockRegistry.h"
#include "bq/world/VoxelShapes.h"
#include "bq/world/WorldCoords.h"

using namespace bq;

namespace
{
Voxel ramp(Orientation o) { return Voxel::make(1, VoxelShape::Ramp, HeightLevel::Full, o); }
Voxel inner(Orientation o) { return Voxel::make(1, VoxelShape::InnerCorner, HeightLevel::Full, o); }
Voxel outer(Orientation o) { return Voxel::make(1, VoxelShape::OuterCorner, HeightLevel::Full, o); }
Voxel partial(HeightLevel h) { return Voxel::make(1, VoxelShape::Partial, h); }
} // namespace

TEST_CASE("Partial blocks are flat at their quarter height")
{
    CHECK(surfaceHeight(partial(HeightLevel::Quarter), 0.3f, 0.7f) == doctest::Approx(0.25f));
    CHECK(surfaceHeight(partial(HeightLevel::Half), 0.9f, 0.1f) == doctest::Approx(0.5f));
    CHECK(surfaceHeight(partial(HeightLevel::ThreeQuarter), 0.5f, 0.5f) == doctest::Approx(0.75f));
    CHECK(shapeGeom(partial(HeightLevel::Full)).isFullCube());
    CHECK(shapeGeom(Voxel::make(1)).isFullCube());
    CHECK(shapeGeom(Voxel::air()).empty);
}

TEST_CASE("Ramps rise toward their orientation")
{
    // North = -Z: high at fz = 0.
    CHECK(surfaceHeight(ramp(Orientation::North), 0.5f, 0.0f) == doctest::Approx(1.0f));
    CHECK(surfaceHeight(ramp(Orientation::North), 0.5f, 1.0f) == doctest::Approx(0.0f));
    CHECK(surfaceHeight(ramp(Orientation::North), 0.2f, 0.25f) == doctest::Approx(0.75f));
    CHECK(surfaceHeight(ramp(Orientation::East), 1.0f, 0.5f) == doctest::Approx(1.0f));
    CHECK(surfaceHeight(ramp(Orientation::East), 0.25f, 0.9f) == doctest::Approx(0.25f));
    CHECK(surfaceHeight(ramp(Orientation::South), 0.5f, 0.6f) == doctest::Approx(0.6f));
    CHECK(surfaceHeight(ramp(Orientation::West), 0.0f, 0.5f) == doctest::Approx(1.0f));
    CHECK(surfaceHeight(ramp(Orientation::West), 0.7f, 0.5f) == doctest::Approx(0.3f));
}

TEST_CASE("Corner ramps are the max (inner) and min (outer) of two ramps")
{
    const Orientation all[] = {Orientation::North, Orientation::East, Orientation::South, Orientation::West};
    for (Orientation o : all)
    {
        const Voxel a = ramp(o), b = ramp(rotateCW(o));
        for (float fx = 0.0f; fx <= 1.0f; fx += 0.125f)
            for (float fz = 0.0f; fz <= 1.0f; fz += 0.125f)
            {
                const float ha = surfaceHeight(a, fx, fz), hb = surfaceHeight(b, fx, fz);
                CHECK(surfaceHeight(inner(o), fx, fz) == doctest::Approx(std::max(ha, hb)));
                CHECK(surfaceHeight(outer(o), fx, fz) == doctest::Approx(std::min(ha, hb)));
            }
    }
}

TEST_CASE("Rotating a voxel rotates its surface")
{
    // Rotating ramp N clockwise once gives ramp E: the point (x,z) maps to (1-z, x).
    for (float fx = 0.0f; fx <= 1.0f; fx += 0.25f)
        for (float fz = 0.0f; fz <= 1.0f; fz += 0.25f)
        {
            const float before = surfaceHeight(outer(Orientation::North), fx, fz);
            const float after = surfaceHeight(rotateVoxelCW(outer(Orientation::North), 1), 1.0f - fz, fx);
            CHECK(before == doctest::Approx(after));
        }
    CHECK(rotateVoxelCW(ramp(Orientation::West), 1).orientation() == Orientation::North);
    CHECK(rotateVoxelCW(ramp(Orientation::North), 6).orientation() == Orientation::South);
}

TEST_CASE("maxSurfaceHeightInRect is exact for sloped shapes")
{
    const ShapeGeom r = shapeGeom(ramp(Orientation::East)); // h = fx
    CHECK(maxSurfaceHeightInRect(r, 0.1f, 0.4f, 0.0f, 1.0f) == doctest::Approx(0.4f));
    const ShapeGeom o = shapeGeom(outer(Orientation::North)); // single high NE corner, h = min(fx, 1-fz)
    CHECK(maxSurfaceHeightInRect(o, 0.0f, 1.0f, 0.0f, 1.0f) == doctest::Approx(1.0f));
    CHECK(maxSurfaceHeightInRect(o, 0.0f, 0.5f, 0.5f, 1.0f) == doctest::Approx(0.5f));
    // Diagonal crossing: inner corner N over the SW quarter: max(1-fz, fx) peaks at 0.5.
    const ShapeGeom i = shapeGeom(inner(Orientation::North));
    CHECK(maxSurfaceHeightInRect(i, 0.0f, 0.5f, 0.5f, 1.0f) == doctest::Approx(0.5f));
}

TEST_CASE("Face culling only hides fully covered faces")
{
    const ShapeGeom full = shapeGeom(Voxel::make(1));
    const ShapeGeom half = shapeGeom(partial(HeightLevel::Half));
    const ShapeGeom quarter = shapeGeom(partial(HeightLevel::Quarter));
    const ShapeGeom air{};

    CHECK(faceOccluded(full, Face::PosX, full));
    CHECK_FALSE(faceOccluded(full, Face::PosX, air));
    CHECK_FALSE(faceOccluded(full, Face::PosX, half));   // half neighbour leaves the top half visible
    CHECK(faceOccluded(half, Face::PosX, full));
    CHECK(faceOccluded(quarter, Face::NegZ, half));
    CHECK(faceOccluded(half, Face::NegZ, half));
    CHECK_FALSE(faceOccluded(half, Face::PosZ, quarter));

    // Top faces: only a full cube's top touches the cell above.
    CHECK(faceOccluded(full, Face::PosY, half));
    CHECK_FALSE(faceOccluded(half, Face::PosY, full));
    CHECK(faceOccluded(half, Face::NegY, full));
    CHECK_FALSE(faceOccluded(full, Face::NegY, half));

    // Ramp side triangles: two ramps facing the same way side by side hide each other's sides.
    const ShapeGeom rn = shapeGeom(ramp(Orientation::North));
    CHECK(faceOccluded(rn, Face::PosX, rn));
    CHECK(faceOccluded(rn, Face::NegX, rn));
    CHECK_FALSE(faceOccluded(rn, Face::PosX, shapeGeom(ramp(Orientation::South))));
    // A ramp's high back face is a full square: a full block behind it hides it, and vice versa.
    CHECK(faceOccluded(rn, Face::NegZ, full));
    CHECK(faceOccluded(full, Face::PosZ, rn));
    // The ramp's side triangle is covered by a full block, but not the other way round.
    CHECK(faceOccluded(rn, Face::PosX, full));
    CHECK_FALSE(faceOccluded(full, Face::NegX, rn));
}

TEST_CASE("World coordinate helpers floor correctly for negatives")
{
    CHECK(floorDiv(-1, 32) == -1);
    CHECK(floorDiv(-32, 32) == -1);
    CHECK(floorDiv(-33, 32) == -2);
    CHECK(floorDiv(31, 32) == 0);
    CHECK(localOf(-1) == 31);
    CHECK(localOf(-32) == 0);
    CHECK(chunkOf(-1, 40, 64) == ChunkCoord{-1, 1, 2});
}

TEST_CASE("BlockRegistry builds lookups from definitions")
{
    std::vector<BlockDef> defs(3);
    defs[0].id = 0;
    defs[0].name = "air";
    defs[0].solid = false;
    defs[0].render = BlockRender::None;
    defs[1].id = 1;
    defs[1].name = "stone";
    defs[2].id = 7;
    defs[2].name = "torch";
    defs[2].solid = false;
    defs[2].render = BlockRender::Post;
    defs[2].light = BlockLight{};
    BlockRegistry reg(defs);
    CHECK(reg.find("torch") == MaterialId{7});
    CHECK_FALSE(reg.find("nope"));
    CHECK(reg.solid(1));
    CHECK_FALSE(reg.solid(7));
    CHECK_FALSE(reg.solid(0));
    CHECK(reg.emissive(7));
    CHECK(reg.opaqueCube(1));
    CHECK_FALSE(reg.opaqueCube(7));
    CHECK(reg.collisionGeom(Voxel::make(7)).empty);
    CHECK(reg.occluderGeom(Voxel::make(7)).empty);
    CHECK_FALSE(reg.solid(3000)); // out of range is safe
}
