#include "bq/physics/DecorationCollision.h"

#include "bq/worldgen/StampPlacer.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace bq
{
namespace
{

constexpr float kEps = 1e-3f;

bool aabbOverlaps(const glm::vec3& aMin, const glm::vec3& aMax, const glm::vec3& bMin, const glm::vec3& bMax)
{
    return aMax.x > bMin.x + kEps && aMin.x < bMax.x - kEps &&
           aMax.y > bMin.y + kEps && aMin.y < bMax.y - kEps &&
           aMax.z > bMin.z + kEps && aMin.z < bMax.z - kEps;
}

bool obbOverlapsAabb(const glm::vec3& obbCenter, const glm::vec3& axisX, const glm::vec3& axisY, const glm::vec3& axisZ,
    const glm::vec3& obbHalf, const glm::vec3& boxMin, const glm::vec3& boxMax)
{
    const glm::vec3 boxCenter = (boxMin + boxMax) * 0.5f;
    const glm::vec3 boxHalf = (boxMax - boxMin) * 0.5f;
    const glm::vec3 t = obbCenter - boxCenter;
    const std::array<glm::vec3, 3> u = {axisX, axisY, axisZ};

    auto separatedOn = [&](const glm::vec3& axis) -> bool
    {
        const float len2 = glm::dot(axis, axis);
        if (len2 < 1e-10f) return false;
        const glm::vec3 n = axis / std::sqrt(len2);
        const float projT = std::abs(glm::dot(t, n));
        const float projBox = std::abs(n.x) * boxHalf.x + std::abs(n.y) * boxHalf.y + std::abs(n.z) * boxHalf.z;
        const float projObb = std::abs(glm::dot(axisX, n)) * obbHalf.x +
                              std::abs(glm::dot(axisY, n)) * obbHalf.y +
                              std::abs(glm::dot(axisZ, n)) * obbHalf.z;
        return projT >= projBox + projObb - kEps;
    };

    // 3 OBB local axes (the 3 world axes are already covered by tight AABB broadphase)
    for (int i = 0; i < 3; ++i)
        if (separatedOn(u[static_cast<size_t>(i)])) return false;

    // 9 cross-product axes (world axes x OBB axes)
    static constexpr std::array<glm::vec3, 3> kWorld = {
        glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f)};
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i)
            if (separatedOn(glm::cross(kWorld[static_cast<size_t>(j)], u[static_cast<size_t>(i)]))) return false;

    return true;
}

float distSqPointAabb(const glm::vec3& p, const glm::vec3& boxMin, const glm::vec3& boxMax)
{
    const glm::vec3 c = glm::clamp(p, boxMin, boxMax);
    const glm::vec3 d = p - c;
    return glm::dot(d, d);
}

// Minimum squared distance between segment [a, b] and AABB [boxMin, boxMax].
// Because distSqPointAabb(a + t*(b-a)) is convex on t in [0, 1], golden-section search finds the global minimum.
float distSqSegmentAabb(const glm::vec3& a, const glm::vec3& b, const glm::vec3& boxMin, const glm::vec3& boxMax)
{
    const glm::vec3 ab = b - a;
    if (glm::dot(ab, ab) < 1e-10f) return distSqPointAabb(a, boxMin, boxMax);

    float lo = 0.0f, hi = 1.0f;
    constexpr float kInvPhi = 0.61803398875f;
    constexpr float kInvPhi2 = 0.38196601125f;
    float x1 = lo + kInvPhi2 * (hi - lo);
    float x2 = lo + kInvPhi * (hi - lo);
    float f1 = distSqPointAabb(a + ab * x1, boxMin, boxMax);
    float f2 = distSqPointAabb(a + ab * x2, boxMin, boxMax);
    for (int i = 0; i < 20; ++i)
    {
        if (f1 < f2)
        {
            hi = x2;
            x2 = x1;
            f2 = f1;
            x1 = lo + kInvPhi2 * (hi - lo);
            f1 = distSqPointAabb(a + ab * x1, boxMin, boxMax);
        }
        else
        {
            lo = x1;
            x1 = x2;
            f1 = f2;
            x2 = lo + kInvPhi * (hi - lo);
            f2 = distSqPointAabb(a + ab * x2, boxMin, boxMax);
        }
    }
    const float mid = 0.5f * (lo + hi);
    return std::min({distSqPointAabb(a, boxMin, boxMax), distSqPointAabb(b, boxMin, boxMax),
        distSqPointAabb(a + ab * mid, boxMin, boxMax)});
}

