#include "bq/sim/BotClient.h"

#include "bq/schema/Chunk.h"
#include "bq/sim/PlayerSim.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace bq::sim {

BotClient::BotClient(BotConfig cfg) : m_cfg(std::move(cfg)), m_rng(m_cfg.seed) {}

bool BotClient::start() {
    net::ClientHello hello;
    hello.contentHash = m_cfg.contentHash;
    hello.playerName = m_cfg.name;
    hello.streamRadius = m_cfg.streamRadius;
    hello.hasDebugSpawn = true;
    hello.debugSpawnX = m_cfg.spawn.x;
    hello.debugSpawnZ = m_cfg.spawn.y;
    return m_conn.connect(m_cfg.host, m_cfg.port, hello);
}

void BotClient::stop() {
    m_finalWireSent = m_conn.wireBytesSent();
    m_finalWireReceived = m_conn.wireBytesReceived();
    m_finalDgSent = m_conn.datagramsSent();
    m_finalDgReceived = m_conn.datagramsReceived();
    if (m_conn.state() == net::ConnectionState::Connected) m_conn.disconnect(net::DisconnectReason::ClientQuit, 500);
}

BotStats BotClient::stats() const {
    BotStats s = m_stats;
    const bool live = m_conn.state() == net::ConnectionState::Connected;
    s.wireSent = live ? m_conn.wireBytesSent() : m_finalWireSent;
    s.wireReceived = live ? m_conn.wireBytesReceived() : m_finalWireReceived;
    s.datagramsSent = live ? m_conn.datagramsSent() : m_finalDgSent;
    s.datagramsReceived = live ? m_conn.datagramsReceived() : m_finalDgReceived;
    return s;
}

void BotClient::handle(const net::Packet& p) {
    auto type = net::peekType(p);
    if (!type) return;
    switch (*type) {
        case net::MessageType::Snapshot:
            if (auto s = net::decodeSnapshot(p)) {
                if (m_havePosition) m_stats.distanceWalked += glm::length(s->selfPosition - m_position);
                m_position = s->selfPosition;
                m_havePosition = true;
                ++m_stats.snapshots;
                m_stats.entityUpdates += s->entities.size();
            }
            break;
        case net::MessageType::EntitySpawn:
            if (auto s = net::decodeEntitySpawn(p)) {
                m_known.insert(s->id);
                ++m_stats.spawns;
                m_stats.maxKnown = std::max(m_stats.maxKnown, m_known.size());
            }
            break;
        case net::MessageType::EntityDespawn:
            if (auto s = net::decodeEntityDespawn(p)) {
                m_known.erase(s->id);
                ++m_stats.despawns;
            }
            break;
        case net::MessageType::ColumnInfo:
            if (auto c = net::decodeColumnInfo(p)) (c->hasHashes ? m_stats.hashInfos : m_stats.generateTokens)++;
            break;
        case net::MessageType::ChunkData:
            if (auto c = net::decodeChunkData(p)) {
                if (Chunk::deserialize(c->blob)) ++m_stats.chunkDatas;
                else ++m_stats.badChunks;
            }
            break;
        case net::MessageType::ColumnUnload:
            if (auto u = net::decodeColumnUnload(p)) m_stats.unloadedColumns += u->columns.size();
            break;
        case net::MessageType::ServerCorrection:
            if (auto c = net::decodeServerCorrection(p)) {
                m_position = c->position;
                ++m_stats.corrections;
            }
            break;
        default: break;
    }
}

void BotClient::pickWaypoint() {
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    const float a = unit(m_rng) * 6.2831853f;
    if (m_cfg.hub) {
        const float r = std::sqrt(unit(m_rng)) * m_cfg.hubRadius;
        m_waypoint = m_cfg.hubCentre + glm::vec2(std::cos(a), std::sin(a)) * r;
    } else {
        const float r = std::sqrt(unit(m_rng)) * m_cfg.spread;
        m_waypoint = glm::vec2(std::cos(a), std::sin(a)) * r;
    }
    m_sprint = unit(m_rng) < 0.3f;
}

void BotClient::think(double now) {
    const glm::vec2 here{m_position.x, m_position.z};
    if (glm::length(m_waypoint - here) < 3.0f || m_waypoint == glm::vec2(0.0f)) {
        pickWaypoint();
        std::uniform_real_distribution<double> pause(0.0, 1.0);
        if (pause(m_rng) < 0.2) m_pauseUntil = now + 1.0 + pause(m_rng) * 2.0;
    }
    // Stuck detection: little progress for 1.5 s while trying to move -> jump, then give up.
    if (now >= m_progressCheck) {
        const bool moving = now >= m_pauseUntil;
        if (moving && glm::length(glm::vec2(m_position.x - m_progressFrom.x, m_position.z - m_progressFrom.z)) < 0.75f) {
            m_jumpUntil = now + 0.25;
            if (++m_stuckCount >= 3) {
                pickWaypoint();
                m_stuckCount = 0;
            }
        } else {
            m_stuckCount = 0;
        }
        m_progressFrom = m_position;
        m_progressCheck = now + 1.5;
    }
    const glm::vec2 d = m_waypoint - here;
    if (glm::length(d) > 0.01f) m_yaw = std::atan2(d.x, -d.y); // yaw 0 = north (-Z)
}

net::InputCommand BotClient::makeCommand(double now) {
    net::InputCommand c;
    c.yaw = net::quantizeYaw16(m_yaw);
    if (now >= m_pauseUntil) {
        c.moveY = 127;
        if (m_sprint) c.buttons |= net::kButtonSprint;
    }
    if (now < m_jumpUntil) c.buttons |= net::kButtonJump;
    return c;
}

void BotClient::update(double now) {
    m_conn.service(0);
    for (const auto& p : m_conn.takeMessages()) handle(p);
    if (m_conn.state() != net::ConnectionState::Connected) return;
    if (m_entityId == 0 && m_conn.welcome()) {
        m_entityId = m_conn.welcome()->entityId;
        m_position = {m_conn.welcome()->spawnX, m_conn.welcome()->spawnY, m_conn.welcome()->spawnZ};
        m_connectedAt = now;
        m_inputClock = now;
    }
    m_stats.connectedSeconds = now - m_connectedAt;
    think(now);

    // 60 Hz commands (catch up at most a few if the harness hitched), batches at 30 Hz.
    int produced = 0;
    while (now - m_inputClock >= kInputStep && produced < 4) {
        m_inputClock += kInputStep;
        m_recent.push_back(makeCommand(now));
        if (m_recent.size() > 6) m_recent.erase(m_recent.begin());
        ++m_nextSeq;
        ++m_stats.commands;
        ++produced;
        if (++m_sinceSend >= 2) {
            net::InputBatch b;
            b.firstSeq = m_nextSeq - static_cast<u32>(m_recent.size());
            b.cmds = m_recent;
            m_conn.send(net::Channel::State, net::encode(b), false);
            ++m_stats.batches;
            m_sinceSend = 0;
        }
    }
    if (now - m_inputClock > 0.5) m_inputClock = now; // long stall: don't try to replay it
}

} // namespace bq::sim
