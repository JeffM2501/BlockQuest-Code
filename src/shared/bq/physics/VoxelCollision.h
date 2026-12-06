#pragma once
// Collision queries against voxel geometry (full, partial, ramp and corner shapes). Shapes are
// height fields inside their 1 m cell, from VoxelShapes, so collision matches the rendered mesh.
#include "bq/world/BlockRegistry.h"
#include "bq/world/WorldCoords.h"

#include <glm/vec3.hpp>

#include <optional>

namespace bq
{

struct Aabb
{
    glm::vec3 min{0.0f};
    glm::vec3 max{0.0f};
};

struct RayHit
{
    glm::ivec3 cell{0};
    glm::ivec3 normal{0}; // face entered through (zero if the ray started inside)
    float distance = 0.0f;
    Voxel voxel;
};

class VoxelCollision
{
public:
    // blocks may be null: then every non-empty voxel collides with its shape.
    VoxelCollision(const VoxelSampler& sampler, const BlockRegistry* blocks) : m_sampler(sampler), m_blocks(blocks) {}

    ShapeGeom geomAt(i32 x, i32 y, i32 z) const;

    // True if the box intersects any solid voxel volume (touching surfaces don't count).
    bool overlapsSolid(const Aabb& box) const;

    // Highest solid top surface (world y) among cells under the rectangle [x0,x1]x[z0,z1] whose
    // solid span [cellY, cellY + surface] overlaps (yLo, yHi). nullopt if none.
    std::optional<float> highestSurface(float x0, float x1, float z0, float z1, float yLo, float yHi) const;

    // True if everything in `box` that rises more than `stepHeight` above `feetY` is a sloped
    // block (ramp / corner) at the feet's level whose face toward the mover has a low edge
    // (<= 0.5 m), i.e. the character is walking onto a slope from its side rather than into a
    // wall. `entryFace` is the face of those cells the mover enters through.
    bool slopeEntryWalkable(const Aabb& box, float feetY, float stepHeight, Face entryFace) const;

    // The water surface (world y) in the column at (x, z): the top of the highest water cell from
    // yHi down to yLo. nullopt if there's no water in that span (or no block registry).
    std::optional<float> waterSurface(float x, float z, float yLo, float yHi) const;

    // Surface height under a single point, searching down from yTop by at most `maxDrop` metres.
    std::optional<float> groundHeightAt(float x, float z, float yTop, float maxDrop) const;

    // First voxel hit along the ray (any rendered block, solid or not). dir need not be normalised.
    // solidOnly (line of sight, projectiles): only blocks with collision count, so plants and
    // other walk-through blocks don't stop it.
    std::optional<RayHit> raycast(const glm::vec3& origin, const glm::vec3& dir, float maxDistance, bool solidOnly = false) const;

private:
    const VoxelSampler& m_sampler;
    const BlockRegistry* m_blocks;
};

} // namespace bq