std::optional<ColliderRayHit> raycastLocalSphere(const glm::vec3& ro, const glm::vec3& rd, const glm::vec3& sc,
    float r, float maxDist)
{
    const glm::vec3 oc = ro - sc;
    const float b = glm::dot(oc, rd);
    const float c = glm::dot(oc, oc) - r * r;
    if (c <= 0.0f) return ColliderRayHit{0.0f, -rd};
    if (b > 0.0f) return std::nullopt;
    const float disc = b * b - c;
    if (disc < 0.0f) return std::nullopt;
    const float t = -b - std::sqrt(disc);
    if (t < 0.0f || t > maxDist) return std::nullopt;
    const glm::vec3 hitP = ro + rd * t;
    const glm::vec3 n = hitP - sc;
    const float nLen = glm::length(n);
    return ColliderRayHit{t, nLen > 1e-6f ? n / nLen : glm::vec3(0.0f, 1.0f, 0.0f)};
}

} // namespace

WorldCollider buildWorldCollider(const glm::mat4& decWorldMatrix, const DecorationCollider& c)
{
    const glm::mat4 m = decWorldMatrix * colliderLocalMatrix(c);
    WorldCollider w;
    w.type = c.type;
    w.center = glm::vec3(m[3]);

    const float sx = glm::length(glm::vec3(m[0]));
    const float sy = glm::length(glm::vec3(m[1]));
    const float sz = glm::length(glm::vec3(m[2]));
    const float s = std::max(1e-4f, (sx + sy + sz) / 3.0f);

    w.axisX = sx > 1e-6f ? glm::vec3(m[0]) / sx : glm::vec3(1.0f, 0.0f, 0.0f);
    w.axisY = sy > 1e-6f ? glm::vec3(m[1]) / sy : glm::vec3(0.0f, 1.0f, 0.0f);
    w.axisZ = sz > 1e-6f ? glm::vec3(m[2]) / sz : glm::vec3(0.0f, 0.0f, 1.0f);

    w.halfExtents = glm::max(c.size * 0.5f * s, glm::vec3(1e-4f));
    w.radius = std::max(c.radius * s, 1e-4f);
    w.halfHeight = std::max(c.height * 0.5f * s, 1e-4f);

    if (w.type == CollisionShapeType::Box)
    {
        const glm::vec3 ext{
            std::abs(w.axisX.x) * w.halfExtents.x + std::abs(w.axisY.x) * w.halfExtents.y + std::abs(w.axisZ.x) * w.halfExtents.z,
            std::abs(w.axisX.y) * w.halfExtents.x + std::abs(w.axisY.y) * w.halfExtents.y + std::abs(w.axisZ.y) * w.halfExtents.z,
            std::abs(w.axisX.z) * w.halfExtents.x + std::abs(w.axisY.z) * w.halfExtents.y + std::abs(w.axisZ.z) * w.halfExtents.z};
        w.bounds = {w.center - ext, w.center + ext};
    }
    else if (w.type == CollisionShapeType::Sphere)
    {
        w.bounds = {w.center - glm::vec3(w.radius), w.center + glm::vec3(w.radius)};
    }
    else if (w.type == CollisionShapeType::Cylinder)
    {
        glm::vec3 ext;
        for (int a = 0; a < 3; ++a)
        {
            const float ay = std::abs(w.axisY[a]);
            ext[a] = w.halfHeight * ay + w.radius * std::sqrt(std::max(0.0f, 1.0f - ay * ay));
        }
        w.bounds = {w.center - ext, w.center + ext};
    }
    else // Capsule
    {
        const float halfSeg = std::max(0.0f, w.halfHeight - w.radius);
        const glm::vec3 p0 = w.center - w.axisY * halfSeg;
        const glm::vec3 p1 = w.center + w.axisY * halfSeg;
        w.bounds = {glm::min(p0, p1) - glm::vec3(w.radius), glm::max(p0, p1) + glm::vec3(w.radius)};
    }
    return w;
}

