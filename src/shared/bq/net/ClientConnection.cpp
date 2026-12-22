#include "bq/net/ClientConnection.h"

#include "bq/core/Clock.h"
#include "bq/core/Log.h"

#include <enet/enet.h>

#include <monocypher.h>

#include <cctype>
#include <format>

namespace bq::net
{
namespace
{
double nowSeconds()
{
    static const auto start = Clock::now();
    return secondsSince(start);
}
} // namespace

const char* nameOf(ConnectionState s)
{
    switch (s)
    {
        case ConnectionState::Disconnected: return "Disconnected";
        case ConnectionState::Connecting: return "Connecting";
        case ConnectionState::Handshaking: return "Handshaking";
        case ConnectionState::Lobby: return "Lobby";
        case ConnectionState::Connected: return "Connected";
        case ConnectionState::Rejected: return "Rejected";
        case ConnectionState::Failed: return "Failed";
    }
    return "?";
}

ClientConnection::ClientConnection() = default;

ClientConnection::~ClientConnection()
{
    if (m_peer && (m_state == ConnectionState::Connected || m_state == ConnectionState::Handshaking || m_state == ConnectionState::Lobby))
        disconnect(DisconnectReason::ClientQuit, 200);
    teardown();
}

bool ClientConnection::connect(const std::string& host, u16 port, ClientHello hello, u32 timeoutMs)
{
    if (!m_lib.ok()) return false;
    teardown();
    m_hello = std::move(hello);
    m_welcome.reset();
    m_reject.reset();
    m_serverKey.reset();
    m_autoCreated = false;
    m_secure = crypto::SecureChannel{};
    m_lastReason = DisconnectReason::Unknown;

    m_host = enet_host_create(nullptr, 1, static_cast<size_t>(Channel::Count), 0, 0);
    if (!m_host)
    {
        BQ_LOG_ERROR("net", "failed to create client host");
        m_state = ConnectionState::Failed;
        return false;
    }
    ENetAddress addr{};
    if (enet_address_set_host(&addr, host.c_str()) != 0)
    {
        BQ_LOG_ERROR("net", "cannot resolve host '{}'", host);
        m_state = ConnectionState::Failed;
        return false;
    }
    addr.port = port;
    m_peer = enet_host_connect(m_host, &addr, static_cast<size_t>(Channel::Count), 0);
    if (!m_peer)
    {
        m_state = ConnectionState::Failed;
        return false;
    }
    m_state = ConnectionState::Connecting;
    m_connectStarted = nowSeconds();
    m_connectTimeoutMs = timeoutMs;
    BQ_LOG_INFO("net", "connecting to {}:{} ...", host, port);
    return true;
}

void ClientConnection::service(u32 timeoutMs)
{
    if (!m_host) return;
    ENetEvent ev;
    int rc = enet_host_service(m_host, &ev, timeoutMs);
    while (rc > 0 && m_host)
    {
        switch (ev.type)
        {
            case ENET_EVENT_TYPE_CONNECT:
            {
                m_state = ConnectionState::Handshaking;
                // Stage 16 (ADR-0031): the key exchange first; the hello goes sealed after it.
                if (!crypto::generateEphemeral(m_ephemeral))
                {
                    refuse(DisconnectReason::BadMessage, "no secure random source on this computer");
                    break;
                }
                ClientKeyExchange kx;
                kx.protocolVersion = m_hello.protocolVersion;
                kx.ephemeral = m_ephemeral.publicKey;
                sendRaw(Channel::Control, encode(kx), true);
                BQ_LOG_INFO("net", "transport connected, sent the key exchange (protocol v{})", m_hello.protocolVersion);
                break;
            }
            case ENET_EVENT_TYPE_RECEIVE:
                handleReceive({ev.packet->data, ev.packet->dataLength}, ev.channelID);
                enet_packet_destroy(ev.packet);
                break;
            case ENET_EVENT_TYPE_DISCONNECT:
                m_lastReason = ev.data == 0 ? DisconnectReason::Timeout : static_cast<DisconnectReason>(ev.data);
                BQ_LOG_INFO("net", "disconnected by server: {}", nameOf(m_lastReason));
                m_peer = nullptr;
                if (m_state != ConnectionState::Rejected) m_state = ConnectionState::Disconnected;
                break;
            case ENET_EVENT_TYPE_NONE: break;
        }
        if (!m_peer) break;
        rc = enet_host_check_events(m_host, &ev);
    }

    if (m_state == ConnectionState::Connecting && (nowSeconds() - m_connectStarted) * 1000.0 > m_connectTimeoutMs)
    {
        BQ_LOG_ERROR("net", "connection timed out");
        if (m_peer) enet_peer_reset(m_peer);
        m_peer = nullptr;
        m_state = ConnectionState::Failed;
        m_lastReason = DisconnectReason::Timeout;
    }
}

bool ClientConnection::sendRaw(Channel channel, std::span<const u8> data, bool reliable)
{
    if (!m_peer) return false;
    const enet_uint32 flags = reliable ? ENET_PACKET_FLAG_RELIABLE : 0;
    ENetPacket* p = nullptr;
    if (m_secure.ready())
    {
        p = enet_packet_create(nullptr, data.size() + crypto::kSealOverhead, flags);
        if (p) m_secure.seal(static_cast<u8>(channel), data, {p->data, p->dataLength});
    }
    else
    {
        p = enet_packet_create(data.data(), data.size(), flags);
    }
    if (!p) return false;
    if (enet_peer_send(m_peer, static_cast<enet_uint8>(channel), p) != 0)
    {
        enet_packet_destroy(p);
        return false;
    }
    return true;
}

// Refused on this side (the server's key, the exchange): shown like a server's rejection.
void ClientConnection::refuse(DisconnectReason reason, std::string message)
{
    BQ_LOG_WARN("net", "refusing the server: {} ({})", nameOf(reason), message);
    m_reject = ServerReject{reason, std::move(message)};
    m_lastReason = reason;
    m_state = ConnectionState::Rejected;
    if (m_peer)
    {
        enet_peer_disconnect(m_peer, static_cast<enet_uint32>(reason));
        enet_host_flush(m_host);
    }
}

void ClientConnection::handleKeyExchange(std::span<const u8> data)
{
    const auto type = peekType(data);
    if (type == MessageType::ServerReject)
    {
        // Plain rejections come only before the exchange (a version mismatch). Anyone on the
        // path could forge one, which is no worse than dropping our packets.
        m_reject = decodeServerReject(data);
        m_state = ConnectionState::Rejected;
        if (m_reject)
        {
            m_lastReason = m_reject->reason;
            BQ_LOG_WARN("net", "rejected by server: {} ({})", nameOf(m_reject->reason), m_reject->message);
        }
        return;
    }
    if (type != MessageType::ServerKeyExchange)
    {
        BQ_LOG_DEBUG("net", "ignoring {} byte message before the key exchange", data.size());
        return;
    }
    const auto kx = decodeServerKeyExchange(data);
    if (!kx)
    {
        refuse(DisconnectReason::BadMessage, "the server's key exchange is malformed");
        return;
    }
    const auto transcript = crypto::exchangeTranscript(m_hello.protocolVersion, m_ephemeral.publicKey, kx->ephemeral, kx->identity);
    if (!crypto::verify(kx->identity, kx->signature, transcript))
    {
        refuse(DisconnectReason::UntrustedServer, "the server's key exchange is not signed by its key");
        return;
    }
    if (onCheckServerKey)
        if (auto refusal = onCheckServerKey(kx->identity))
        {
            refuse(DisconnectReason::UntrustedServer, std::move(*refusal));
            return;
        }
    const auto keys = crypto::deriveSessionKeys(m_ephemeral, kx->ephemeral, m_ephemeral.publicKey, kx->ephemeral, true);
    crypto_wipe(m_ephemeral.secret.data(), m_ephemeral.secret.size());
    if (!keys)
    {
        refuse(DisconnectReason::BadMessage, "bad key exchange");
        return;
    }
    m_secure.start(*keys);
    m_serverKey = kx->identity;
    BQ_LOG_INFO("net", "session encrypted (server key {}), sent ClientHello", crypto::fingerprint(kx->identity));
    sendRaw(Channel::Control, encode(m_hello), true);
}

void ClientConnection::handleReceive(std::span<const u8> raw, u8 channel)
{
    if (m_state == ConnectionState::Rejected) return;
    if (!m_secure.ready())
    {
        handleKeyExchange(raw);
        return;
    }
    Packet opened;
    if (!m_secure.open(channel, raw, opened))
    {
        BQ_LOG_DEBUG("net", "dropped a packet that failed to open ({} bytes, channel {})", raw.size(), channel);
        return;
    }
    const std::span<const u8> data = opened;
    auto type = peekType(data);
    // Stage 16 milestone 3: the character lobby, between the hello and the welcome.
    if ((type == MessageType::CharacterList || type == MessageType::CharacterActionResult) &&
        (m_state == ConnectionState::Handshaking || m_state == ConnectionState::Lobby))
    {
        m_state = ConnectionState::Lobby;
        if (!m_autoCharacter.empty()) handleAutoLobby(*type, data);
        else m_inbox.push_back({static_cast<Channel>(channel), Packet(data.begin(), data.end())});
        return;
    }
    if (type == MessageType::ServerWelcome)
    {
        m_welcome = decodeServerWelcome(data);
        if (m_welcome)
        {
            m_state = ConnectionState::Connected;
            BQ_LOG_INFO("net", "handshake ok: clientId {} on '{}' (tick rate {} Hz, server tick {}, seed {})",
                m_welcome->clientId, m_welcome->serverName, m_welcome->tickRate, m_welcome->serverTick,
                m_welcome->worldSeed);
        }
    }
    else if (type == MessageType::ServerReject)
    {
        m_reject = decodeServerReject(data);
        m_state = ConnectionState::Rejected;
        if (m_reject)
        {
            m_lastReason = m_reject->reason;
            BQ_LOG_WARN("net", "rejected by server: {} ({})", nameOf(m_reject->reason), m_reject->message);
        }
    }
    else if (type && m_state == ConnectionState::Connected)
    {
        m_payloadReceived += data.size();
        m_inbox.push_back({static_cast<Channel>(channel), Packet(data.begin(), data.end())});
    }
    else
    {
        BQ_LOG_DEBUG("net", "ignoring {} byte message", data.size());
    }
}

void ClientConnection::handleAutoLobby(MessageType type, std::span<const u8> data)
{
    const auto fold = [](std::string s)
    {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    if (type == MessageType::CharacterActionResult)
    {
        const auto r = decodeCharacterActionResult(data);
        if (r && !r->ok)
            refuse(r->reason == DisconnectReason::Unknown ? DisconnectReason::BadMessage : r->reason, r->message);
        return; // a success is followed by the new list
    }
    const auto list = decodeCharacterList(data);
    if (!list) return;
    for (const auto& c : list->characters)
        if (fold(c.name) == fold(m_autoCharacter))
        {
            BQ_LOG_INFO("net", "character lobby: playing {}", c.name);
            sendRaw(Channel::Control, encode(CharacterSelect{c.key}), true);
            return;
        }
    if (m_autoCreated)
    {
        refuse(DisconnectReason::BadMessage, std::format("the server didn't list the new character {}", m_autoCharacter));
        return;
    }
    m_autoCreated = true;
    BQ_LOG_INFO("net", "character lobby: creating {}", m_autoCharacter);
    sendRaw(Channel::Control, encode(CharacterCreate{m_autoCharacter}), true);
}

bool ClientConnection::send(Channel channel, const Packet& packet, bool reliable)
{
    if (!m_peer || (m_state != ConnectionState::Connected && m_state != ConnectionState::Lobby)) return false;
    if (!sendRaw(channel, packet, reliable)) return false;
    m_payloadSent += packet.size();
    return true;
}

std::vector<Packet> ClientConnection::takeMessages()
{
    std::vector<Packet> out;
    out.reserve(m_inbox.size());
    for (auto& r : m_inbox) out.push_back(std::move(r.data));
    m_inbox.clear();
    return out;
}

std::vector<ClientConnection::Received> ClientConnection::takeMessagesWithChannels()
{
    std::vector<Received> out;
    out.swap(m_inbox);
    return out;
}

u64 ClientConnection::wireBytesSent() const { return m_host ? m_host->totalSentData : 0; }
u64 ClientConnection::wireBytesReceived() const { return m_host ? m_host->totalReceivedData : 0; }
u64 ClientConnection::datagramsSent() const { return m_host ? m_host->totalSentPackets : 0; }
u64 ClientConnection::datagramsReceived() const { return m_host ? m_host->totalReceivedPackets : 0; }

void ClientConnection::disconnect(DisconnectReason reason, u32 waitMs)
{
    if (!m_host || !m_peer)
    {
        teardown();
        return;
    }
    enet_peer_disconnect(m_peer, static_cast<enet_uint32>(reason));
    enet_host_flush(m_host); // make sure the request leaves even if we don't wait for the ack
    const auto start = Clock::now();
    ENetEvent ev;
    bool acked = false;
    while (!acked && secondsSince(start) * 1000.0 < waitMs)
    {
        if (enet_host_service(m_host, &ev, 20) <= 0) continue;
        if (ev.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(ev.packet);
        if (ev.type == ENET_EVENT_TYPE_DISCONNECT) acked = true;
    }
    if (!acked) enet_peer_reset(m_peer);
    BQ_LOG_INFO("net", "disconnected ({}){}", nameOf(reason), acked ? "" : " - no ack, forced");
    m_peer = nullptr;
    m_lastReason = reason;
    m_state = ConnectionState::Disconnected;
    teardown();
}

u32 ClientConnection::roundTripMs() const { return m_peer ? m_peer->roundTripTime : 0; }

void ClientConnection::teardown()
{
    if (m_peer)
    {
        enet_peer_reset(m_peer);
        m_peer = nullptr;
    }
    if (m_host)
    {
        enet_host_destroy(m_host);
        m_host = nullptr;
    }
}

} // namespace bq::net
