#pragma once
// Geometry of the voxel shapes, shared by the mesher, collision and the character controller so
// what you see is exactly what you walk on. See docs/WORLD_ENGINE.md.
//
// Axes: +X = east, +Y = up, +Z = south (so north is -Z).
//
// Every non-empty shape is a solid with a full square bottom and a top surface described by four
// corner heights, in quarter metres (0..4):
//
//   corner index c = x + 2*z      c0=(0,0) NW   c1=(1,0) NE   c2=(0,1) SW   c3=(1,1) SE
//
// The top surface is two triangles split along one diagonal. For corner ramps the split runs
// through the "odd" corner (the one that differs from the other three), which makes the surface
// exactly max(rampA, rampB) for inner corners and min(rampA, rampB) for outer corners.
//
// Orientation is the direction the shape rises toward:
//   Ramp N        rises toward north: high corners NW, NE
//   InnerCorner N high on north and east sides: NW, NE, SE high; SW low
//   OuterCorner N only the NE corner is high
// Each step of orientation (N -> E -> S -> W) rotates the pattern 90 degrees clockwise seen from above.
#include "bq/core/Types.h"
#include "bq/schema/Voxel.h"

#include <array>

namespace bq
{

enum class Face : u8 { PosX = 0, NegX = 1, PosY = 2, NegY = 3, PosZ = 4, NegZ = 5 };
inline constexpr int kFaceCount = 6;

inline constexpr std::array<std::array<int, 3>, 6> kFaceDir = {{
    {1, 0, 0},
    {-1, 0, 0},
    {0, 1, 0},
    {0, -1, 0},
    {0, 0, 1},
    {0, 0, -1},
}};

constexpr Face opposite(Face f) { return static_cast<Face>(static_cast<u8>(f) ^ 1u); }

struct ShapeGeom
{
    std::array<u8, 4> h{};   // corner heights in quarters (0..4), index x + 2*z
    bool mainDiagonal = true; // split along c0-c3 (true) or c1-c2 (false)
    bool empty = true;

    constexpr bool isFullCube() const { return !empty && h[0] == 4 && h[1] == 4 && h[2] == 4 && h[3] == 4; }
    constexpr bool flatTop() const { return h[0] == h[1] && h[1] == h[2] && h[2] == h[3]; }
    constexpr u8 maxHeight() const
    {
        u8 m = h[0];
        for (u8 v : h) m = v > m ? v : m;
        return m;
    }
};

// Geometry for a voxel's shape bits (material is ignored). Partial at 100% is a full cube.
ShapeGeom shapeGeom(Voxel v);

// Top surface height (metres, 0..1) at a point inside the cell, fx/fz in [0,1].
float surfaceHeight(const ShapeGeom& g, float fx, float fz);
inline float surfaceHeight(Voxel v, float fx, float fz) { return surfaceHeight(shapeGeom(v), fx, fz); }

// Maximum surface height (metres) over the rectangle [x0,x1]x[z0,z1] inside the cell (clamped to
// [0,1]). Exact for the piecewise-planar surface. Used by collision.
float maxSurfaceHeightInRect(const ShapeGeom& g, float x0, float x1, float z0, float z1);

// Profile of a side face (PosX/NegX/PosZ/NegZ): the solid's height at the two ends of that edge, in
// quarters. "a" is at the lower world coordinate along the edge, "b" at the higher one, so the
// matching face of the neighbour cell uses the same convention and can be compared directly.
struct EdgeProfile
{
    u8 a = 0, b = 0;
};
EdgeProfile sideProfile(const ShapeGeom& g, Face f);

// True when face `f` of cell A is completely hidden by neighbour B (the cell across that face) and
// can be culled. Only exact coverage counts: B's touching face must contain A's face.
bool faceOccluded(const ShapeGeom& a, Face f, const ShapeGeom& b);

// Orientation helpers.
constexpr Orientation rotateCW(Orientation o, int steps = 1)
{
    return static_cast<Orientation>((static_cast<int>(o) + steps) & 3);
}
// Rotate a whole voxel 90 degrees clockwise `steps` times (only orientation changes).
Voxel rotateVoxelCW(Voxel v, int steps);

} // namespace bq
