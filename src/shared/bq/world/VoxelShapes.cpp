#include "bq/world/VoxelShapes.h"

#include <algorithm>

namespace bq
{

namespace
{

constexpr std::array<u8, 4> rotatePattern(std::array<u8, 4> p, int steps)
{
    for (int i = 0; i < (steps & 3); ++i)
    {
        // (x,z) -> (1-z, x):  c0->c1, c1->c3, c3->c2, c2->c0
        std::array<u8, 4> r{};
        r[1] = p[0];
        r[3] = p[1];
        r[2] = p[3];
        r[0] = p[2];
        p = r;
    }
    return p;
}

constexpr bool computeMainDiagonal(const std::array<u8, 4>& h)
{
    // Find the odd corner (differs from the other three). If none, any split works.
    for (int k = 0; k < 4; ++k)
    {
        const u8 other = h[static_cast<size_t>((k + 1) & 3)];
        bool allOtherEqual = true;
        for (int j = 0; j < 4; ++j)
            if (j != k && h[static_cast<size_t>(j)] != other) allOtherEqual = false;
        if (allOtherEqual && h[static_cast<size_t>(k)] != other) return k == 0 || k == 3;
    }
    return true;
}

ShapeGeom makeGeom(std::array<u8, 4> h)
{
    ShapeGeom g;
    g.h = h;
    g.empty = false;
    g.mainDiagonal = computeMainDiagonal(h);
    return g;
}

} // namespace

ShapeGeom shapeGeom(Voxel v)
{
    const int o = static_cast<int>(v.orientation());
    switch (v.shape())
    {
        case VoxelShape::Empty: return ShapeGeom{};
        case VoxelShape::Full: return makeGeom({4, 4, 4, 4});
        case VoxelShape::Partial:
        {
            const u8 q = static_cast<u8>(static_cast<int>(v.height()) + 1);
            return makeGeom({q, q, q, q});
        }
        case VoxelShape::Ramp: return makeGeom(rotatePattern({4, 4, 0, 0}, o));
        case VoxelShape::InnerCorner: return makeGeom(rotatePattern({4, 4, 0, 4}, o));
        case VoxelShape::OuterCorner: return makeGeom(rotatePattern({0, 4, 0, 0}, o));
    }
    return ShapeGeom{};
}

float surfaceHeight(const ShapeGeom& g, float fx, float fz)
{
    if (g.empty) return 0.0f;
    fx = std::clamp(fx, 0.0f, 1.0f);
    fz = std::clamp(fz, 0.0f, 1.0f);
    const float h00 = g.h[0] * 0.25f, h10 = g.h[1] * 0.25f, h01 = g.h[2] * 0.25f, h11 = g.h[3] * 0.25f;
    if (g.mainDiagonal)
    {
        if (fx >= fz) return h00 + (h10 - h00) * fx + (h11 - h10) * fz;
        return h00 + (h01 - h00) * fz + (h11 - h01) * fx;
    }
    if (fx + fz <= 1.0f) return h00 + (h10 - h00) * fx + (h01 - h00) * fz;
    return h11 + (h01 - h11) * (1.0f - fx) + (h10 - h11) * (1.0f - fz);
}

float maxSurfaceHeightInRect(const ShapeGeom& g, float x0, float x1, float z0, float z1)
{
    if (g.empty) return 0.0f;
    x0 = std::clamp(x0, 0.0f, 1.0f);
    x1 = std::clamp(x1, 0.0f, 1.0f);
    z0 = std::clamp(z0, 0.0f, 1.0f);
    z1 = std::clamp(z1, 0.0f, 1.0f);
    if (g.flatTop()) return g.h[0] * 0.25f;

    float best = 0.0f;
    auto consider = [&](float x, float z)
    { best = std::max(best, surfaceHeight(g, x, z)); };
    consider(x0, z0);
    consider(x1, z0);
    consider(x0, z1);
    consider(x1, z1);
    // Where the diagonal crosses the rectangle edges.
    auto diagZ = [&](float x)
    { return g.mainDiagonal ? x : 1.0f - x; };
    auto diagX = [&](float z)
    { return g.mainDiagonal ? z : 1.0f - z; };
    for (float x : {x0, x1})
    {
        const float z = diagZ(x);
        if (z >= z0 && z <= z1) consider(x, z);
    }
    for (float z : {z0, z1})
    {
        const float x = diagX(z);
        if (x >= x0 && x <= x1) consider(x, z);
    }
    return best;
}

EdgeProfile sideProfile(const ShapeGeom& g, Face f)
{
    if (g.empty) return {};
    switch (f)
    {
        case Face::PosX: return {g.h[1], g.h[3]};
        case Face::NegX: return {g.h[0], g.h[2]};
        case Face::PosZ: return {g.h[2], g.h[3]};
        case Face::NegZ: return {g.h[0], g.h[1]};
        default: return {};
    }
}

bool faceOccluded(const ShapeGeom& a, Face f, const ShapeGeom& b)
{
    if (b.empty) return false;
    switch (f)
    {
        case Face::PosY: return a.isFullCube(); // b's bottom is always a full square
        case Face::NegY: return b.flatTop() && b.h[0] == 4;
        default:
        {
            const EdgeProfile pa = sideProfile(a, f);
            const EdgeProfile pb = sideProfile(b, opposite(f));
            return pa.a <= pb.a && pa.b <= pb.b;
        }
    }
}

Voxel rotateVoxelCW(Voxel v, int steps)
{
    if (v.isEmpty()) return v;
    return Voxel::make(v.material(), v.shape(), v.height(), rotateCW(v.orientation(), steps));
}

} // namespace bq
