// Stage 16 milestone 1: the encrypted session (ADR-0031, docs/NETWORK_PROTOCOL.md#encryption).
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/net/ClientConnection.h"
#include "bq/net/Crypto.h"
#include "bq/net/Protocol.h"
#include "bq/net/ServerHost.h"

#include <enet/enet.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string_view>

using namespace bq;
using namespace bq::net;

namespace
{
struct Pair
{
    crypto::SecureChannel client, server;
};

// Both ends of one exchange, as ClientConnection and ServerHost do it.
void startPair(Pair& p)
{
    crypto::EphemeralKey c, s;
    REQUIRE(crypto::generateEphemeral(c));
    REQUIRE(crypto::generateEphemeral(s));
    const auto ck = crypto::deriveSessionKeys(c, s.publicKey, c.publicKey, s.publicKey, true);
    const auto sk = crypto::deriveSessionKeys(s, c.publicKey, c.publicKey, s.publicKey, false);
    REQUIRE(ck);
    REQUIRE(sk);
    CHECK(ck->send == sk->receive);
    CHECK(ck->receive == sk->send);
    CHECK(ck->send != ck->receive);
    p.client.start(*ck);
    p.server.start(*sk);
}

std::vector<u8> bytesOf(std::string_view s) { return {s.begin(), s.end()}; }

bool pumpUntil(ServerHost& server, std::vector<ClientConnection*> clients, const std::function<bool()>& done, double timeoutSec = 3.0)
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
} // namespace

TEST_CASE("Crypto: identity keys sign the exchange and nothing else verifies")
{
    crypto::IdentityKey id, other;
    REQUIRE(crypto::generateIdentity(id));
    REQUIRE(crypto::generateIdentity(other));
    CHECK(id.publicKey != other.publicKey);

    crypto::Key c{}, s{};
    c[0] = 1;
    s[0] = 2;
    const auto t = crypto::exchangeTranscript(kProtocolVersion, c, s, id.publicKey);
    const auto sig = crypto::sign(id, t);
    CHECK(crypto::verify(id.publicKey, sig, t));
    CHECK_FALSE(crypto::verify(other.publicKey, sig, t)); // another server's key

    auto t2 = crypto::exchangeTranscript(kProtocolVersion, c, s, id.publicKey);
    t2[t2.size() - 40] ^= 1; // another connection's keys
    CHECK_FALSE(crypto::verify(id.publicKey, sig, t2));
    CHECK_FALSE(crypto::verify(id.publicKey, sig, crypto::exchangeTranscript(kProtocolVersion + 1, c, s, id.publicKey)));
    auto bad = sig;
    bad[5] ^= 0x40;
    CHECK_FALSE(crypto::verify(id.publicKey, bad, t));
}

TEST_CASE("Crypto: the identity key file is made once and read back the same")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_crypto_identity";
    std::filesystem::remove_all(dir);
    const auto file = dir / "server_identity.key";

    crypto::IdentityKey a, b;
    bool created = false;
    REQUIRE(crypto::loadOrCreateIdentity(file, a, &created));
    CHECK(created);
    CHECK(std::filesystem::file_size(file) == 32);
    REQUIRE(crypto::loadOrCreateIdentity(file, b, &created));
    CHECK_FALSE(created);
    CHECK(a.publicKey == b.publicKey);
    const auto t = bytesOf("same server");
    CHECK(crypto::verify(a.publicKey, crypto::sign(b, t), t));

    // A damaged file is refused, not replaced (clients would see a changed key).
    {
        std::ofstream o(file, std::ios::binary | std::ios::trunc);
        o << "short";
    }
    CHECK_FALSE(crypto::loadOrCreateIdentity(file, b, &created));
    std::filesystem::remove_all(dir);
}

