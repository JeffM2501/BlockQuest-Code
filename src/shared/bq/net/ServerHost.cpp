#include "bq/net/ServerHost.h"

#include "bq/core/Clock.h"
#include "bq/core/Log.h"
#include "bq/core/Version.h"

#include <enet/enet.h>

#include <vector>

namespace bq::net
{
namespace
{
// Extra ENet slots beyond maxPlayers so a full server can still answer "ServerFull"
// instead of silently dropping the connection attempt.
constexpr u32 kSpareSlots = 4;
} // namespace

ServerHost::ServerHost() = default;

ServerHost::~ServerHost() { shutdown(); }

bool ServerHost::start(const ServerHostConfig& config)
{
    if (!m_lib.ok()) return false;
    m_config = config;
    m_connects = RateWindow(config.connectsPerMinute, 60.0);
    if (config.identity) m_identity = *config.identity;
    else if (!crypto::generateIdentity(m_identity))
    {
        BQ_LOG_ERROR("net", "no secure random source: cannot make a server identity key");
        return false;
    }
    ENetAddress addr{};
    addr.host = ENET_HOST_ANY;
    if (config.bindLoopbackOnly) enet_address_set_host_ip(&addr, "127.0.0.1");
    addr.port = config.port;
    m_host = enet_host_create(&addr, config.maxPlayers + kSpareSlots, static_cast<size_t>(Channel::Count), 0, 0);
    if (!m_host)
    {
        BQ_LOG_ERROR("net", "failed to bind UDP port {}", config.port);
        return false;
    }
    BQ_LOG_INFO("net", "listening on UDP {}:{} (max {} players, protocol v{}, server key {})",
        config.bindLoopbackOnly ? "127.0.0.1" : "*", config.port, config.maxPlayers, config.protocolVersion,
        crypto::fingerprint(m_identity.publicKey));
    return true;
}

size_t ServerHost::activeClientCount() const
{
    size_t n = 0;
    for (const auto& [peer, c] : m_clients) n += c.active ? 1 : 0;
    return n;
}

size_t ServerHost::heldClientCount() const
{
    size_t n = 0;
    for (const auto& [peer, c] : m_clients) n += c.held && !c.rejected ? 1 : 0;
    return n;
}

void ServerHost::service(double nowSeconds, u64 serverTick, u32 timeoutMs)
{
    if (!m_host) return;
    m_now = nowSeconds;
    // ENet keeps 32-bit running totals; accumulate deltas into 64-bit counters.
    m_traffic.wireBytesSent += m_host->totalSentData - m_lastSent;
    m_traffic.wireBytesReceived += m_host->totalReceivedData - m_lastReceived;
    m_traffic.datagramsSent += m_host->totalSentPackets - m_lastDgSent;
    m_traffic.datagramsReceived += m_host->totalReceivedPackets - m_lastDgReceived;
    m_lastSent = m_host->totalSentData;
    m_lastReceived = m_host->totalReceivedData;
    m_lastDgSent = m_host->totalSentPackets;
    m_lastDgReceived = m_host->totalReceivedPackets;
    ENetEvent ev;
    int rc = enet_host_service(m_host, &ev, timeoutMs);
    while (rc > 0)
    {
        switch (ev.type)
        {
            case ENET_EVENT_TYPE_CONNECT:
            {
                accept(ev.peer);
                break;
            }
            case ENET_EVENT_TYPE_RECEIVE:
                handleReceive(ev.peer, {ev.packet->data, ev.packet->dataLength}, ev.channelID, serverTick);
                enet_packet_destroy(ev.packet);
                break;
            case ENET_EVENT_TYPE_DISCONNECT:
            {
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
        if (!c.active && !c.rejected && !c.held && m_now - c.connectedAt > m_config.helloTimeoutSeconds) stale.push_back(peer);
    for (ENetPeer* peer : stale) reject(peer, DisconnectReason::Timeout, "handshake timeout");
}

// A new peer, unless its address has too many or comes too often (Stage 16 milestone 11).
void ServerHost::accept(ENetPeer* peer)
{
    char ip[64] = "?";
    enet_address_get_host_ip(&peer->address, ip, sizeof(ip));
    const std::string address = ip;
    if (!isLoopback(address) || m_config.limitLoopback)
    {
        size_t open = 0, leaving = 0;
        for (const auto& [_, c] : m_clients)
            if (c.address == address) ++(c.rejected ? leaving : open);
        const bool tooMany = m_config.maxPerAddress > 0 && open >= m_config.maxPerAddress;
        if (tooMany || m_connects.full(address, m_now))
        {
            const bool log = !m_limitLogged.full(address, m_now);
            if (log)
            {
                m_limitLogged.add(address, m_now);
                BQ_LOG_WARN("net", "limit: {} {}", address, tooMany ? std::format("already has {} connections", open) : std::format("connected more than {} times in a minute", m_config.connectsPerMinute));
            }
            if (leaving >= 8) // it doesn't go when told: free the slot without a word
            {
                enet_peer_reset(peer);
                return;
            }
            m_clients[peer] = ConnectedClient{.connectedAt = m_now, .address = address};
            reject(peer, DisconnectReason::TooManyRequests,
                tooMany ? "Too many connections from your address. Close one, then try again." : "You're connecting too often. Wait a minute, then try again.", false);
            return;
        }
        m_connects.add(address, m_now);
    }
    BQ_LOG_INFO("net", "peer connected from {}:{}", address, peer->address.port);
    m_clients[peer] = ConnectedClient{.connectedAt = m_now, .address = address};
}

bool ServerHost::sendTo(ENetPeer* peer, Channel channel, std::span<const u8> data, bool reliable)
{
    const enet_uint32 flags = reliable ? ENET_PACKET_FLAG_RELIABLE : 0;
    ENetPacket* p = nullptr;
    auto sit = m_secure.find(peer);
    if (sit != m_secure.end() && sit->second.ready())
    {
        p = enet_packet_create(nullptr, data.size() + crypto::kSealOverhead, flags);
        if (p) sit->second.seal(static_cast<u8>(channel), data, {p->data, p->dataLength});
    }
    else
    {
        p = enet_packet_create(data.data(), data.size(), flags);
    }
    if (!p) return false;
    if (enet_peer_send(peer, static_cast<enet_uint8>(channel), p) != 0)
    {
        enet_packet_destroy(p);
        return false;
    }
    if (sit != m_secure.end() && sit->second.ready()) ++m_traffic.sealedSent;
    return true;
}

// The first message (ADR-0031): the client's one-use key. Answered with ours, our identity and
// our signature over both; from then on, both ways are sealed.
void ServerHost::handleKeyExchange(ENetPeer* peer, std::span<const u8> data)
{
    // Check the version first: another version may lay its messages out differently. An older
    // client's plain ClientHello carries its version in the same place.
    if (auto v = peekHelloVersion(data); v && *v != m_config.protocolVersion)
    {
        reject(peer, DisconnectReason::VersionMismatch,
            std::format("this server runs BlockQuest {} with protocol v{}, your game has v{}", BQ_VERSION, m_config.protocolVersion, *v));
        return;
    }
    const auto kx = decodeClientKeyExchange(data);
    if (!kx)
    {
        reject(peer, DisconnectReason::BadMessage, "expected the key exchange (this server encrypts its sessions)");
        return;
    }
    crypto::EphemeralKey mine;
    if (!crypto::generateEphemeral(mine))
    {
        reject(peer, DisconnectReason::BadMessage, "server has no secure random source");
        return;
    }
    const auto keys = crypto::deriveSessionKeys(mine, kx->ephemeral, kx->ephemeral, mine.publicKey, false);
    if (!keys)
    {
        reject(peer, DisconnectReason::BadMessage, "bad key exchange");
        return;
    }
    ServerKeyExchange answer;
    answer.ephemeral = mine.publicKey;
    answer.identity = m_identity.publicKey;
    const auto transcript = crypto::exchangeTranscript(kx->protocolVersion, kx->ephemeral, mine.publicKey, m_identity.publicKey);
    answer.signature = crypto::sign(m_identity, transcript);
    sendTo(peer, Channel::Control, encode(answer), true); // plain: the channel isn't started yet
    m_secure[peer].start(*keys);
}

void ServerHost::handleReceive(ENetPeer* peer, std::span<const u8> raw, u8 channel, u64 serverTick)
{
    auto it = m_clients.find(peer);
    if (it == m_clients.end()) return;
    ConnectedClient& client = it->second;

    if (client.rejected) return;
    auto sit = m_secure.find(peer);
    if (sit == m_secure.end() || !sit->second.ready())
    {
        handleKeyExchange(peer, raw);
        return;
    }
    Packet opened;
    if (!sit->second.open(channel, raw, opened))
    {
        // Forged, damaged or replayed: dropped, never acted on.
        ++m_droppedSealed;
        BQ_LOG_DEBUG("net", "dropped a packet that failed to open ({} bytes, channel {})", raw.size(), channel);
        return;
    }
    ++m_traffic.sealedReceived;
    const std::span<const u8> data = opened;
    if (client.held && !client.lobby) return; // nothing is read until it's admitted or in the lobby
    if (!client.active && !client.lobby)
    {
        auto hello = decodeClientHello(data);
        if (!hello)
        {
            reject(peer, DisconnectReason::BadMessage, "expected ClientHello");
            return;
        }
        if (m_config.contentHash != 0 && hello->contentHash != m_config.contentHash)
        {
            reject(peer, DisconnectReason::ContentMismatch, std::format("this server runs BlockQuest {} with other content than your game", BQ_VERSION));
            return;
        }
        if (activeClientCount() + heldClientCount() >= m_config.maxPlayers)
        {
            reject(peer, DisconnectReason::ServerFull, "server is full");
            return;
        }
        client.clientId = m_nextClientId++;
        client.name = hello->playerName.empty() ? std::format("player{}", client.clientId) : hello->playerName;
        client.hello = *hello;
        if (onHoldHello && onHoldHello(client))
        {
            client.held = true;
            m_peerById[client.clientId] = peer;
            BQ_LOG_INFO("net", "client {} '{}' held for its login check", client.clientId, client.name);
            return;
        }
        finishHandshake(peer, client, serverTick);
        return;
    }
    if (!peekType(data))
    {
        BQ_LOG_WARN("net", "client {}: unknown message type, dropping client", client.clientId);
        enet_peer_disconnect_later(peer, static_cast<enet_uint32>(DisconnectReason::BadMessage));
        client.rejected = true;
        return;
    }
    client.payloadReceived += data.size();
    ++client.messagesReceived;
    m_inbox.push_back({client.clientId, Packet(data.begin(), data.end())});
}

void ServerHost::finishHandshake(ENetPeer* peer, ConnectedClient& client, u64 serverTick)
{
    if (onValidateHello)
        if (auto refusal = onValidateHello(client))
        {
            m_peerById.erase(client.clientId);
            reject(peer, refusal->reason, refusal->message);
            return;
        }
    client.held = false;
    client.lobby = false;
    client.active = true;
    m_peerById[client.clientId] = peer;

    ServerWelcome welcome;
    welcome.clientId = client.clientId;
    welcome.tickRate = m_config.tickRate;
    welcome.serverTick = serverTick;
    welcome.worldSeed = m_config.worldSeed;
    welcome.serverName = m_config.serverName;
    if (onPrepareWelcome) onPrepareWelcome(client, welcome);
    sendTo(peer, Channel::Control, encode(welcome), true);
    BQ_LOG_INFO("net", "handshake ok: client {} '{}' ({} / {} players)", client.clientId, client.name,
        activeClientCount(), m_config.maxPlayers);
    if (onClientJoined) onClientJoined(client);
}

bool ServerHost::openLobby(u32 clientId)
{
    auto it = m_peerById.find(clientId);
    if (it == m_peerById.end()) return false;
    auto cit = m_clients.find(it->second);
    if (cit == m_clients.end() || !cit->second.held || cit->second.rejected) return false;
    cit->second.lobby = true;
    return true;
}

bool ServerHost::admit(u32 clientId, u64 serverTick, std::string name)
{
    auto it = m_peerById.find(clientId);
    if (it == m_peerById.end()) return false;
    auto cit = m_clients.find(it->second);
    if (cit == m_clients.end() || !cit->second.held || cit->second.rejected) return false;
    if (!name.empty()) cit->second.name = std::move(name);
    if (activeClientCount() >= m_config.maxPlayers)
    {
        refuse(clientId, DisconnectReason::ServerFull, "server is full");
        return false;
    }
    finishHandshake(it->second, cit->second, serverTick);
    return true;
}

bool ServerHost::refuse(u32 clientId, DisconnectReason reason, std::string message)
{
    auto it = m_peerById.find(clientId);
    if (it == m_peerById.end()) return false;
    ENetPeer* peer = it->second;
    auto cit = m_clients.find(peer);
    if (cit == m_clients.end() || !cit->second.held || cit->second.rejected) return false;
    m_peerById.erase(it);
    reject(peer, reason, std::move(message));
    return true;
}

bool ServerHost::kick(u32 clientId, DisconnectReason reason, std::string message)
{
    auto it = m_peerById.find(clientId);
    if (it == m_peerById.end()) return false;
    ENetPeer* peer = it->second;
    auto cit = m_clients.find(peer);
    if (cit == m_clients.end() || cit->second.rejected) return false;
    if (cit->second.held) return refuse(clientId, reason, std::move(message));
    reject(peer, reason, std::move(message));
    return true;
}

bool ServerHost::send(u32 clientId, Channel channel, const Packet& packet, bool reliable)
{
    auto it = m_peerById.find(clientId);
    if (it == m_peerById.end()) return false;
    auto cit = m_clients.find(it->second);
    if (cit == m_clients.end() || !(cit->second.active || cit->second.lobby) || cit->second.rejected) return false;
    if (!sendTo(it->second, channel, packet, reliable)) return false;
    cit->second.payloadSent += packet.size();
    ++cit->second.messagesSent;
    return true;
}

std::vector<ReceivedMessage> ServerHost::takeMessages()
{
    std::vector<ReceivedMessage> out;
    out.swap(m_inbox);
    return out;
}

const ConnectedClient* ServerHost::client(u32 clientId) const
{
    auto it = m_peerById.find(clientId);
    if (it == m_peerById.end()) return nullptr;
    auto cit = m_clients.find(it->second);
    return cit == m_clients.end() ? nullptr : &cit->second;
}

u32 ServerHost::roundTripMs(u32 clientId) const
{
    auto it = m_peerById.find(clientId);
    return it == m_peerById.end() ? 0 : it->second->roundTripTime;
}

u32 ServerHost::reliableBytesInFlight(u32 clientId) const
{
    auto it = m_peerById.find(clientId);
    return it == m_peerById.end() ? 0 : it->second->reliableDataInTransit;
}

void ServerHost::flush()
{
    if (m_host) enet_host_flush(m_host);
}

void ServerHost::reject(ENetPeer* peer, DisconnectReason reason, std::string message, bool log)
{
    if (log) BQ_LOG_WARN("net", "rejecting peer: {} ({})", nameOf(reason), message);
    sendTo(peer, Channel::Control, encode(ServerReject{reason, std::move(message)}), true);
    enet_peer_disconnect_later(peer, static_cast<enet_uint32>(reason));
    // Removed from m_clients when ENet reports the DISCONNECT.
    auto it = m_clients.find(peer);
    if (it != m_clients.end()) it->second.rejected = true;
}

void ServerHost::dropClient(ENetPeer* peer, DisconnectReason reason)
{
    auto it = m_clients.find(peer);
    if (it == m_clients.end()) return;
    ConnectedClient c = it->second;
    m_clients.erase(it);
    m_secure.erase(peer);
    if (c.active || c.held) m_peerById.erase(c.clientId);
    if (c.active)
    {
        BQ_LOG_INFO("net", "client {} '{}' disconnected: {}", c.clientId, c.name, nameOf(reason));
        if (onClientLeft) onClientLeft(c, reason);
    }
    else
    {
        if (reason != DisconnectReason::TooManyRequests) BQ_LOG_INFO("net", "peer disconnected before handshake: {}", nameOf(reason));
    }
}

void ServerHost::shutdown()
{
    if (!m_host) return;
    if (!m_clients.empty())
    {
        BQ_LOG_INFO("net", "shutting down: disconnecting {} peer(s)", m_clients.size());
        for (auto& [peer, c] : m_clients) enet_peer_disconnect(peer, static_cast<enet_uint32>(DisconnectReason::ServerShutdown));
        // Wait (bounded) for acknowledgements so clients see a clean ServerShutdown.
        const auto start = Clock::now();
        ENetEvent ev;
        while (!m_clients.empty() && secondsSince(start) < 1.0)
        {
            if (enet_host_service(m_host, &ev, 50) <= 0) continue;
            if (ev.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(ev.packet);
            if (ev.type == ENET_EVENT_TYPE_DISCONNECT) dropClient(ev.peer, DisconnectReason::ServerShutdown);
        }
        for (auto& [peer, c] : m_clients) enet_peer_reset(peer);
        m_clients.clear();
        m_peerById.clear();
        m_secure.clear();
    }
    enet_host_flush(m_host);
    enet_host_destroy(m_host);
    m_host = nullptr;
    BQ_LOG_INFO("net", "server host closed");
}

} // namespace bq::net
