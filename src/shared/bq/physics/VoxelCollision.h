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

// Climbing directions (docs/CLIMBING.md): the wall is on this side of the body.
// 0 = +X, 1 = -X, 2 = +Z, 3 = -Z.
inline glm::vec3 climbDirVector(u8 dir)
{
    return dir == 0 ? glm::vec3(1, 0, 0) : dir == 1 ? glm::vec3(-1, 0, 0) :
        dir == 2                                    ? glm::vec3(0, 0, 1) :
                                                      glm::vec3(0, 0, -1);
}
// The yaw that faces a wall on the `dir` side (yawForward(climbDirYaw(d)) == climbDirVector(d)).
inline float climbDirYaw(u8 dir)
{
    return dir == 0 ? 1.5707963f : dir == 1 ? -1.5707963f :
        dir == 2                            ? 3.1415927f :
                                              0.0f;
}
// The climb direction 90 degrees to the right / left of `dir` when facing the wall.
inline u8 climbDirRight(u8 dir) { return dir == 0 ? 2 : dir == 1 ? 3 :
        dir == 2                                                 ? 1 :
                                                                   0; }
inline u8 climbDirLeft(u8 dir) { return dir == 0 ? 3 : dir == 1 ? 2 :
        dir == 2                                                ? 0 :
                                                                  1; }
inline constexpr float kClimbReach = 0.15f; // a wall this close to the body's side can be held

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
    // extra may be null: falls back to sampler.extraColliders() if present.
    VoxelCollision(const VoxelSampler& sampler, const BlockRegistry* blocks, const ExtraColliderSource* extra = nullptr)
        : m_sampler(sampler), m_blocks(blocks), m_extra(extra ? extra : sampler.extraColliders()) {}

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

    // True if a climbable solid block lies within kClimbReach of the body's `dir` side, between
    // knee height (0.3 m above the feet) and just under the head. `anySolid` counts every solid
    // block (auto-climbing a low wall needs no climbable flag).
    bool climbableWall(const Aabb& body, u8 dir, bool anySolid = false) const;
    // The side of the body with a climbable wall, among those within 60 degrees of `facing`
    // (horizontal, unit length); the one most in front wins. nullopt if none.
    std::optional<u8> climbDirection(const Aabb& body, const glm::vec3& facing, bool anySolid = false) const;

    // Surface height under a single point, searching down from yTop by at most `maxDrop` metres.
    std::optional<float> groundHeightAt(float x, float z, float yTop, float maxDrop) const;

    // First voxel hit along the ray (any rendered block, solid or not). dir need not be normalised.
    // solidOnly (line of sight, projectiles): only blocks with collision count, so plants and
    // other walk-through blocks don't stop it.
    std::optional<RayHit> raycast(const glm::vec3& origin, const glm::vec3& dir, float maxDistance, bool solidOnly = false) const;

private:
    const VoxelSampler& m_sampler;
    const BlockRegistry* m_blocks;
    const ExtraColliderSource* m_extra = nullptr;
};

} // namespace bq