bool WorldCollider::overlapsAabb(const glm::vec3& boxMin, const glm::vec3& boxMax) const
{
    if (!aabbOverlaps(bounds.min, bounds.max, boxMin, boxMax)) return false;

    if (type == CollisionShapeType::Box)
    {
        return obbOverlapsAabb(center, axisX, axisY, axisZ, halfExtents, boxMin, boxMax);
    }
    if (type == CollisionShapeType::Sphere)
    {
        const float r = std::max(0.0f, radius - kEps);
        return distSqPointAabb(center, boxMin, boxMax) < r * r;
    }
    if (type == CollisionShapeType::Cylinder)
    {
        const float r = std::max(0.0f, radius - kEps);
        if (std::abs(axisY.y) > 0.9999f)
        {
            // Upright cylinder: Y overlap already guaranteed by broadphase; test 2D circle vs XZ rect.
            const float cx = std::clamp(center.x, boxMin.x, boxMax.x);
            const float cz = std::clamp(center.z, boxMin.z, boxMax.z);
            const float dx = center.x - cx, dz = center.z - cz;
            return dx * dx + dz * dz < r * r;
        }
        if (!obbOverlapsAabb(center, axisX, axisY, axisZ, {radius, halfHeight, radius}, boxMin, boxMax)) return false;
        const glm::vec3 a = center - axisY * halfHeight;
        const glm::vec3 b = center + axisY * halfHeight;
        return distSqSegmentAabb(a, b, boxMin, boxMax) < r * r;
    }
    // Capsule
    const float r = std::max(0.0f, radius - kEps);
    const float halfSeg = std::max(0.0f, halfHeight - radius);
    if (halfSeg <= 1e-5f) return distSqPointAabb(center, boxMin, boxMax) < r * r;
    if (std::abs(axisY.y) > 0.9999f)
    {
        const float segMinY = center.y - halfSeg;
        const float segMaxY = center.y + halfSeg;
        const float dy = segMaxY < boxMin.y ? (boxMin.y - segMaxY) : (segMinY > boxMax.y ? (segMinY - boxMax.y) : 0.0f);
        const float cx = std::clamp(center.x, boxMin.x, boxMax.x);
        const float cz = std::clamp(center.z, boxMin.z, boxMax.z);
        const float dx = center.x - cx, dz = center.z - cz;
        return dx * dx + dy * dy + dz * dz < r * r;
    }
    const glm::vec3 a = center - axisY * halfSeg;
    const glm::vec3 b = center + axisY * halfSeg;
    return distSqSegmentAabb(a, b, boxMin, boxMax) < r * r;
}

