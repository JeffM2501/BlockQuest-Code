#include "bq/physics/VoxelCollision.h"

#include "bq/physics/DecorationCollision.h"
#include "bq/world/Water.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace bq
{

namespace
{
constexpr float kEps = 1e-3f;
} // namespace

ShapeGeom VoxelCollision::geomAt(i32 x, i32 y, i32 z) const
{
    const Voxel v = m_sampler.voxelAt(x, y, z);
    if (v.isEmpty()) return ShapeGeom{};
    return m_blocks ? m_blocks->collisionGeom(v) : shapeGeom(v);
}

bool VoxelCollision::overlapsSolid(const Aabb& box) const
{
    const i32 x0 = floorToInt(box.min.x + kEps), x1 = floorToInt(box.max.x - kEps);
    const i32 y0 = floorToInt(box.min.y + kEps), y1 = floorToInt(box.max.y - kEps);
    const i32 z0 = floorToInt(box.min.z + kEps), z1 = floorToInt(box.max.z - kEps);
    for (i32 y = y0; y <= y1; ++y)
        for (i32 z = z0; z <= z1; ++z)
            for (i32 x = x0; x <= x1; ++x)
            {
                const ShapeGeom g = geomAt(x, y, z);
                if (g.empty) continue;
                const float top = static_cast<float>(y) +
                    maxSurfaceHeightInRect(g, box.min.x - static_cast<float>(x), box.max.x - static_cast<float>(x),
                        box.min.z - static_cast<float>(z), box.max.z - static_cast<float>(z));
                const float bottom = static_cast<float>(y);
                if (top > box.min.y + kEps && bottom < box.max.y - kEps) return true;
            }
    if (m_extra)
    {
        bool hit = false;
        m_extra->forEachInAabb(box.min, box.max, [&](const WorldCollider& col)
        {
            if (col.overlapsAabb(box.min, box.max))
            {
                hit = true;
                return false;
            }
            return true;
        });
        if (hit) return true;
    }
    return false;
}

std::optional<float> VoxelCollision::highestSurface(float x0f, float x1f, float z0f, float z1f, float yLo,
    float yHi) const
{
    const i32 x0 = floorToInt(x0f + kEps), x1 = floorToInt(x1f - kEps);
    const i32 z0 = floorToInt(z0f + kEps), z1 = floorToInt(z1f - kEps);
    const i32 y0 = floorToInt(yLo), y1 = floorToInt(yHi - kEps);
    std::optional<float> best;
    for (i32 y = y0; y <= y1; ++y)
        for (i32 z = z0; z <= z1; ++z)
            for (i32 x = x0; x <= x1; ++x)
            {
                const ShapeGeom g = geomAt(x, y, z);
                if (g.empty) continue;
                const float top = static_cast<float>(y) +
                    maxSurfaceHeightInRect(g, x0f - static_cast<float>(x), x1f - static_cast<float>(x),
                        z0f - static_cast<float>(z), z1f - static_cast<float>(z));
                if (top > yLo + kEps && static_cast<float>(y) < yHi - kEps) best = std::max(best.value_or(top), top);
            }
    if (m_extra)
    {
        m_extra->forEachInAabb({x0f, yLo, z0f}, {x1f, yHi, z1f}, [&](const WorldCollider& col)
        {
            if (auto top = col.highestSurfaceInRect(x0f, x1f, z0f, z1f, yLo, yHi))
                best = std::max(best.value_or(*top), *top);
            return true;
        });
    }
    return best;
}

bool VoxelCollision::slopeEntryWalkable(const Aabb& box, float feetY, float stepHeight, Face entryFace) const
{
    const i32 x0 = floorToInt(box.min.x + kEps), x1 = floorToInt(box.max.x - kEps);
    const i32 z0 = floorToInt(box.min.z + kEps), z1 = floorToInt(box.max.z - kEps);
    const i32 y0 = floorToInt(feetY + kEps), y1 = floorToInt(box.max.y - kEps);
    bool anySlope = false;
    for (i32 y = y0; y <= y1; ++y)
        for (i32 z = z0; z <= z1; ++z)
            for (i32 x = x0; x <= x1; ++x)
            {
                const ShapeGeom g = geomAt(x, y, z);
                if (g.empty) continue;
                const float top = static_cast<float>(y) +
                    maxSurfaceHeightInRect(g, box.min.x - static_cast<float>(x), box.max.x - static_cast<float>(x),
                        box.min.z - static_cast<float>(z), box.max.z - static_cast<float>(z));
                if (top <= feetY + stepHeight + kEps) continue; // low enough to step anyway
                if (g.flatTop()) return false;                   // full block / partial: a real wall
                if (static_cast<float>(y) > feetY + 0.05f) return false; // slope sitting higher up
                const EdgeProfile p = sideProfile(g, entryFace);
                if (std::min(p.a, p.b) > 2) return false;        // its face toward us is a wall
                anySlope = true;
            }
    if (anySlope && m_extra)
    {
        bool blockedByCollider = false;
        m_extra->forEachInAabb(box.min, box.max, [&](const WorldCollider& col)
        {
            if (auto top = col.highestSurfaceInRect(box.min.x, box.max.x, box.min.z, box.max.z, feetY, box.max.y))
                if (*top > feetY + stepHeight + kEps)
                {
                    blockedByCollider = true;
                    return false;
                }
            return true;
        });
        if (blockedByCollider) return false;
    }
    return anySlope;
}

std::optional<float> VoxelCollision::waterSurface(float x, float z, float yLo, float yHi) const
{
    if (!m_blocks) return std::nullopt;
    const i32 cx = floorToInt(x), cz = floorToInt(z);
    for (i32 y = floorToInt(yHi); y >= floorToInt(yLo); --y)
    {
        const Voxel v = m_sampler.voxelAt(cx, y, cz);
        if (!m_blocks->liquid(v)) continue;
        return static_cast<float>(y) +
            water::surfaceMetres(v, m_blocks->liquid(m_sampler.voxelAt(cx, y + 1, cz)), x - static_cast<float>(cx), z - static_cast<float>(cz));
    }
    return std::nullopt;
}

bool VoxelCollision::climbableWall(const Aabb& body, u8 dir, bool anySolid) const
{
    if (!m_blocks || dir > 3) return false;
    // The slab just outside the body's `dir` face.
    Aabb slab = body;
    const int axis = dir < 2 ? 0 : 2;
    if (dir % 2 == 0)
    {
        slab.min[axis] = body.max[axis];
        slab.max[axis] = body.max[axis] + kClimbReach;
    }
    else
    {
        slab.max[axis] = body.min[axis];
        slab.min[axis] = body.min[axis] - kClimbReach;
    }
    slab.min.y = body.min.y + 0.3f;
    slab.max.y = body.max.y - 0.1f;
    const i32 x0 = floorToInt(slab.min.x + kEps), x1 = floorToInt(slab.max.x - kEps);
    const i32 y0 = floorToInt(slab.min.y + kEps), y1 = floorToInt(slab.max.y - kEps);
    const i32 z0 = floorToInt(slab.min.z + kEps), z1 = floorToInt(slab.max.z - kEps);
    for (i32 y = y0; y <= y1; ++y)
        for (i32 z = z0; z <= z1; ++z)
            for (i32 x = x0; x <= x1; ++x)
            {
                const Voxel v = m_sampler.voxelAt(x, y, z);
                if (v.isEmpty() || (!anySolid && !m_blocks->climbable(v.material()))) continue;
                const ShapeGeom g = m_blocks->collisionGeom(v);
                if (g.empty) continue;
                const float top = static_cast<float>(y) +
                    maxSurfaceHeightInRect(g, slab.min.x - static_cast<float>(x), slab.max.x - static_cast<float>(x),
                        slab.min.z - static_cast<float>(z), slab.max.z - static_cast<float>(z));
                if (top > slab.min.y + kEps && static_cast<float>(y) < slab.max.y - kEps) return true;
            }
    if (anySolid && m_extra)
    {
        bool hit = false;
        m_extra->forEachInAabb(slab.min, slab.max, [&](const WorldCollider& col)
        {
            if (col.overlapsAabb(slab.min, slab.max))
            {
                hit = true;
                return false;
            }
            return true;
        });
        if (hit) return true;
    }
    return false;
}

std::optional<u8> VoxelCollision::climbDirection(const Aabb& body, const glm::vec3& facing, bool anySolid) const
{
    std::optional<u8> best;
    float bestDot = 0.5f; // cos 60 degrees
    for (u8 d = 0; d < 4; ++d)
    {
        const glm::vec3 n = climbDirVector(d);
        const float dot = n.x * facing.x + n.z * facing.z;
        if (dot >= bestDot - kEps && climbableWall(body, d, anySolid))
        {
            best = d;
            bestDot = dot;
        }
    }
    return best;
}

std::optional<float> VoxelCollision::groundHeightAt(float x, float z, float yTop, float maxDrop) const
{
    std::optional<float> best;
    const i32 cx = floorToInt(x), cz = floorToInt(z);
    for (i32 y = floorToInt(yTop); static_cast<float>(y) >= yTop - maxDrop - 1.0f; --y)
    {
        const ShapeGeom g = geomAt(cx, y, cz);
        if (g.empty) continue;
        const float top = static_cast<float>(y) + surfaceHeight(g, x - static_cast<float>(cx), z - static_cast<float>(cz));
        if (top <= yTop + kEps && top >= yTop - maxDrop)
        {
            best = top;
            break;
        }
        if (top < yTop - maxDrop) break;
    }
    if (m_extra)
    {
        m_extra->forEachInAabb({x - kEps, yTop - maxDrop - kEps, z - kEps}, {x + kEps, yTop + kEps, z + kEps},
            [&](const WorldCollider& col)
        {
            if (auto top = col.surfaceHeightAt(x, z, yTop, maxDrop))
                best = std::max(best.value_or(*top), *top);
            return true;
        });
    }
    return best;
}

std::optional<RayHit> VoxelCollision::raycast(const glm::vec3& origin, const glm::vec3& dirIn, float maxDistance, bool solidOnly) const
{
    const float len = glm::length(dirIn);
    if (len < 1e-6f) return std::nullopt;
    const glm::vec3 dir = dirIn / len;

    glm::ivec3 cell{floorToInt(origin.x), floorToInt(origin.y), floorToInt(origin.z)};
    const glm::ivec3 step{dir.x > 0 ? 1 : -1, dir.y > 0 ? 1 : -1, dir.z > 0 ? 1 : -1};
    constexpr float inf = std::numeric_limits<float>::infinity();
    glm::vec3 tDelta, tMax;
    for (int a = 0; a < 3; ++a)
    {
        if (std::abs(dir[a]) < 1e-9f)
        {
            tDelta[a] = inf;
            tMax[a] = inf;
        }
        else
        {
            tDelta[a] = std::abs(1.0f / dir[a]);
            const float boundary = static_cast<float>(cell[a]) + (step[a] > 0 ? 1.0f : 0.0f);
            tMax[a] = (boundary - origin[a]) / dir[a];
        }
    }

    std::optional<RayHit> voxelHit;
    glm::ivec3 enteredNormal{0};
    float tEnter = 0.0f;
    while (tEnter <= maxDistance)
    {
        const Voxel v = m_sampler.voxelAt(cell.x, cell.y, cell.z);
        // Decoration (replaceable foliage) and water don't stop the ray: you aim through grass.
        const ShapeGeom solid = solidOnly && !v.isEmpty() ? (m_blocks ? m_blocks->collisionGeom(v) : shapeGeom(v)) : ShapeGeom{};
        const bool rendered = solidOnly ? !solid.empty : !v.isEmpty() && (!m_blocks || (m_blocks->render(v.material()) != BlockRender::None && !m_blocks->def(v.material()).replaceable && !m_blocks->liquid(v.material())));
        if (rendered)
        {
            const ShapeGeom g = solidOnly ? solid : (m_blocks && m_blocks->render(v.material()) != BlockRender::Cube) ? shapeGeom(Voxel::make(v.material())) :
                                                                                                                        shapeGeom(v);
            const float tExit = std::min({tMax.x, tMax.y, tMax.z, maxDistance});
            if (g.isFullCube())
            {
                voxelHit = RayHit{cell, enteredNormal, tEnter, v};
                break;
            }
            // Non-cube shapes: march through the cell and test against the surface.
            constexpr int kSamples = 16;
            for (int i = 0; i <= kSamples; ++i)
            {
                const float t = tEnter + (tExit - tEnter) * (static_cast<float>(i) / kSamples);
                const glm::vec3 p = origin + dir * t - glm::vec3(cell);
                if (p.y <= surfaceHeight(g, p.x, p.z) + 1e-4f)
                {
                    const glm::ivec3 n = i == 0 ? enteredNormal : glm::ivec3{0, 1, 0};
                    voxelHit = RayHit{cell, n, t, v};
                    break;
                }
            }
            if (voxelHit) break;
        }
        // Advance to the next cell.
        int axis = 0;
        if (tMax.y < tMax[axis]) axis = 1;
        if (tMax.z < tMax[axis]) axis = 2;
        tEnter = tMax[axis];
        cell[axis] += step[axis];
        tMax[axis] += tDelta[axis];
        enteredNormal = glm::ivec3{0};
        enteredNormal[axis] = -step[axis];
    }
    if (solidOnly && m_extra)
    {
        const float limit = voxelHit ? voxelHit->distance : maxDistance;
        const glm::vec3 end = origin + dir * limit;
        const glm::vec3 rMin = glm::min(origin, end);
        const glm::vec3 rMax = glm::max(origin, end);
        std::optional<RayHit> best = voxelHit;
        float bestT = limit;
        m_extra->forEachInAabb(rMin, rMax, [&](const WorldCollider& col)
        {
            if (auto h = col.raycast(origin, dir, bestT))
            {
                if (h->distance < bestT)
                {
                    bestT = h->distance;
                    const glm::vec3 hp = origin + dir * h->distance;
                    const glm::ivec3 hcell{floorToInt(hp.x), floorToInt(hp.y), floorToInt(hp.z)};
                    const glm::ivec3 hn{static_cast<i32>(std::lround(h->normal.x)),
                        static_cast<i32>(std::lround(h->normal.y)), static_cast<i32>(std::lround(h->normal.z))};
                    best = RayHit{hcell, hn, h->distance, Voxel::air()};
                }
            }
            return true;
        });
        return best;
    }
    return voxelHit;
}

} // namespace bq
