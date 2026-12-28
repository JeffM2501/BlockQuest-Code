#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/Version.h"
#include "bq/net/ClientConnection.h"
#include "bq/net/Protocol.h"
#include "bq/net/ServerHost.h"

#include <atomic>
#include <functional>
#include <thread>
#include <vector>

#include <ostream>

namespace bq::net
{
// Lets doctest print these enums in failure messages.
inline std::ostream& operator<<(std::ostream& os, DisconnectReason r) { return os << nameOf(r); }
inline std::ostream& operator<<(std::ostream& os, ConnectionState s) { return os << nameOf(s); }
} // namespace bq::net

using namespace bq;
using namespace bq::net;

TEST_CASE("Protocol messages round-trip")
{
    ClientHello hello{kProtocolVersion, 0x1122334455667788ull, "tester"};
    auto h = decodeClientHello(encode(hello));
    REQUIRE(h);
    CHECK(h->protocolVersion == kProtocolVersion);
    CHECK(h->contentHash == hello.contentHash);
    CHECK(h->playerName == "tester");

    ServerWelcome w{42, 20, 1234, 99, "srv"};
    auto w2 = decodeServerWelcome(encode(w));
    REQUIRE(w2);
    CHECK(w2->clientId == 42);
    CHECK(w2->serverTick == 1234);
    CHECK(w2->serverName == "srv");

    auto r = decodeServerReject(encode(ServerReject{DisconnectReason::ServerFull, "full"}));
    REQUIRE(r);
    CHECK(r->reason == DisconnectReason::ServerFull);

    // Wrong type, truncation and trailing garbage are all rejected.
    CHECK_FALSE(decodeServerWelcome(encode(hello)));
    auto pk = encode(w);
    pk.pop_back();
    CHECK_FALSE(decodeServerWelcome(pk));
    pk = encode(w);
    pk.push_back(0);
    CHECK_FALSE(decodeServerWelcome(pk));
    CHECK_FALSE(peekType({}).has_value());
}

namespace
{
// Pumps server and clients until `done` or timeout.
bool pumpUntil(ServerHost& server, std::vector<ClientConnection*> clients, const std::function<bool()>& done,
    double timeoutSec = 3.0)
{
    const auto start = Clock::now();
    while (secondsSince(start) < timeoutSec)
    {
        server.service(secondsSince(start), 0, 1);
        for (auto* c : clients) c->service(1);
        if (done()) return true;
    }
    return false;
}

constexpr u16 kTestPort = 27115;
} // namespace

TEST_CASE("Loopback handshake and clean disconnect")
{
    ServerHost server;
    ServerHostConfig cfg;
    cfg.port = kTestPort;
    cfg.bindLoopbackOnly = true;
    cfg.contentHash = 0xABCD;
    cfg.maxPlayers = 2;
    REQUIRE(server.start(cfg));

    int joined = 0, left = 0;
    DisconnectReason leftReason = DisconnectReason::Unknown;
    server.onClientJoined = [&](const ConnectedClient&)
    { ++joined; };
    server.onClientLeft = [&](const ConnectedClient&, DisconnectReason r)
    { ++left; leftReason = r; };

    SUBCASE("happy path")
    {
        ClientConnection client;
        REQUIRE(client.connect("127.0.0.1", kTestPort, ClientHello{kProtocolVersion, 0xABCD, "alice"}));
        REQUIRE(pumpUntil(server, {&client}, [&]
        { return client.state() == ConnectionState::Connected; }));
        REQUIRE(client.welcome());
        CHECK(client.welcome()->clientId == 1);
        CHECK(joined == 1);
        CHECK(server.activeClientCount() == 1);

        client.disconnect(DisconnectReason::ClientQuit, 0);
        // Client tears down immediately; the server learns the reason from the ENet disconnect.
        CHECK(pumpUntil(server, {}, [&]
        { return left == 1; }));
        CHECK(leftReason == DisconnectReason::ClientQuit);
        CHECK(server.activeClientCount() == 0);
    }

    SUBCASE("protocol version mismatch is rejected")
    {
        ClientConnection client;
        REQUIRE(client.connect("127.0.0.1", kTestPort, ClientHello{kProtocolVersion + 1, 0xABCD, "old"}));
        REQUIRE(pumpUntil(server, {&client}, [&]
        { return client.state() == ConnectionState::Rejected; }));
        REQUIRE(client.rejection());
        CHECK(client.rejection()->reason == DisconnectReason::VersionMismatch);
        CHECK(client.rejection()->message.find("BlockQuest " BQ_VERSION) != std::string::npos); // names what it needs
        CHECK(joined == 0);
    }

    SUBCASE("content mismatch is rejected")
    {
        ClientConnection client;
        REQUIRE(client.connect("127.0.0.1", kTestPort, ClientHello{kProtocolVersion, 0x9999, "modded"}));
        REQUIRE(pumpUntil(server, {&client}, [&]
        { return client.state() == ConnectionState::Rejected; }));
        CHECK(client.rejection()->reason == DisconnectReason::ContentMismatch);
    }

    SUBCASE("server full is rejected and shutdown notifies clients")
    {
        ClientConnection a, b, c;
        REQUIRE(a.connect("127.0.0.1", kTestPort, ClientHello{kProtocolVersion, 0xABCD, "a"}));
        REQUIRE(b.connect("127.0.0.1", kTestPort, ClientHello{kProtocolVersion, 0xABCD, "b"}));
        REQUIRE(pumpUntil(server, {&a, &b}, [&]
        { return a.state() == ConnectionState::Connected && b.state() == ConnectionState::Connected; }));
        REQUIRE(c.connect("127.0.0.1", kTestPort, ClientHello{kProtocolVersion, 0xABCD, "c"}));
        REQUIRE(pumpUntil(server, {&a, &b, &c}, [&]
        { return c.state() == ConnectionState::Rejected; }));
        CHECK(c.rejection()->reason == DisconnectReason::ServerFull);
        CHECK(server.activeClientCount() == 2);
        CHECK(a.welcome()->clientId != b.welcome()->clientId);

        // Shutdown waits for acks, so the clients must be serviced concurrently: do it in steps.
        // Here we just verify the server side completes and clients observe ServerShutdown.
        std::atomic<bool> shutDown{false};
        std::thread t([&]
        {
            server.shutdown();
            shutDown = true;
        });
        const auto start = Clock::now();
        while (!shutDown && secondsSince(start) < 3.0)
        {
            a.service(5);
            b.service(5);
        }
        t.join();
        for (int i = 0; i < 20; ++i)
        {
            a.service(5);
            b.service(5);
        }
        CHECK(a.lastDisconnectReason() == DisconnectReason::ServerShutdown);
        CHECK(b.lastDisconnectReason() == DisconnectReason::ServerShutdown);
    }
}