TEST_CASE("Crypto: sealed packets open only once, unchanged, on their channel")
{
    Pair p;
    startPair(p);

    ClientHello hello;
    hello.playerName = "SecretName";
    const Packet plain = encode(hello);
    const auto sealed = p.client.seal(0, plain);
    CHECK(sealed.size() == plain.size() + crypto::kSealOverhead);
    // Nothing of the message shows on the wire.
    const auto name = bytesOf("SecretName");
    CHECK(std::search(sealed.begin(), sealed.end(), name.begin(), name.end()) == sealed.end());

    std::vector<u8> out;
    REQUIRE(p.server.open(0, sealed, out));
    CHECK(out == plain);

    SUBCASE("replayed")
    {
        CHECK_FALSE(p.server.open(0, sealed, out));
        CHECK(p.server.droppedCount() == 1);
    }
    SUBCASE("changed")
    {
        for (size_t i : {size_t{0}, size_t{9}, sealed.size() - 1})
        {
            auto t = p.client.seal(0, plain);
            t[i] ^= 0x01;
            std::vector<u8> o2;
            CHECK_FALSE(p.server.open(0, t, o2));
        }
    }
    SUBCASE("moved to another channel")
    {
        const auto t = p.client.seal(1, plain);
        CHECK_FALSE(p.server.open(2, t, out));
        CHECK(p.server.open(1, t, out));
    }
    SUBCASE("sent the wrong way")
    {
        const auto t = p.server.seal(0, plain);
        CHECK_FALSE(p.server.open(0, t, out)); // a server's own packet reflected back
        CHECK(p.client.open(0, t, out));
    }
    SUBCASE("too short, counter zero, channel out of range")
    {
        CHECK_FALSE(p.server.open(0, std::vector<u8>(crypto::kSealOverhead - 1), out));
        CHECK_FALSE(p.server.open(0, std::vector<u8>(64), out));
        CHECK_FALSE(p.server.open(static_cast<u8>(crypto::kMaxChannels), p.client.seal(0, plain), out));
    }
    SUBCASE("another session's keys")
    {
        Pair q;
        startPair(q);
        CHECK_FALSE(q.server.open(0, p.client.seal(0, plain), out));
    }
}

TEST_CASE("Crypto: late packets inside the window open once; older ones are dropped")
{
    Pair p;
    startPair(p);
    const auto msg = bytesOf("state");
    std::vector<std::vector<u8>> sent;
    for (size_t i = 0; i < crypto::kReplayWindow + 10; ++i) sent.push_back(p.client.seal(1, msg));

    std::vector<u8> out;
    // Arrive newest first: the last kReplayWindow open, the 10 before them are too old.
    for (size_t i = sent.size(); i-- > 0;)
    {
        const bool inWindow = sent.size() - 1 - i < crypto::kReplayWindow;
        CHECK(p.server.open(1, sent[i], out) == inWindow);
    }
    // Each only once.
    for (size_t i = sent.size() - 5; i < sent.size(); ++i) CHECK_FALSE(p.server.open(1, sent[i], out));
    // Channels keep their own counters: channel 0's first packet still opens.
    CHECK(p.server.open(0, p.client.seal(0, msg), out));
}

TEST_CASE("Crypto: fingerprints and keys as text")
{
    crypto::IdentityKey id;
    REQUIRE(crypto::generateIdentity(id));
    const auto fp = crypto::fingerprint(id.publicKey);
    CHECK(fp.size() == 19);
    CHECK(fp[4] == '-');
    CHECK(fp[14] == '-');
    CHECK(crypto::keyFromHex(crypto::keyToHex(id.publicKey)) == id.publicKey);
    CHECK_FALSE(crypto::keyFromHex("abc"));
    CHECK_FALSE(crypto::keyFromHex(std::string(64, 'g')));
}

TEST_CASE("Crypto: known servers are trusted on first use and a changed key is caught")
{
    const auto dir = std::filesystem::temp_directory_path() / "bq_test_known_servers";
    std::filesystem::remove_all(dir);
    crypto::KnownServers known(dir / "known_servers.txt");
    crypto::IdentityKey a, b;
    REQUIRE(crypto::generateIdentity(a));
    REQUIRE(crypto::generateIdentity(b));

    CHECK(known.check("play.example:27015", a.publicKey, false) == crypto::KnownServers::Result::New);
    CHECK_FALSE(known.find("play.example:27015")); // not remembered when asked not to
    CHECK(known.check("play.example:27015", a.publicKey) == crypto::KnownServers::Result::New);
    CHECK(known.check("play.example:27015", a.publicKey) == crypto::KnownServers::Result::Known);
    CHECK(known.check("play.example:27015", b.publicKey) == crypto::KnownServers::Result::Changed);
    CHECK(known.find("play.example:27015") == a.publicKey); // the first key stays
    CHECK(known.check("play.example:27016", b.publicKey) == crypto::KnownServers::Result::New); // another port, another server
    std::filesystem::remove_all(dir);
}

