#pragma once
// Area-of-interest replication (server side). See docs/NETCODE.md.
//
// Per client:
//   - interest: entities within `aoiRadius` enter (reliable EntitySpawn), and leave
//     (EntityDespawn) only beyond aoiRadius + hysteresis, so they don't flicker at the edge;
//   - snapshots: one unreliable packet per tick with the client's own authoritative state plus as
//     many entity updates as fit in `budgetBytes`, chosen by a per-(client, entity) priority
//     accumulator that grows faster for nearby entities. Entities that haven't changed since they
//     were last sent are skipped except for a periodic refresh.
// Cost per client is bounded by the budget, not by how many players crowd around.
#include "bq/net/GameMessages.h"
#include "bq/world/WorldCoords.h"

#include <glm/vec3.hpp>

#include <string>
#include <unordered_map>
#include <vector>

namespace bq::sim
{

struct ReplicationConfig
{
    float aoiRadius = 128.0f;
    float hysteresis = 16.0f;
    size_t budgetBytes = 1100;     // per client per tick, entity updates only
    double refreshSeconds = 1.0;   // unchanged entities are re-sent this often
    float cellSize = 32.0f;
    float hiddenRadius = 8.0f;     // Stage 14: hidden players are sent to others only this close (or to their party)
};

struct ReplicatedEntity
{
    net::NetId id = 0;
    glm::vec3 position{0.0f};
    float yaw = 0.0f;
    u8 flags = 0;
    std::string name;
    u32 color = 0xFFFFFFFF;
    const net::Packet* appearance = nullptr; // encoded EntityAppearance, sent after the spawn (Stage 3)
    // Stage 4.
    net::EntityKind kind = net::EntityKind::Player;
    u32 archetype = 0;
    u8 level = 1;
    u8 health = 255;
    u8 state = 0;
    u32 appearanceSeed = 0;
    // Stage 14: a hidden player (docs/CLASSES_AND_ABILITIES.md#hidden) and their party (0 = none).
    bool hidden = false;
    u32 party = 0;
};

// Uniform grid over x/z, rebuilt every tick (cheap for hundreds of entities).
class SpatialGrid
{
public:
    explicit SpatialGrid(float cellSize = 32.0f) : m_cell(cellSize) {}
    void clear() { m_cells.clear(); }
    void insert(net::NetId id, const glm::vec3& p);
    // Calls `fn(id)` for entities in cells overlapping the circle (caller does the exact test).
    template <class Fn>
    void query(const glm::vec3& centre, float radius, Fn&& fn) const
    {
        const i32 x0 = cellOf(centre.x - radius), x1 = cellOf(centre.x + radius);
        const i32 z0 = cellOf(centre.z - radius), z1 = cellOf(centre.z + radius);
        for (i32 z = z0; z <= z1; ++z)
            for (i32 x = x0; x <= x1; ++x)
                if (auto it = m_cells.find(key(x, z)); it != m_cells.end())
                    for (net::NetId id : it->second) fn(id);
    }

private:
    i32 cellOf(float v) const { return floorToInt(v / m_cell); }
    static u64 key(i32 x, i32 z) { return (static_cast<u64>(static_cast<u32>(x)) << 32) | static_cast<u32>(z); }
    float m_cell;
    std::unordered_map<u64, std::vector<net::NetId>> m_cells;
};

struct ClientViewStats
{
    u32 known = 0;          // entities currently spawned on the client
    u32 sentLastTick = 0;   // entity updates in the last snapshot
    u32 skippedBudget = 0;  // changed entities that didn't fit in the last snapshot
    double oldestUpdate = 0.0; // seconds since the stalest known entity was last sent
};

struct ReplicationOutput
{
    std::vector<net::Packet> reliable; // spawns / despawns, in order
    net::Packet snapshot;
    std::vector<net::NetId> spawned;   // entities spawned this update (their statuses follow)
};

class ClientView
{
public:
    ClientView(u32 clientId, net::NetId self) : m_clientId(clientId), m_self(self) {}

    // Builds this tick's messages for the client. `self` is the client's own entity state.
    ReplicationOutput update(const std::unordered_map<net::NetId, ReplicatedEntity>& entities, const SpatialGrid& grid,
        const net::Snapshot& selfHeader, double now, const ReplicationConfig& cfg);
    // Entity removed from the world: the next update despawns it if it was known.
    void forget(net::NetId id) { m_forgotten.push_back(id); }
    // Stage 14: the viewer's party, who see its hidden members at any distance (0 = none).
    void setParty(u32 party) { m_party = party; }

    u32 clientId() const { return m_clientId; }
    net::NetId self() const { return m_self; }
    const ClientViewStats& stats() const { return m_stats; }
    bool knows(net::NetId id) const { return m_known.contains(id); }

private:
    struct Known
    {
        float priority = 0.0f;
        glm::vec3 sentPos{0.0f};
        float sentYaw = 0.0f;
        u8 sentFlags = 0;
        u8 sentHealth = 255, sentState = 0;
        double sentAt = -1e9;
    };
    u32 m_clientId;
    net::NetId m_self;
    u32 m_party = 0;
    std::unordered_map<net::NetId, Known> m_known;
    std::vector<net::NetId> m_forgotten;
    ClientViewStats m_stats;
};

} // namespace bq::sim
