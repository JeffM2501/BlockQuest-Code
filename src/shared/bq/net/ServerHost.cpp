#include "bq/net/ServerHost.h"

#include "bq/core/Clock.h"
#include "bq/core/Log.h"

#include <enet/enet.h>

#include <vector>

namespace bq::net {
namespace {
// Extra ENet slots beyond maxPlayers so a full server can still answer "ServerFull"
// instead of silently dropping the connection attempt.
constexpr u32 kSpareSlots = 4;

void sendPacket(ENetPeer* peer, Channel ch, const Packet& p) {
    ENetPacket* packet = enet_packet_create(p.data(), p.size(), ENET_PACKET_FLAG_RELIABLE);
    enet_peer_send(peer, static_cast<enet_uint8>(ch), packet);
}
} // namespace

ServerHost::ServerHost() = default;

ServerHost::~ServerHost() { shutdown(); }

bool ServerHost::start(const ServerHostConfig& config) {
    if (!m_lib.ok()) return false;
    m_config = config;
    ENetAddress addr{};
    addr.host = ENET_HOST_ANY;
    if (config.bindLoopbackOnly) enet_address_set_host_ip(&addr, "127.0.0.1");
    addr.port = config.port;
    m_host = enet_host_create(&addr, config.maxPlayers + kSpareSlots, static_cast<size_t>(Channel::Count), 0, 0);
    if (!m_host) {
        BQ_LOG_ERROR("net", "failed to bind UDP port {}", config.port);
        return false;
    }
    BQ_LOG_INFO("net", "listening on UDP {}:{} (max {} players, protocol v{})",
                config.bindLoopbackOnly ? "127.0.0.1" : "*", config.port, config.maxPlayers, config.protocolVersion);
    return true;
}

size_t ServerHost::activeClientCount() const {
    size_t n = 0;
    for (const auto& [peer, c] : m_clients) n += c.active ? 1 : 0;
    return n;
}

void ServerHost::service(double nowSeconds, u64 serverTick, u32 timeoutMs) {
    if (!m_host) return;
    m_now = nowSeconds;
    ENetEvent ev;
    int rc = enet_host_service(m_host, &ev, timeoutMs);
    while (rc > 0) {
        switch (ev.type) {
            case ENET_EVENT_TYPE_CONNECT: {
                char ip[64] = "?";
                enet_address_get_host_ip(&ev.peer->address, ip, sizeof(ip));
                BQ_LOG_INFO("net", "peer connected from {}:{}", ip, ev.peer->address.port);
                m_clients[ev.peer] = ConnectedClient{.connectedAt = m_now};
                break;
            }
            case ENET_EVENT_TYPE_RECEIVE:
                handleReceive(ev.peer, {ev.packet->data, ev.packet->dataLength}, serverTick);
                enet_packet_destroy(ev.packet);
                break;
            case ENET_EVENT_TYPE_DISCONNECT: {
                // Timeouts arrive with data = 0; anything else is the client's stated reason.
                auto reason = ev.data == 0 ? DisconnectReason::Timeout : static_cast<DisconnectReason>(ev.data);
                dropClient(ev.peer, reason);
                break;
            }
            case ENET_EVENT_TYPE_NONE: break;
        }
        rc = enet_host_check_events(m_host, &ev);
    }

    // Kick peers that connected but never said hello.
    std::vector<ENetPeer*> stale;
    for (const auto& [peer, c] : m_clients)
        if (!c.active && !c.rejected && m_now - c.connectedAt > m_config.helloTimeoutSeconds) stale.push_back(peer);
    for (ENetPeer* peer : stale) reject(peer, DisconnectReason::Timeout, "handshake timeout");
}

void ServerHost::handleReceive(ENetPeer* peer, std::span<const u8> data, u64 serverTick) {
    auto it = m_clients.find(peer);
    if (it == m_clients.end()) return;
    ConnectedClient& client = it->second;

    if (client.rejected) return;
    if (!client.active) {
        auto hello = decodeClientHello(data);
        if (!hello) { reject(peer, DisconnectReason::BadMessage, "expected ClientHello"); return; }
        if (hello->protocolVersion != m_config.protocolVersion) {
            reject(peer, DisconnectReason::VersionMismatch,
                   std::format("server protocol v{}, client v{}", m_config.protocolVersion, hello->protocolVersion));
            return;
        }
        if (m_config.contentHash != 0 && hello->contentHash != m_config.contentHash) {
            reject(peer, DisconnectReason::ContentMismatch, "client assets differ from server assets");
            return;
        }
        if (activeClientCount() >= m_config.maxPlayers) {
            reject(peer, DisconnectReason::ServerFull, "server is full");
            return;
        }
        client.active = true;
        client.clientId = m_nextClientId++;
        client.name = hello->playerName.empty() ? std::format("player{}", client.clientId) : hello->playerName;

        ServerWelcome welcome;
        welcome.clientId = client.clientId;
        welcome.tickRate = m_config.tickRate;
        welcome.serverTick = serverTick;
        welcome.worldSeed = m_config.worldSeed;
        welcome.serverName = m_config.serverName;
        sendPacket(peer, Channel::Control, encode(welcome));
        BQ_LOG_INFO("net", "handshake ok: client {} '{}' ({} / {} players)", client.clientId, client.name,
                    activeClientCount(), m_config.maxPlayers);
        if (onClientJoined) onClientJoined(client);
        return;
    }
    // Stage 0 has no in-session messages yet; Stage 2 adds input/state here.
    BQ_LOG_DEBUG("net", "client {}: ignoring {} byte message", client.clientId, data.size());
}

void ServerHost::reject(ENetPeer* peer, DisconnectReason reason, std::string message) {
    BQ_LOG_WARN("net", "rejecting peer: {} ({})", nameOf(reason), message);
    sendPacket(peer, Channel::Control, encode(ServerReject{reason, std::move(message)}));
    enet_peer_disconnect_later(peer, static_cast<enet_uint32>(reason));
    // Removed from m_clients when ENet reports the DISCONNECT.
    auto it = m_clients.find(peer);
    if (it != m_clients.end()) it->second.rejected = true;
}

void ServerHost::dropClient(ENetPeer* peer, DisconnectReason reason) {
    auto it = m_clients.find(peer);
    if (it == m_clients.end()) return;
    ConnectedClient c = it->second;
    m_clients.erase(it);
    if (c.active) {
        BQ_LOG_INFO("net", "client {} '{}' disconnected: {}", c.clientId, c.name, nameOf(reason));
        if (onClientLeft) onClientLeft(c, reason);
    } else {
        BQ_LOG_INFO("net", "peer disconnected before handshake: {}", nameOf(reason));
    }
}

void ServerHost::shutdown() {
    if (!m_host) return;
    if (!m_clients.empty()) {
        BQ_LOG_INFO("net", "shutting down: disconnecting {} peer(s)", m_clients.size());
        for (auto& [peer, c] : m_clients) enet_peer_disconnect(peer, static_cast<enet_uint32>(DisconnectReason::ServerShutdown));
        // Wait (bounded) for acknowledgements so clients see a clean ServerShutdown.
        const auto start = Clock::now();
        ENetEvent ev;
        while (!m_clients.empty() && secondsSince(start) < 1.0) {
            if (enet_host_service(m_host, &ev, 50) <= 0) continue;
            if (ev.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(ev.packet);
            if (ev.type == ENET_EVENT_TYPE_DISCONNECT) dropClient(ev.peer, DisconnectReason::ServerShutdown);
        }
        for (auto& [peer, c] : m_clients) enet_peer_reset(peer);
        m_clients.clear();
    }
    enet_host_flush(m_host);
    enet_host_destroy(m_host);
    m_host = nullptr;
    BQ_LOG_INFO("net", "server host closed");
}

} // namespace bq::net