TEST_CASE("Crypto: the loopback session is encrypted and the client checks the server's key")
{
    constexpr u16 kPort = 27376;
    crypto::IdentityKey id;
    REQUIRE(crypto::generateIdentity(id));
    ServerHost server;
    ServerHostConfig cfg;
    cfg.port = kPort;
    cfg.bindLoopbackOnly = true;
    cfg.identity = id;
    REQUIRE(server.start(cfg));
    CHECK(server.identityKey() == id.publicKey);

    SUBCASE("a trusted key: in, and messages flow both ways")
    {
        ClientConnection client;
        std::optional<crypto::Key> seen;
        client.onCheckServerKey = [&](const crypto::Key& k) -> std::optional<std::string>
        {
            seen = k;
            return std::nullopt;
        };
        REQUIRE(client.connect("127.0.0.1", kPort, ClientHello{kProtocolVersion, 0, "alice"}));
        REQUIRE(pumpUntil(server, {&client}, [&]
        { return client.state() == ConnectionState::Connected; }));
        REQUIRE(seen);
        CHECK(*seen == id.publicKey);
        REQUIRE(client.serverKey());
        CHECK(*client.serverKey() == id.publicKey);
        REQUIRE(server.client(1));
        CHECK(server.client(1)->name == "alice");

        CharacterActionResult probe{true, "hello over the sealed channel"};
        CHECK(client.send(Channel::Control, encode(probe)));
        std::vector<ReceivedMessage> got;
        REQUIRE(pumpUntil(server, {&client}, [&]
        {
            for (auto& m : server.takeMessages()) got.push_back(std::move(m));
            return !got.empty();
        }));
        CHECK(decodeCharacterActionResult(got[0].data)->message == "hello over the sealed channel");

        CHECK(server.send(1, Channel::State, encode(probe), false));
        std::vector<Packet> back;
        REQUIRE(pumpUntil(server, {&client}, [&]
        {
            for (auto& m : client.takeMessages()) back.push_back(std::move(m));
            return !back.empty();
        }));
        CHECK(decodeCharacterActionResult(back[0])->message == "hello over the sealed channel");
        CHECK(server.droppedSealedPackets() == 0);
        CHECK(server.traffic().sealedSent > 0); // the load test reports what encryption adds from these
        CHECK(server.traffic().sealedReceived > 0);
        CHECK(client.droppedSealedPackets() == 0);
        client.disconnect(DisconnectReason::ClientQuit, 0);
    }

    SUBCASE("a refused key: the client stops before saying hello")
    {
        ClientConnection client;
        client.onCheckServerKey = [](const crypto::Key&) -> std::optional<std::string>
        { return "key changed"; };
        REQUIRE(client.connect("127.0.0.1", kPort, ClientHello{kProtocolVersion, 0, "bob"}));
        REQUIRE(pumpUntil(server, {&client}, [&]
        { return client.state() == ConnectionState::Rejected; }));
        REQUIRE(client.rejection());
        CHECK(client.rejection()->reason == DisconnectReason::UntrustedServer);
        CHECK(client.rejection()->message == "key changed");
        CHECK_FALSE(client.serverKey());
        pumpUntil(server, {&client}, []
        { return false; }, 0.3);
        CHECK(server.activeClientCount() == 0);
    }

    SUBCASE("a client of another version still hears why")
    {
        ClientConnection client;
        REQUIRE(client.connect("127.0.0.1", kPort, ClientHello{kProtocolVersion + 1, 0, "new"}));
        REQUIRE(pumpUntil(server, {&client}, [&]
        { return client.state() == ConnectionState::Rejected; }));
        REQUIRE(client.rejection());
        CHECK(client.rejection()->reason == DisconnectReason::VersionMismatch);
    }
    server.shutdown();
}

TEST_CASE("Crypto: an older client's plain hello is answered with a version mismatch")
{
    constexpr u16 kPort = 27377;
    ServerHost server;
    ServerHostConfig cfg;
    cfg.port = kPort;
    cfg.bindLoopbackOnly = true;
    REQUIRE(server.start(cfg));

    // A raw ENet client speaking protocol v28: a plain ClientHello first.
    ENetHost* host = enet_host_create(nullptr, 1, static_cast<size_t>(Channel::Count), 0, 0);
    REQUIRE(host);
    ENetAddress addr{};
    enet_address_set_host_ip(&addr, "127.0.0.1");
    addr.port = kPort;
    ENetPeer* peer = enet_host_connect(host, &addr, static_cast<size_t>(Channel::Count), 0);
    REQUIRE(peer);

    std::optional<ServerReject> reject;
    bool sent = false;
    const auto start = Clock::now();
    while (secondsSince(start) < 3.0 && !reject)
    {
        server.service(secondsSince(start), 0, 1);
        ENetEvent ev;
        while (enet_host_service(host, &ev, 1) > 0)
        {
            if (ev.type == ENET_EVENT_TYPE_CONNECT && !sent)
            {
                const Packet hello = encode(ClientHello{28, 0, "old"});
                enet_peer_send(peer, 0, enet_packet_create(hello.data(), hello.size(), ENET_PACKET_FLAG_RELIABLE));
                sent = true;
            }
            else if (ev.type == ENET_EVENT_TYPE_RECEIVE)
            {
                reject = decodeServerReject({ev.packet->data, ev.packet->dataLength});
                enet_packet_destroy(ev.packet);
            }
        }
    }
    REQUIRE(reject);
    CHECK(reject->reason == DisconnectReason::VersionMismatch);
    CHECK(reject->message.find("v28") != std::string::npos);
    enet_peer_reset(peer);
    enet_host_destroy(host);
    server.shutdown();
}
