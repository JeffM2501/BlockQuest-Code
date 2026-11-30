#pragma once
// Server side of the ENet session layer: accepts peers, runs the handshake, tracks clients.
// Lives in Shared (no SDL) so the dedicated Server and the loopback tests use the same code.
#include "bq/core/Types.h"
#include "bq/net/NetLibrary.h"
#include "bq/net/Protocol.h"

#include <functional>
#include <span>
#include <string>
#include <unordered_map>

struct _ENetHost;
struct _ENetPeer;

namespace bq::net {

struct ServerHostConfig {
    u16 port = kDefaultPort;
    u32 maxPlayers = kMaxPlayers;
    u32 protocolVersion = kProtocolVersion;
    u64 contentHash = 0;          // 0 = don't check
    u32 tickRate = 20;
    u64 worldSeed = 0;
    std::string serverName = "BlockQuest";
    double helloTimeoutSeconds = 5.0;
    bool bindLoopbackOnly = false;
};

struct ConnectedClient {
    u32 clientId = 0;
    std::string name;
    bool active = false;          // completed handshake
    bool rejected = false;        // reject sent, waiting for ENet to finish the disconnect
    double connectedAt = 0.0;     // host time (seconds)
};

class ServerHost {
public:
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

    bool running() const { return m_host != nullptr; }
    size_t activeClientCount() const;
    size_t peerCount() const { return m_clients.size(); }
    u16 port() const { return m_config.port; }

private:
    void handleReceive(_ENetPeer* peer, std::span<const u8> data, u64 serverTick);
    void reject(_ENetPeer* peer, DisconnectReason reason, std::string message);
    void dropClient(_ENetPeer* peer, DisconnectReason reason);

    NetLibrary m_lib;
    ServerHostConfig m_config;
    _ENetHost* m_host = nullptr;
    std::unordered_map<_ENetPeer*, ConnectedClient> m_clients;
    u32 m_nextClientId = 1;
    double m_now = 0.0;
};

} // namespace bq::net
