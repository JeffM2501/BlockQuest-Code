#include "bq/sim/Replication.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace bq::sim
{

void SpatialGrid::insert(net::NetId id, const glm::vec3& p) { m_cells[key(cellOf(p.x), cellOf(p.z))].push_back(id); }

namespace
{

float flatDistance(const glm::vec3& a, const glm::vec3& b)
{
    const float dx = a.x - b.x, dz = a.z - b.z;
    return std::sqrt(dx * dx + dz * dz);
}

float flatDistance2(const glm::vec3& a, const glm::vec3& b)
{
    const float dx = a.x - b.x, dz = a.z - b.z;
    return dx * dx + dz * dz;
}

} // namespace

void ClientView::dropKnown(size_t i)
{
    m_has.reset(m_known[i].id);
    m_known[i] = m_known.back();
    m_known.pop_back();
}

ReplicationOutput ClientView::update(const EntityTable& entities, const SpatialGrid& grid,
    const net::Snapshot& selfHeader, double now, const ReplicationConfig& cfg)
{
    ReplicationOutput out;
    const glm::vec3 centre = selfHeader.selfPosition;

    // ---- interest: despawn what left (or was removed), spawn what entered ----------------------
    for (net::NetId id : m_forgotten)
        if (m_has.test(id))
        {
            const auto it = std::find_if(m_known.begin(), m_known.end(), [&](const Known& k)
            { return k.id == id; });
            dropKnown(static_cast<size_t>(it - m_known.begin()));
            out.reliable.push_back(net::encode(net::EntityDespawn{id}));
        }
    m_forgotten.clear();

    const float leaveRadius = cfg.aoiRadius + cfg.hysteresis;
    // Stage 14: a hidden player is out of sight beyond hiddenRadius, except to their own party.
    auto unseen = [&](const ReplicatedEntity& e)
    { return e.hidden && !(m_party && e.party == m_party) && flatDistance(e.position, centre) > cfg.hiddenRadius; };
    for (size_t i = 0; i < m_known.size();)
    {
        const ReplicatedEntity* e = entities.find(m_known[i].id);
        if (!e || flatDistance2(e->position, centre) > leaveRadius * leaveRadius || unseen(*e))
        {
            out.reliable.push_back(net::encode(net::EntityDespawn{m_known[i].id}));
            dropKnown(i);
        }
        else
        {
            ++i;
        }
    }
    grid.query(centre, cfg.aoiRadius, [&](net::NetId id)
    {
        if (id == m_self || m_has.test(id)) return;
        const ReplicatedEntity& e = *entities.find(id);
        if (flatDistance2(e.position, centre) > cfg.aoiRadius * cfg.aoiRadius || unseen(e)) return;
        out.spawned.push_back(id);
        out.reliable.push_back(net::encode(net::EntitySpawn{id, e.kind, std::string(e.name), e.color, e.position, e.yaw, e.archetype, e.level, e.health, e.state, e.appearanceSeed}));
        if (e.appearance && !e.appearance->empty()) out.reliable.push_back(*e.appearance); // gear, right after the spawn
        Known k;
        k.id = id;
        k.sentPos = e.position; // the spawn carries the current state
        k.sentYaw = e.yaw;
        k.sentFlags = e.flags;
        if ((e.state & net::kStateDead) && (e.flags & net::kEntityLootable)) k.sentFlags = 0; // EntitySpawn has no flags byte; send kEntityLootable on the next snapshot
        k.sentHealth = e.health;
        k.sentState = e.state;
        k.sentAt = now;
        m_known.push_back(k);
        m_has.set(id);
    });

    // ---- snapshot: own state + budgeted entity updates -----------------------------------------
    net::Snapshot head = selfHeader;
    head.entities.clear();
    out.snapshot = net::encode(head);

    m_candidates.clear();
    double oldest = 0.0;
    for (size_t i = 0; i < m_known.size(); ++i)
    {
        Known& k = m_known[i];
        const ReplicatedEntity& e = *entities.find(k.id);
        const glm::vec3 moved = e.position - k.sentPos;
        const bool changed = glm::dot(moved, moved) > 1.0f / 4096.0f ||
            (e.yaw != k.sentYaw && std::abs(std::remainder(e.yaw - k.sentYaw, 6.2831853f)) > 0.02f) ||
            e.flags != k.sentFlags || e.health != k.sentHealth || e.state != k.sentState;
        const bool combat = e.health != k.sentHealth || e.state != k.sentState; // hits and telegraphs can't wait
        const bool refresh = now - k.sentAt >= cfg.refreshSeconds;
        oldest = std::max(oldest, now - k.sentAt);
        if (!changed && !refresh) continue;
        k.priority += 1.0f + 24.0f / std::max(flatDistance(e.position, centre), 4.0f);
        if (refresh) k.priority += 1000.0f; // overdue: must go out now
        if (combat) k.priority += 40.0f;
        m_candidates.push_back({static_cast<u32>(i), k.priority, &e});
    }
    // The most urgent that fit go out; their order in the packet means nothing to the client.
    const size_t sent = std::min(m_candidates.size(), cfg.budgetBytes / net::kEntityUpdateBytes);
    if (sent < m_candidates.size())
        std::nth_element(m_candidates.begin(), m_candidates.begin() + static_cast<std::ptrdiff_t>(sent), m_candidates.end(), [](const Candidate& a, const Candidate& b)
        {
            return a.priority != b.priority ? a.priority > b.priority : a.entity->id < b.entity->id;
        });
    out.snapshot.reserve(out.snapshot.size() + sent * net::kEntityUpdateBytes);
    for (size_t i = 0; i < sent; ++i)
    {
        const ReplicatedEntity& e = *m_candidates[i].entity;
        net::appendEntityUpdate(out.snapshot, {e.id, e.position, e.yaw, e.flags, e.health, e.state});
        Known& k = m_known[m_candidates[i].known];
        k.priority = 0.0f;
        k.sentPos = e.position;
        k.sentYaw = e.yaw;
        k.sentFlags = e.flags;
        if ((e.state & net::kStateDead) && (e.flags & net::kEntityLootable)) k.sentFlags = 0; // EntitySpawn has no flags byte; send kEntityLootable on the next snapshot
        k.sentHealth = e.health;
        k.sentState = e.state;
        k.sentAt = now;
    }
    m_stats.known = static_cast<u32>(m_known.size());
    m_stats.sentLastTick = static_cast<u32>(sent);
    m_stats.skippedBudget = static_cast<u32>(m_candidates.size() - sent);
    m_stats.oldestUpdate = oldest;
    return out;
}

} // namespace bq::sim