std::optional<ColliderRayHit> WorldCollider::raycast(const glm::vec3& origin, const glm::vec3& unitDir, float maxDistance) const
{
    const glm::vec3 dO = origin - center;
    const glm::vec3 ro{glm::dot(dO, axisX), glm::dot(dO, axisY), glm::dot(dO, axisZ)};
    const glm::vec3 rd{glm::dot(unitDir, axisX), glm::dot(unitDir, axisY), glm::dot(unitDir, axisZ)};

    auto toWorldNormal = [&](const glm::vec3& ln) -> glm::vec3
    {
        return axisX * ln.x + axisY * ln.y + axisZ * ln.z;
    };

    if (type == CollisionShapeType::Box)
    {
        float tMin = 0.0f, tMax = maxDistance;
        glm::vec3 hitN(0.0f);
        for (int a = 0; a < 3; ++a)
        {
            if (std::abs(rd[a]) < 1e-8f)
            {
                if (ro[a] < -halfExtents[a] || ro[a] > halfExtents[a]) return std::nullopt;
            }
            else
            {
                const float inv = 1.0f / rd[a];
                float t0 = (-halfExtents[a] - ro[a]) * inv;
                float t1 = (halfExtents[a] - ro[a]) * inv;
                float sign = -1.0f;
                if (t0 > t1)
                {
                    std::swap(t0, t1);
                    sign = 1.0f;
                }
                if (t0 > tMin)
                {
                    tMin = t0;
                    hitN = glm::vec3(0.0f);
                    hitN[a] = sign;
                }
                tMax = std::min(tMax, t1);
                if (tMin > tMax) return std::nullopt;
            }
        }
        return ColliderRayHit{tMin, glm::dot(hitN, hitN) > 0.5f ? toWorldNormal(hitN) : -unitDir};
    }

    if (type == CollisionShapeType::Sphere)
    {
        auto h = raycastLocalSphere(ro, rd, glm::vec3(0.0f), radius, maxDistance);
        if (h) h->normal = toWorldNormal(h->normal);
        return h;
    }

    if (type == CollisionShapeType::Cylinder)
    {
        // Check if ray origin starts inside the cylinder.
        if (std::abs(ro.y) <= halfHeight && ro.x * ro.x + ro.z * ro.z <= radius * radius)
            return ColliderRayHit{0.0f, -unitDir};

        float bestT = maxDistance + 1.0f;
        glm::vec3 bestN(0.0f, 1.0f, 0.0f);

        // Curved side wall: x^2 + z^2 = r^2, |y| <= halfHeight
        const float a = rd.x * rd.x + rd.z * rd.z;
        const float b = ro.x * rd.x + ro.z * rd.z;
        const float c = ro.x * ro.x + ro.z * ro.z - radius * radius;
        if (a > 1e-10f)
        {
            const float disc = b * b - a * c;
            if (disc >= 0.0f)
            {
                const float t = (-b - std::sqrt(disc)) / a;
                if (t >= 0.0f && t < bestT)
                {
                    const float y = ro.y + rd.y * t;
                    if (std::abs(y) <= halfHeight)
                    {
                        bestT = t;
                        const glm::vec3 hp = ro + rd * t;
                        bestN = glm::normalize(glm::vec3(hp.x, 0.0f, hp.z));
                    }
                }
            }
        }
        // Top and bottom flat caps
        if (std::abs(rd.y) > 1e-8f)
        {
            for (float sgn : {-1.0f, 1.0f})
            {
                const float t = (sgn * halfHeight - ro.y) / rd.y;
                if (t >= 0.0f && t < bestT)
                {
                    const float x = ro.x + rd.x * t, z = ro.z + rd.z * t;
                    if (x * x + z * z <= radius * radius)
                    {
                        bestT = t;
                        bestN = glm::vec3(0.0f, sgn, 0.0f);
                    }
                }
            }
        }
        if (bestT <= maxDistance) return ColliderRayHit{bestT, toWorldNormal(bestN)};
        return std::nullopt;
    }

    // Capsule: finite cylinder [-halfSeg, +halfSeg] + two end spheres
    const float halfSeg = std::max(0.0f, halfHeight - radius);
    if (halfSeg <= 1e-5f)
    {
        auto h = raycastLocalSphere(ro, rd, glm::vec3(0.0f), radius, maxDistance);
        if (h) h->normal = toWorldNormal(h->normal);
        return h;
    }
    float bestT = maxDistance + 1.0f;
    glm::vec3 bestN(0.0f, 1.0f, 0.0f);

    const float a = rd.x * rd.x + rd.z * rd.z;
    const float b = ro.x * rd.x + ro.z * rd.z;
    const float c = ro.x * ro.x + ro.z * ro.z - radius * radius;
    if (std::abs(ro.y) <= halfSeg && c <= 0.0f) return ColliderRayHit{0.0f, -unitDir};
    if (a > 1e-10f)
    {
        const float disc = b * b - a * c;
        if (disc >= 0.0f)
        {
            const float t = (-b - std::sqrt(disc)) / a;
            if (t >= 0.0f && t < bestT)
            {
                const float y = ro.y + rd.y * t;
                if (std::abs(y) <= halfSeg)
                {
                    bestT = t;
                    const glm::vec3 hp = ro + rd * t;
                    bestN = glm::normalize(glm::vec3(hp.x, 0.0f, hp.z));
                }
            }
        }
    }
    for (float sgn : {-1.0f, 1.0f})
    {
        if (auto h = raycastLocalSphere(ro, rd, {0.0f, sgn * halfSeg, 0.0f}, radius, std::min(maxDistance, bestT)))
        {
            if (h->distance < bestT)
            {
                bestT = h->distance;
                bestN = h->normal;
            }
        }
    }
    if (bestT <= maxDistance) return ColliderRayHit{bestT, toWorldNormal(bestN)};
    return std::nullopt;
}

