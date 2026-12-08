#include "bq/audio/MusicZones.h"

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace bq::audio
{
namespace
{

constexpr float kFar = 1e9f;

float rectDistance(float x, float z, float minX, float minZ, float maxX, float maxZ)
{
    const float dx = std::max({minX - x, 0.0f, x - maxX});
    const float dz = std::max({minZ - z, 0.0f, z - maxZ});
    if (dx > 0.0f || dz > 0.0f) return std::sqrt(dx * dx + dz * dz);
    return -std::min({x - minX, maxX - x, z - minZ, maxZ - z}); // inside: minus the depth
}

} // namespace

bool zoneRealmMatches(const MusicZoneDef& z, const ZoneContext& ctx)
{
    switch (z.realm)
    {
        case ZoneRealm::Any: return true;
        case ZoneRealm::Overworld: return !ctx.inDungeon;
        case ZoneRealm::Dungeon: return ctx.inDungeon && (z.dungeon.empty() || z.dungeon == ctx.dungeonId);
    }
    return false;
}

float zoneDistance(const MusicZoneDef& z, const ZoneContext& ctx)
{
    const glm::vec3& p = ctx.position;
    switch (z.shape)
    {
        case ZoneShape::Everywhere: return -1.0f;
        case ZoneShape::Sphere: return glm::length(p - z.center) - z.radius;
        case ZoneShape::Circle: return std::hypot(p.x - z.center.x, p.z - z.center.z) - z.radius;
        case ZoneShape::Box:
        {
            const glm::vec3 out = glm::max(glm::max(z.boxMin - p, p - z.boxMax), glm::vec3(0.0f));
            if (out.x > 0.0f || out.y > 0.0f || out.z > 0.0f) return glm::length(out);
            const glm::vec3 in = glm::min(p - z.boxMin, z.boxMax - p);
            return -std::min({in.x, in.y, in.z});
        }
        case ZoneShape::Stamp:
        {
            float best = kFar;
            for (const auto& s : ctx.stamps)
                if (s.stamp == z.stamp)
                    best = std::min(best, rectDistance(p.x, p.z, s.minX - z.padding, s.minZ - z.padding, s.maxX + z.padding, s.maxZ + z.padding));
            return best;
        }
    }
    return kFar;
}

void MusicZoneTracker::setZones(const std::vector<MusicZoneDef>* zones)
{
    m_zones = zones;
    m_inside.assign(zones ? zones->size() : 0, 0);
    m_current = -1;
}

int MusicZoneTracker::update(const ZoneContext& ctx)
{
    m_current = -1;
    if (!m_zones) return -1;
    m_inside.resize(m_zones->size(), 0);
    for (size_t i = 0; i < m_zones->size(); ++i)
    {
        const MusicZoneDef& z = (*m_zones)[i];
        if (!zoneRealmMatches(z, ctx))
        {
            m_inside[i] = 0;
            continue;
        }
        const float d = zoneDistance(z, ctx);
        if (m_inside[i] == 0 && d <= 0.0f) m_inside[i] = ++m_serial;
        else if (m_inside[i] != 0 && d > z.exitMargin) m_inside[i] = 0;
    }
    for (size_t i = 0; i < m_zones->size(); ++i)
    {
        if (!m_inside[i]) continue;
        if (m_current < 0) m_current = static_cast<int>(i);
        else
        {
            const MusicZoneDef& a = (*m_zones)[i];
            const MusicZoneDef& b = (*m_zones)[static_cast<size_t>(m_current)];
            if (a.priority > b.priority || (a.priority == b.priority && m_inside[i] > m_inside[static_cast<size_t>(m_current)]))
                m_current = static_cast<int>(i);
        }
    }
    return m_current;
}

} // namespace bq::audio
