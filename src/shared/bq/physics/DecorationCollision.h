#pragma once
// Runtime collision volumes for stamp decorations (Box/OBB, Sphere, Cylinder, Capsule).
// Multiple DecorationColliders on one StampDecoration form a compound collision volume.
#include "bq/schema/Stamp.h"
#include "bq/world/WorldCoords.h"

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include <functional>
#include <optional>
#include <unordered_map>
#include <vector>

namespace bq
{

struct PlacedStamp;

struct ColliderAabb
{
    glm::vec3 min{0.0f};
    glm::vec3 max{0.0f};
};

struct ColliderRayHit
{
    float distance = 0.0f;
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
};

// World-space precomputed collision primitive ready for fast narrow-phase queries.
struct WorldCollider
{
    CollisionShapeType type = CollisionShapeType::Box;
    glm::vec3 center{0.0f};
    glm::vec3 axisX{1.0f, 0.0f, 0.0f};
    glm::vec3 axisY{0.0f, 1.0f, 0.0f};
    glm::vec3 axisZ{0.0f, 0.0f, 1.0f};
    glm::vec3 halfExtents{0.5f}; // Box half-extents in world metres
    float radius = 0.5f;         // Sphere / Cylinder / Capsule radius in world metres
    float halfHeight = 0.5f;     // Cylinder / Capsule half-height in world metres
    ColliderAabb bounds{};       // Tight world-space AABB for broadphase rejection

    bool overlapsAabb(const glm::vec3& boxMin, const glm::vec3& boxMax) const;
    std::optional<float> highestSurfaceInRect(float x0, float x1, float z0, float z1, float yLo, float yHi) const;
    std::optional<float> surfaceHeightAt(float x, float z, float yTop, float maxDrop) const;
    std::optional<ColliderRayHit> raycast(const glm::vec3& origin, const glm::vec3& unitDir, float maxDistance) const;
};

// Transforms a decoration-local collider into world space using its decoration's world matrix.
WorldCollider buildWorldCollider(const glm::mat4& decWorldMatrix, const DecorationCollider& c);

// Appends all world-space colliders from a placed stamp's decorations.
void collectStampColliders(const PlacedStamp& stamp, std::vector<WorldCollider>& out);

// Abstract source of non-voxel collision volumes queried by VoxelCollision.
class ExtraColliderSource
{
public:
    virtual ~ExtraColliderSource() = default;
    // Calls `fn` for each collider that may overlap [boxMin, boxMax]. Returning false from `fn` stops early.
    virtual void forEachInAabb(const glm::vec3& boxMin, const glm::vec3& boxMax,
        const std::function<bool(const WorldCollider&)>& fn) const = 0;
};

// Simple flat list of colliders (useful for tests and small scenes).
class ColliderList final : public ExtraColliderSource
{
public:
    std::vector<WorldCollider> colliders;

    void forEachInAabb(const glm::vec3& boxMin, const glm::vec3& boxMax,
        const std::function<bool(const WorldCollider&)>& fn) const override;
};

// Spatial index of decoration colliders keyed by world column (32x32 XZ).
// Empty columns are not stored, so querying areas without decoration colliders is a fast map lookup.
class ColumnColliderIndex final : public ExtraColliderSource
{
public:
    void setColumn(ColumnCoord c, std::vector<WorldCollider> colliders);
    void eraseColumn(ColumnCoord c);
    void clear();
    bool empty() const { return m_columns.empty(); }

    void forEachInAabb(const glm::vec3& boxMin, const glm::vec3& boxMax,
        const std::function<bool(const WorldCollider&)>& fn) const override;

private:
    std::unordered_map<ColumnCoord, std::vector<WorldCollider>, ColumnCoordHash> m_columns;
};

// Builds the list of decoration colliders overlapping a world column from a set of placed stamps.
std::vector<WorldCollider> buildColumnColliders(ColumnCoord c, const std::vector<PlacedStamp>& stamps);

} // namespace bq
