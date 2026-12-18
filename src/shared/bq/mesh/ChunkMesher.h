#pragma once
// CPU chunk mesher (no GPU dependency, so it is unit-tested and runs on worker threads).
//
//  - Full cubes: greedy meshing per face direction/slice. Faces merge only when material, all four
//    AO values and sky visibility match, so lighting stays exact.
//    Gather nodes never merge: each face is one cell, and its vertices carry their corner in the
//    uv bits (cross clear), so the voxel shader can jiggle the node being harvested.
//  - Partial, ramp and corner blocks: per-cell templates generated from VoxelShapes (top surface
//    as two triangles, trapezoid/triangle sides, bottom), culled with faceOccluded().
//  - Post blocks (torch, campfire): a small centred box; emissive ones are reported as lights.
//  - Per-vertex ambient occlusion (classic 3-neighbour rule) and per-face sky visibility, baked
//    from column top heights so caves/interiors darken without flood-fill lighting.
//
// Vertex format (8 bytes), see docs/WORLD_ENGINE.md:
//   a: x(9) y(9) z(9) chunk-local position in 1/8 m units, normal index(4)
//   b: material(12) sky(4, 0..15) ao(2, 0 = darkest .. 3 = open) topHeight(3, quarters 1..4,
//      0 = 4: lets side faces of partial blocks crop their texture from the top) cross(1, plant
//      sprite) uv(2, explicit corner UV for sprites; a gather node face's corner along its axes) waterTop(8, 0 = dry; else the surface of the
//      water the face looks into, 1 + quarter metres above the chunk's floor: underwater caustics)
#include "bq/schema/Chunk.h"
#include "bq/world/BlockRegistry.h"
#include "bq/world/WorldCoords.h"

#include <glm/vec3.hpp>

#include <array>
#include <climits>
#include <vector>

namespace bq
{

inline constexpr i32 kMeshPad = kChunkSize + 2; // chunk plus a one-voxel border on every side
inline constexpr i32 kNoColumnTop = INT_MIN / 2;

// Voxels of the chunk plus its one-voxel neighbourhood, and the world-space height of the highest
// cube block in every column of that 34 x 34 area (including chunks above this one).
struct MeshInput
{
    ChunkCoord coord;
    std::vector<Voxel> voxels = std::vector<Voxel>(static_cast<size_t>(kMeshPad * kMeshPad * kMeshPad));
    std::vector<i32> columnTop = std::vector<i32>(static_cast<size_t>(kMeshPad * kMeshPad), kNoColumnTop);

    // x, y, z in [-1, 32]
    static constexpr size_t index(i32 x, i32 y, i32 z)
    {
        return static_cast<size_t>((x + 1) + (z + 1) * kMeshPad + (y + 1) * kMeshPad * kMeshPad);
    }
    Voxel at(i32 x, i32 y, i32 z) const { return voxels[index(x, y, z)]; }
    void set(i32 x, i32 y, i32 z, Voxel v) { voxels[index(x, y, z)] = v; }
    i32& top(i32 x, i32 z) { return columnTop[static_cast<size_t>((x + 1) + (z + 1) * kMeshPad)]; }
    i32 top(i32 x, i32 z) const { return columnTop[static_cast<size_t>((x + 1) + (z + 1) * kMeshPad)]; }

    // Slow generic builder (tests/tools): samples voxels and scans up to `scanAbove` metres above
    // the chunk for column tops.
    static MeshInput fromSampler(const VoxelSampler& sampler, const BlockRegistry& blocks, ChunkCoord coord, i32 scanAbove = 64);
};

struct MeshVertex
{
    u32 a = 0, b = 0;
};
static_assert(sizeof(MeshVertex) == 8);

struct MeshLight
{
    glm::vec3 position{0.0f}; // world space
    MaterialId material = 0;
};

struct MeshParticle
{
    glm::vec3 position{0.0f}; // world space
    MaterialId material = 0;
};

// A gather node with a model (ore pieces; GatherDef::model) and which of its faces are open to
// the air: the client draws the model on those faces (ClientNodes.cpp). Model blocks
// (BlockRender::Model) are listed here too, with `modelBlock` set.
struct MeshNode
{
    glm::ivec3 cell{0};           // world cell
    MaterialId material = 0;
    u8 faces = 0;                 // bit per Face (PosX, NegX, PosY, NegY, PosZ, NegZ) that is exposed
    std::array<u8, 6> sky{};      // sky visibility (0..15) in front of each face, as the mesh has it
    bool modelBlock = false;      // a model block: sky[0] is the light in its own cell
    Orientation orient = Orientation::North; // model block: the way it faces
    u8 connect = 0;               // model block: bit per Orientation (N, E, S, W) to draw connectModel toward
};

struct ChunkMesh
{
    std::vector<MeshVertex> vertices;
    std::vector<u32> indices;      // opaque and cutout geometry
    std::vector<u32> waterIndices; // liquid surfaces (same vertex array), drawn translucent after everything else
    std::vector<MeshLight> lights;
    std::vector<MeshParticle> particles;
    std::vector<MeshNode> nodes;
    bool empty() const { return indices.empty() && waterIndices.empty() && lights.empty() && particles.empty() && nodes.empty(); }
};

ChunkMesh meshChunk(const MeshInput& input, const BlockRegistry& blocks);

// Normal table shared with the shader (voxel.vert.hlsl): 6 axis normals then 4 45-degree slopes.
inline constexpr int kNormalCount = 10;
extern const std::array<glm::vec3, kNormalCount> kMeshNormals;

struct DecodedVertex
{
    glm::vec3 position; // chunk-local metres
    int normal;
    int ao;
    int sky;
    MaterialId material;
    int topHeight; // quarters, 1..4
    bool cross;
    int u, v;
    int waterTop; // 0 = dry, else 1 + water surface above the chunk floor in quarter metres
};
DecodedVertex decodeVertex(MeshVertex v);

} // namespace bq
