#pragma once
// Server side of the ENet session layer: accepts peers, runs the handshake, tracks clients.
// Lives in Shared (no SDL) so the dedicated Server and the loopback tests use the same code.
#include "bq/core/Types.h"
#include "bq/net/AddressLimits.h"
#include "bq/net/Crypto.h"
#include "bq/net/NetLibrary.h"
#include "bq/net/Protocol.h"

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

struct _ENetHost;
struct _ENetPeer;

namespace bq::net
{

struct ServerHostConfig
{
    u16 port = kDefaultPort;
    u32 maxPlayers = kMaxPlayers;
    u32 protocolVersion = kProtocolVersion;
    u64 contentHash = 0;          // 0 = don't check
    u32 tickRate = 20;
    u64 worldSeed = 0;
    std::string serverName = "BlockQuest";
    double helloTimeoutSeconds = 5.0;
    bool bindLoopbackOnly = false;
    // Stage 16 (ADR-0031): the key the server signs every key exchange with. Unset: a new one
    // for this run (tests; servers that save load theirs from the data folder).
    std::optional<crypto::IdentityKey> identity;
    // Stage 16 milestone 11, per address (0 = no limit). This machine's own (127.0.0.1) only counts
    // with limitLoopback: behind a tunnel or proxy every player has it.
    u32 maxPerAddress = 4;
    u32 connectsPerMinute = 10;
    bool limitLoopback = false;
};

struct ConnectedClient
{
    u32 clientId = 0;
    std::string name;
    bool active = false;          // completed handshake
    bool rejected = false;        // reject sent, waiting for ENet to finish the disconnect
    bool held = false;            // Stage 16: hello received, waiting for admit() or refuse()
    bool lobby = false;           // Stage 16: held in the character lobby: its messages are read
    double connectedAt = 0.0;     // host time (seconds)
    std::string address;          // Stage 16: the IP address it connected from
    ClientHello hello;            // what the client asked for (stream radius, debug spawn)
    // Payload bytes (our messages, excluding ENet/UDP headers) since connect.
    u64 payloadSent = 0, payloadReceived = 0;
    u32 messagesSent = 0, messagesReceived = 0;
};

struct ReceivedMessage
{
    u32 clientId = 0;
    Packet data;
};

// Totals as seen on the wire by ENet (payload + ENet protocol headers + acks). The 28-byte
// UDP/IP header per datagram is not included; datagram counts let reports add it.
struct HostTraffic
{
    u64 wireBytesSent = 0, wireBytesReceived = 0;
    u64 datagramsSent = 0, datagramsReceived = 0;
    u64 sealedSent = 0, sealedReceived = 0; // packets, each crypto::kSealOverhead bytes longer than its message
};

class ServerHost
{
public:
    // Called during the handshake, before ServerWelcome is sent: fill in game fields (entity id,
    // spawn). onClientJoined follows right after the welcome went out.
    std::function<void(const ConnectedClient&, ServerWelcome&)> onPrepareWelcome;
    // Called before onPrepareWelcome with the client's name and hello filled in: return a
    // reason and message to refuse it (name taken, already online), or nullopt to accept.
    struct Refusal { DisconnectReason reason; std::string message; };
    std::function<std::optional<Refusal>(const ConnectedClient&)> onValidateHello;
    // Stage 16: called with the hello before onValidateHello. Return true to hold the client
    // (it has an id and is in client(), but isn't welcomed) until admit() or refuse(): a login
    // the Master Server must check first.
    std::function<bool(const ConnectedClient&)> onHoldHello;
    std::function<void(const ConnectedClient&)> onClientJoined;
    std::function<void(const ConnectedClient&, DisconnectReason)> onClientLeft;

    ServerHost();
    ~ServerHost();
    ServerHost(const ServerHost&) = delete;
    ServerHost& operator=(const ServerHost&) = delete;

    bool start(const ServerHostConfig& config);
    // Pump network events. `nowSeconds` is the server clock; `serverTick` goes into Welcome.
    void service(double nowSeconds, u64 serverTick, u32 timeoutMs = 0);
    // Disconnect every peer with ServerShutdown and flush (bounded wait).
    void shutdown();

    // Game messages. Unreliable messages on Channel::State are sequenced (late ones are dropped).
    bool send(u32 clientId, Channel channel, const Packet& packet, bool reliable = true);
    // A held client: finish its handshake (onValidateHello, the welcome, onClientJoined), or
    // turn it away. False if it isn't held (gone, or already answered).
    // `name`, when given, replaces the hello's (the character chosen in the lobby).
    bool admit(u32 clientId, u64 serverTick, std::string name = {});
    // A held client may send and receive messages (the character lobby) while still held.
    bool openLobby(u32 clientId);
    bool refuse(u32 clientId, DisconnectReason reason, std::string message);
    // Any client, in the world or held: tells it why and lets it go (Stage 16: kicks and bans).
    // onClientLeft follows for one in the world. False if it isn't connected.
    bool kick(u32 clientId, DisconnectReason reason, std::string message);
    size_t heldClientCount() const;
    std::vector<ReceivedMessage> takeMessages();
    const ConnectedClient* client(u32 clientId) const;
    u32 roundTripMs(u32 clientId) const;
    // Reliable bytes sent to the client but not yet acknowledged (backpressure for streaming).
    u32 reliableBytesInFlight(u32 clientId) const;
    HostTraffic traffic() const { return m_traffic; }
    // The server's identity (its public key; clients check it, ADR-0031).
    const crypto::Key& identityKey() const { return m_identity.publicKey; }
    // Packets dropped because they failed to open (forged, damaged or replayed), all peers.
    u64 droppedSealedPackets() const { return m_droppedSealed; }
    void flush();

    bool running() const { return m_host != nullptr; }
    size_t activeClientCount() const;
    size_t peerCount() const { return m_clients.size(); }
    u16 port() const { return m_config.port; }

private:
    void handleReceive(_ENetPeer* peer, std::span<const u8> data, u8 channel, u64 serverTick);
    void handleKeyExchange(_ENetPeer* peer, std::span<const u8> data);
    void finishHandshake(_ENetPeer* peer, ConnectedClient& client, u64 serverTick);
    // Sends on `peer`, sealed once its key exchange is done.
    bool sendTo(_ENetPeer* peer, Channel channel, std::span<const u8> data, bool reliable);
    void accept(_ENetPeer* peer);
    void reject(_ENetPeer* peer, DisconnectReason reason, std::string message, bool log = true);
    void dropClient(_ENetPeer* peer, DisconnectReason reason);

    NetLibrary m_lib;
    ServerHostConfig m_config;
    _ENetHost* m_host = nullptr;
    std::unordered_map<_ENetPeer*, ConnectedClient> m_clients;
    std::unordered_map<u32, _ENetPeer*> m_peerById;
    std::vector<ReceivedMessage> m_inbox;
    crypto::IdentityKey m_identity;
    std::unordered_map<_ENetPeer*, crypto::SecureChannel> m_secure;
    u64 m_droppedSealed = 0;
    HostTraffic m_traffic;
    u32 m_lastSent = 0, m_lastReceived = 0, m_lastDgSent = 0, m_lastDgReceived = 0;
    u32 m_nextClientId = 1;
    double m_now = 0.0;
    RateWindow m_connects;
    RateWindow m_limitLogged{1, 60.0}; // a limit hit is logged once a minute per address
};

} // namespace bq::net