std::optional<float> WorldCollider::surfaceHeightAt(float x, float z, float yTop, float maxDrop) const
{
    if (x < bounds.min.x - kEps || x > bounds.max.x + kEps || z < bounds.min.z - kEps || z > bounds.max.z + kEps)
        return std::nullopt;
    if (bounds.min.y > yTop + kEps || bounds.max.y < yTop - maxDrop - kEps) return std::nullopt;

    const float startY = bounds.max.y + 0.1f;
    const float dist = (bounds.max.y - bounds.min.y) + 0.2f;
    const auto hit = raycast({x, startY, z}, {0.0f, -1.0f, 0.0f}, dist);
    if (!hit) return std::nullopt;
    const float top = startY - hit->distance;
    if (top <= yTop + kEps && top >= yTop - maxDrop) return top;
    return std::nullopt;
}

std::optional<float> WorldCollider::highestSurfaceInRect(float x0, float x1, float z0, float z1, float yLo, float yHi) const
{
    if (!overlapsAabb({x0, yLo, z0}, {x1, yHi, z1})) return std::nullopt;

    if ((type == CollisionShapeType::Box || type == CollisionShapeType::Cylinder) && std::abs(axisY.y) > 0.9999f)
    {
        const float top = bounds.max.y;
        if (top > yLo + kEps && bounds.min.y < yHi - kEps) return top;
        return std::nullopt;
    }
    if (type == CollisionShapeType::Sphere)
    {
        const float cx = std::clamp(center.x, x0, x1);
        const float cz = std::clamp(center.z, z0, z1);
        const float dx = center.x - cx, dz = center.z - cz;
        const float rem = radius * radius - (dx * dx + dz * dz);
        if (rem <= 0.0f) return std::nullopt;
        const float top = center.y + std::sqrt(rem);
        if (top > yLo + kEps && bounds.min.y < yHi - kEps) return top;
        return std::nullopt;
    }
    if (type == CollisionShapeType::Capsule && std::abs(axisY.y) > 0.9999f)
    {
        const float halfSeg = std::max(0.0f, halfHeight - radius);
        const float cx = std::clamp(center.x, x0, x1);
        const float cz = std::clamp(center.z, z0, z1);
        const float dx = center.x - cx, dz = center.z - cz;
        const float rem = radius * radius - (dx * dx + dz * dz);
        if (rem <= 0.0f) return std::nullopt;
        const float top = center.y + halfSeg + std::sqrt(rem);
        if (top > yLo + kEps && bounds.min.y < yHi - kEps) return top;
        return std::nullopt;
    }

    // Tilted Box / Cylinder / Capsule: probe downward at corners, centre, and clamped collider centre.
    const float startY = bounds.max.y + 0.1f;
    const float dist = (bounds.max.y - bounds.min.y) + 0.2f;
    const float mx = 0.5f * (x0 + x1), mz = 0.5f * (z0 + z1);
    const float ccx = std::clamp(center.x, x0, x1), ccz = std::clamp(center.z, z0, z1);
    const glm::vec2 probes[] = {{x0, z0}, {x1, z0}, {x0, z1}, {x1, z1}, {mx, mz}, {ccx, ccz}};
    std::optional<float> best;
    for (const auto& p : probes)
    {
        if (auto hit = raycast({p.x, startY, p.y}, {0.0f, -1.0f, 0.0f}, dist))
        {
            const float top = startY - hit->distance;
            if (top > yLo + kEps) best = std::max(best.value_or(top), top);
        }
    }
    if (best) return best;
    if (bounds.max.y > yLo + kEps && bounds.min.y < yHi - kEps) return bounds.max.y;
    return std::nullopt;
}

