// Stage 16 milestone 11 (docs/MODERATION.md#limits): how often an address may connect, which names
// nobody may take, and the shipped word list. test_login.cpp covers failed sign-ins and
// test_moderation.cpp actions.
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/game/GameContent.h"
#include "bq/net/AddressLimits.h"
#include "bq/net/ClientConnection.h"
#include "bq/net/ServerHost.h"
#include "bq/vfs/AssetSystem.h"

#include <functional>
#include <memory>
#include <thread>

using namespace bq;
using namespace bq::net;

namespace
{

constexpr u16 kPort = 27386;

struct Net
{
    ServerHost server;
    std::vector<std::unique_ptr<ClientConnection>> clients;
    double skip = 0.0; // added to the server's clock
    Clock::time_point start = Clock::now();

    explicit Net(u32 perAddress, u32 perMinute, bool limitLoopback = true)
    {
        ServerHostConfig cfg;
        cfg.port = kPort;
        cfg.maxPlayers = 32;
        cfg.bindLoopbackOnly = true;
        cfg.maxPerAddress = perAddress;
        cfg.connectsPerMinute = perMinute;
        cfg.limitLoopback = limitLoopback;
        REQUIRE(server.start(cfg));
    }
    bool pump(double timeout, const std::function<bool()>& done)
    {
        const auto t0 = Clock::now();
        while (secondsSince(t0) < timeout)
        {
            server.service(secondsSince(start) + skip, 0);
            for (auto& c : clients) c->service(0);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
    ClientConnection& connect()
    {
        clients.push_back(std::make_unique<ClientConnection>());
        ClientConnection& c = *clients.back();
        REQUIRE(c.connect("127.0.0.1", kPort, ClientHello{kProtocolVersion, 0, "x"}));
        REQUIRE(pump(5.0, [&]
        { return c.state() == ConnectionState::Connected || c.state() == ConnectionState::Rejected; }));
        return c;
    }
    bool in() { return connect().state() == ConnectionState::Connected; }
    void leaveAll()
    {
        for (auto& c : clients) c->disconnect(DisconnectReason::ClientQuit, 0);
        clients.clear();
        REQUIRE(pump(5.0, [&]
        { return server.peerCount() == 0; }));
    }
};

} // namespace

TEST_CASE("Limits: a rate window counts per key, forgets, and can be off (Stage 16 milestone 11)")
{
    RateWindow w(3, 60.0);
    for (double t : {0.0, 10.0, 20.0})
    {
        CHECK_FALSE(w.full("a", t));
        w.add("a", t);
    }
    CHECK(w.full("a", 59.0));
    CHECK_FALSE(w.full("b", 59.0));
    CHECK_FALSE(w.full("a", 60.5)); // the first is a minute old
    w.add("a", 60.5);
    CHECK(w.full("a", 61.0));
    w.clear("a");
    CHECK_FALSE(w.full("a", 61.0));
    for (int i = 0; i < 100; ++i) w.add(std::to_string(i), 100.0);
    w.add("late", 200.0); // old keys don't pile up
    CHECK(w.keys() == 1);
    RateWindow off(0, 60.0);
    for (int i = 0; i < 100; ++i) off.add("a", 1.0);
    CHECK_FALSE(off.full("a", 1.0));
    CHECK(isLoopback("127.0.0.1"));
    CHECK_FALSE(isLoopback("12.70.0.1"));
}

TEST_CASE("Limits: an address has a few connections at once (Stage 16 milestone 11)")
{
    Net n(2, 0);
    CHECK(n.in());
    CHECK(n.in());
    ClientConnection& third = n.connect();
    REQUIRE(third.state() == ConnectionState::Rejected);
    REQUIRE(third.rejection());
    CHECK(third.rejection()->reason == DisconnectReason::TooManyRequests);
    CHECK(third.rejection()->message.find("Too many connections") == 0);
    CHECK(n.server.activeClientCount() == 2);
    n.leaveAll(); // room again
    CHECK(n.in());
}

TEST_CASE("Limits: an address connects so often a minute, refused tries not counted (Stage 16 milestone 11)")
{
    Net n(0, 3);
    for (int i = 0; i < 3; ++i) CHECK(n.in());
    for (int i = 0; i < 3; ++i)
    {
        ClientConnection& c = n.connect();
        REQUIRE(c.rejection());
        CHECK(c.rejection()->reason == DisconnectReason::TooManyRequests);
    }
    n.leaveAll();
    n.skip = 61.0;
    CHECK(n.in());
}

TEST_CASE("Limits: this machine's own address is free unless asked (Stage 16 milestone 11)")
{
    Net n(1, 1, false);
    for (int i = 0; i < 6; ++i) CHECK(n.in());
}

TEST_CASE("Names: words are found through digits, spaces and long letters, and harmless names pass (Stage 16 milestone 11)")
{
    NameRules r;
    r.addBlocked("# a comment\r\nRude\r\n\n  *awful*  \n");
    CHECK(r.blockedCount() == 2);
    for (const char* bad : {"Rude", "rude Bob", "Bob-Rude", "R u d e", "Rud3", "Ruuuude", "Rude99", "Unawfully", "Aw Ful"}) CHECK_MESSAGE(r.blocked(bad), bad);
    for (const char* good : {"Prudence", "Rudeus", "Ru", "Bob", ""}) CHECK_MESSAGE(!r.blocked(good), good);

    r.reserve("The Sun King");
    for (const char* bad : {"The Sun King", "the sun-king", "GM", "gm bob", "GMBob", "G M", "Admin", "4dmin", "AdminJoe", "Bob the Admin", "Moderator1", "Server"}) CHECK_MESSAGE(r.reserved(bad), bad);
    for (const char* good : {"Sun King", "Gmork", "Modred", "Badminton Bob", "Steward"}) CHECK_MESSAGE(!r.reserved(good), good);
}

TEST_CASE("Names: the shipped list and the NPCs' names (Stage 16 milestone 11)")
{
    vfs::AssetSystem assets;
    REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
    std::string err;
    const auto content = loadGameContent(assets.vfs, &err);
    REQUIRE_MESSAGE(content, err);
    CHECK(content->names.blockedCount() > 50);
    CHECK(content->names.reserved("Banker"));
    CHECK(content->names.reserved("The Pale Matron"));
    CHECK(content->names.blocked("Sh1t"));
    // Real and likely names a careless list would refuse.
    for (const char* good : {"Mira", "Cassandra", "Dickens", "Yoshito", "Nazir", "Scunthorpe", "Therapist", "Analise", "Essex", "Titus", "Isis", "Assassin", "Hancock", "Raccoon",
             "Matsushita", "Pornchai", "Grape", "Adventurer", "Observer", "Bot 12"})
    {
        CHECK_MESSAGE(!content->names.blocked(good), good);
        CHECK_MESSAGE(!content->names.reserved(good), good);
    }
}
