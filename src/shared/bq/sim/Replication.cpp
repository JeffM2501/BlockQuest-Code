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

} // namespace

ReplicationOutput ClientView::update(const std::unordered_map<net::NetId, ReplicatedEntity>& entities, const SpatialGrid& grid,
    const net::Snapshot& selfHeader, double now, const ReplicationConfig& cfg)
{
    ReplicationOutput out;
    const glm::vec3 centre = selfHeader.selfPosition;

    // ---- interest: despawn what left (or was removed), spawn what entered ----------------------
    for (net::NetId id : m_forgotten)
        if (m_known.erase(id)) out.reliable.push_back(net::encode(net::EntityDespawn{id}));
    m_forgotten.clear();

    const float leaveRadius = cfg.aoiRadius + cfg.hysteresis;
    // Stage 14: a hidden player is out of sight beyond hiddenRadius, except to their own party.
    auto unseen = [&](const ReplicatedEntity& e)
    { return e.hidden && !(m_party && e.party == m_party) && flatDistance(e.position, centre) > cfg.hiddenRadius; };
    for (auto it = m_known.begin(); it != m_known.end();)
    {
        auto e = entities.find(it->first);
        if (e == entities.end() || flatDistance(e->second.position, centre) > leaveRadius || unseen(e->second))
        {
            out.reliable.push_back(net::encode(net::EntityDespawn{it->first}));
            it = m_known.erase(it);
        }
        else
        {
            ++it;
        }
    }
    grid.query(centre, cfg.aoiRadius, [&](net::NetId id)
    {
        if (id == m_self || m_known.contains(id)) return;
        const auto& e = entities.at(id);
        if (flatDistance(e.position, centre) > cfg.aoiRadius || unseen(e)) return;
        out.spawned.push_back(id);
        out.reliable.push_back(net::encode(net::EntitySpawn{id, e.kind, e.name, e.color, e.position, e.yaw, e.archetype, e.level, e.health, e.state, e.appearanceSeed}));
        if (e.appearance && !e.appearance->empty()) out.reliable.push_back(*e.appearance); // gear, right after the spawn
        Known k;
        k.sentPos = e.position; // the spawn carries the current state
        k.sentYaw = e.yaw;
        k.sentFlags = e.flags;
        if ((e.state & net::kStateDead) && (e.flags & net::kEntityLootable)) k.sentFlags = 0; // EntitySpawn has no flags byte; send kEntityLootable on the next snapshot
        k.sentHealth = e.health;
        k.sentState = e.state;
        k.sentAt = now;
        m_known.emplace(id, k);
    });

    // ---- snapshot: own state + budgeted entity updates -----------------------------------------
    net::Snapshot head = selfHeader;
    head.entities.clear();
    out.snapshot = net::encode(head);

    struct Candidate { net::NetId id; float priority; };
    std::vector<Candidate> candidates;
    candidates.reserve(m_known.size());
    double oldest = 0.0;
    for (auto& [id, k] : m_known)
    {
        const auto& e = entities.at(id);
        const bool changed = glm::length(e.position - k.sentPos) > 1.0f / 64.0f || std::abs(std::remainder(e.yaw - k.sentYaw, 6.2831853f)) > 0.02f ||
            e.flags != k.sentFlags || e.health != k.sentHealth || e.state != k.sentState;
        const bool combat = e.health != k.sentHealth || e.state != k.sentState; // hits and telegraphs can't wait
        const bool refresh = now - k.sentAt >= cfg.refreshSeconds;
        oldest = std::max(oldest, now - k.sentAt);
        if (!changed && !refresh) continue;
        k.priority += 1.0f + 24.0f / std::max(flatDistance(e.position, centre), 4.0f);
        if (refresh) k.priority += 1000.0f; // overdue: must go out now
        if (combat) k.priority += 40.0f;
        candidates.push_back({id, k.priority});
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b)
    {
        return a.priority != b.priority ? a.priority > b.priority : a.id < b.id;
    });

    const size_t limit = out.snapshot.size() + cfg.budgetBytes;
    u32 sent = 0, skipped = 0;
    for (const auto& c : candidates)
    {
        if (out.snapshot.size() + net::kEntityUpdateBytes > limit)
        {
            ++skipped;
            continue;
        }
        const auto& e = entities.at(c.id);
        net::appendEntityUpdate(out.snapshot, {c.id, e.position, e.yaw, e.flags, e.health, e.state});
        Known& k = m_known.at(c.id);
        k.priority = 0.0f;
        k.sentPos = e.position;
        k.sentYaw = e.yaw;
        k.sentFlags = e.flags;
        if ((e.state & net::kStateDead) && (e.flags & net::kEntityLootable)) k.sentFlags = 0; // EntitySpawn has no flags byte; send kEntityLootable on the next snapshot
        k.sentHealth = e.health;
        k.sentState = e.state;
        k.sentAt = now;
        ++sent;
    }
    m_stats.known = static_cast<u32>(m_known.size());
    m_stats.sentLastTick = sent;
    m_stats.skippedBudget = skipped;
    m_stats.oldestUpdate = oldest;
    return out;
}

} // namespace bq::sim