void collectStampColliders(const PlacedStamp& stamp, std::vector<WorldCollider>& out)
{
    if (!stamp.stamp || stamp.stamp->meta.decorations.empty()) return;
    bool any = false;
    for (const auto& d : stamp.stamp->meta.decorations)
        if (!d.colliders.empty())
        {
            any = true;
            break;
        }
    if (!any) return;

    const glm::mat4 stampW = stamp.worldMatrix();
    const auto localMats = evaluateDecorations(stamp.stamp->meta.decorations);
    for (size_t i = 0; i < stamp.stamp->meta.decorations.size(); ++i)
    {
        const auto& d = stamp.stamp->meta.decorations[i];
        if (d.colliders.empty()) continue;
        const glm::mat4 decW = stampW * localMats[i];
        for (const auto& c : d.colliders) out.push_back(buildWorldCollider(decW, c));
    }
}

void ColliderList::forEachInAabb(const glm::vec3& boxMin, const glm::vec3& boxMax,
    const std::function<bool(const WorldCollider&)>& fn) const
{
    for (const auto& c : colliders)
    {
        if (!aabbOverlaps(c.bounds.min, c.bounds.max, boxMin, boxMax)) continue;
        if (!fn(c)) return;
    }
}

void ColumnColliderIndex::setColumn(ColumnCoord c, std::vector<WorldCollider> colliders)
{
    if (colliders.empty()) m_columns.erase(c);
    else m_columns[c] = std::move(colliders);
}

void ColumnColliderIndex::eraseColumn(ColumnCoord c) { m_columns.erase(c); }

void ColumnColliderIndex::clear() { m_columns.clear(); }

void ColumnColliderIndex::forEachInAabb(const glm::vec3& boxMin, const glm::vec3& boxMax,
    const std::function<bool(const WorldCollider&)>& fn) const
{
    if (m_columns.empty()) return;
    const i32 cx0 = floorDiv(floorToInt(boxMin.x), kChunkSize);
    const i32 cx1 = floorDiv(floorToInt(boxMax.x), kChunkSize);
    const i32 cz0 = floorDiv(floorToInt(boxMin.z), kChunkSize);
    const i32 cz1 = floorDiv(floorToInt(boxMax.z), kChunkSize);
    for (i32 cz = cz0; cz <= cz1; ++cz)
        for (i32 cx = cx0; cx <= cx1; ++cx)
        {
            const auto it = m_columns.find({cx, cz});
            if (it == m_columns.end()) continue;
            for (const auto& col : it->second)
            {
                if (!aabbOverlaps(col.bounds.min, col.bounds.max, boxMin, boxMax)) continue;
                if (!fn(col)) return;
            }
        }
}

std::vector<WorldCollider> buildColumnColliders(ColumnCoord c, const std::vector<PlacedStamp>& stamps)
{
    std::vector<WorldCollider> out;
    if (stamps.empty()) return out;
    const float minX = static_cast<float>(c.x * kChunkSize);
    const float minZ = static_cast<float>(c.z * kChunkSize);
    const float maxX = minX + static_cast<float>(kChunkSize);
    const float maxZ = minZ + static_cast<float>(kChunkSize);
    std::vector<WorldCollider> scratch;
    for (const auto& ps : stamps)
    {
        scratch.clear();
        collectStampColliders(ps, scratch);
        for (auto& col : scratch)
        {
            if (col.bounds.max.x >= minX && col.bounds.min.x <= maxX &&
                col.bounds.max.z >= minZ && col.bounds.min.z <= maxZ)
                out.push_back(std::move(col));
        }
    }
    return out;
}

} // namespace bq
