#pragma once
// Client side of the ENet session layer: connect, handshake, clean disconnect.
// No SDL here so tests and the Stage 2 headless bot harness can reuse it.
#include "bq/core/Types.h"
#include "bq/net/NetLibrary.h"
#include "bq/net/Protocol.h"

#include <optional>
#include <string>

struct _ENetHost;
struct _ENetPeer;

namespace bq::net {

enum class ConnectionState { Disconnected, Connecting, Handshaking, Connected, Rejected, Failed };
const char* nameOf(ConnectionState s);

class ClientConnection {
public:
    ClientConnection();
    ~ClientConnection();
    ClientConnection(const ClientConnection&) = delete;
    ClientConnection& operator=(const ClientConnection&) = delete;

    bool connect(const std::string& host, u16 port, ClientHello hello, u32 timeoutMs = 5000);
    void service(u32 timeoutMs = 0);
    // Graceful: tells the server why, waits (bounded) for the ack.
    void disconnect(DisconnectReason reason = DisconnectReason::ClientQuit, u32 waitMs = 1000);

    ConnectionState state() const { return m_state; }
    const std::optional<ServerWelcome>& welcome() const { return m_welcome; }
    const std::optional<ServerReject>& rejection() const { return m_reject; }
    DisconnectReason lastDisconnectReason() const { return m_lastReason; }
    u32 roundTripMs() const;

private:
    void handleReceive(std::span<const u8> data);
    void teardown();

    NetLibrary m_lib;
    _ENetHost* m_host = nullptr;
    _ENetPeer* m_peer = nullptr;
    ConnectionState m_state = ConnectionState::Disconnected;
    ClientHello m_hello;
    std::optional<ServerWelcome> m_welcome;
    std::optional<ServerReject> m_reject;
    DisconnectReason m_lastReason = DisconnectReason::Unknown;
    double m_connectStarted = 0.0;
    u32 m_connectTimeoutMs = 5000;
};

} // namespace bq::net
