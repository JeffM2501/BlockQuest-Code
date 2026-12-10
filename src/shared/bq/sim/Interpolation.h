#pragma once
// Remote entity interpolation (docs/NETCODE.md).
//
// Snapshots carry the server tick; the client estimates the server clock and renders remote
// entities `delay` seconds in the past (default 100 ms = two ticks), interpolating between the
// two samples around that time. Past the newest sample it extrapolates for at most
// `maxExtrapolation`, then holds. Entities that stood still aren't re-sent every tick, so when an
// update arrives after a gap the previous sample is repeated just before it: movement starts
// when it actually started, not smeared across the gap.
#include "bq/net/GameMessages.h"

#include <glm/vec3.hpp>

#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

namespace bq::sim
{

struct RemoteSample
{
    double time = 0.0; // server time (seconds)
    glm::vec3 position{0.0f};
    float yaw = 0.0f;
    u8 flags = 0;
};

struct RemoteEntity
{
    net::NetId id = 0;
    net::EntityKind kind = net::EntityKind::Player;
    u32 archetype = 0; // creatures: CreatureDef id hash
    u8 level = 1;
    u8 health = 255;   // latest (not interpolated): fraction of max health
    u8 state = 0;      // latest EntityState bits
    u32 appearanceSeed = 0; // v14: deterministic mob/NPC layered appearance seed
    std::string name;
    u32 color = 0xFFFFFFFF;
    std::deque<RemoteSample> samples;
    RemoteSample current; // last evaluated
};

class EntityInterpolator
{
public:
    double delay = 0.1;
    double maxExtrapolation = 0.1;

    void setTickRate(u32 hz) { m_tickSeconds = 1.0 / static_cast<double>(hz ? hz : 20); }
    void spawn(const net::EntitySpawn& s, double localNow);
    void despawn(net::NetId id) { m_entities.erase(id); }
    void clear()
    {
        m_entities.clear();
        m_clockValid = false;
    }
    void applySnapshot(const net::Snapshot& s, double localNow);
    // Evaluate every entity at the render time for `localNow`.
    void update(double localNow);

    const std::unordered_map<net::NetId, RemoteEntity>& entities() const { return m_entities; }
    double serverTimeEstimate(double localNow) const { return localNow - m_offset; }
    double renderTime(double localNow) const { return serverTimeEstimate(localNow) - delay; }
    u64 snapshotsReceived() const { return m_snapshots; }
    u64 updatesReceived() const { return m_updates; }

private:
    std::unordered_map<net::NetId, RemoteEntity> m_entities;
    double m_tickSeconds = 0.05;
    double m_offset = 0.0; // localTime - serverTime
    bool m_clockValid = false;
    u64 m_snapshots = 0, m_updates = 0;
};

// Sample an entity at a server time (exposed for tests).
RemoteSample sampleAt(const std::deque<RemoteSample>& samples, double t, double maxExtrapolation);

} // namespace bq::sim
