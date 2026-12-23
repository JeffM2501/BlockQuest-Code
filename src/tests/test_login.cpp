// Stage 16 milestone 2: Master Server logins (docs/stages/STAGE_16.md, docs/PERSISTENCE.md).
// A GameServer run with AuthMode::Master and real ENet bots; the Master Server is a fake HTTP
// function behind a real MasterClient, so no Python runs here (master_server/tests covers that side).
#include <doctest.h>

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/net/MasterClient.h"
#include "bq/sim/BotClient.h"
#include "bq/sim/GameServer.h"
#include "bq/vfs/AssetSystem.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <thread>

using namespace bq;

namespace
{

constexpr u16 kPort = 27378;

// The Master Server's answers by token.
net::HttpResponse fakeMaster(const net::HttpRequest& req, std::atomic<int>& validations)
{
    net::HttpResponse res;
    res.transportOk = true;
    res.statusCode = 200;
    if (req.url.ends_with("/servers/register"))
    {
        res.body = R"({"serverId":"srv_test"})";
        return res;
    }
    if (!req.url.ends_with("/auth/validate"))
    {
        res.body = "{}";
        return res;
    }
    ++validations;
    const auto token = nlohmann::json::parse(req.body).value("token", "");
    const auto valid = [&](const char* player, const char* name)
    { return nlohmann::json{{"valid", true}, {"playerId", player}, {"displayName", name}, {"expiresAt", 4102444800}}.dump(); };
    if (token == "tok_alice" || token == "tok_alice_laptop") res.body = valid("p_alice", "Alice");
    else if (token == "tok_bob") res.body = valid("p_bob", "Bob");
    else if (token == "tok_old") res.body = R"({"valid":false,"reason":"expired"})";
    else if (token == "tok_banned") res.body = R"({"valid":false,"reason":"banned"})";
    else if (token == "tok_down")
    {
        res.transportOk = false;
        res.statusCode = 0;
        res.error = "connection refused";
    }
    else if (token == "tok_slow")
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        res.body = valid("p_slow", "Slow");
    }
    else res.body = R"({"valid":false,"reason":"invalid"})";
    return res;
}

struct Rig
{
    vfs::AssetSystem assets;
    std::optional<GameContent> content;
    JobSystem jobs;
    std::filesystem::path dir = std::filesystem::temp_directory_path() / "bq_test_login";
    std::atomic<int> validations{0};
    std::unique_ptr<net::MasterClient> master;
    std::unique_ptr<sim::GameServer> server;
    std::vector<std::unique_ptr<sim::BotClient>> bots;
    Clock::time_point start = Clock::now();
    double nextTick = 0.0;
    u64 tick = 0;

    Rig()
    {
        REQUIRE(vfs::initAssetSystem(assets, CommandLine{}));
        std::string err;
        content = loadGameContent(assets.vfs, &err);
        REQUIRE_MESSAGE(content, err);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    ~Rig()
    {
        stopServer();
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    void startServer(sim::AuthMode auth, u32 maxCharacters = 4, double loginTimeout = 10.0, bool limitLoopback = false)
    {
        net::MasterServerConfig mc;
        mc.url = "http://master.test";
        mc.serverSecret = "secret";
        mc.port = kPort;
        mc.heartbeatSeconds = 300.0;
        master = std::make_unique<net::MasterClient>(mc, [this](const net::HttpRequest& r)
        { return fakeMaster(r, validations); });
        master->start();

        sim::GameServerConfig cfg;
        cfg.host.port = kPort;
        cfg.host.bindLoopbackOnly = true;
        cfg.host.contentHash = content->contentHash;
        cfg.host.tickRate = 20;
        cfg.allowDebugSpawn = true;
        cfg.dataDir = dir;
        cfg.auth = auth;
        cfg.master = master.get();
        cfg.maxCharacters = maxCharacters;
        cfg.loginTimeoutSeconds = loginTimeout;
        cfg.host.limitLoopback = limitLoopback; // milestone 11
        cfg.host.maxPerAddress = cfg.host.connectsPerMinute = 0;
        server = std::make_unique<sim::GameServer>(*content, 1337, jobs, cfg);
        REQUIRE(server->start());
    }
    void stopServer()
    {
        bots.clear();
        if (server) server->shutdown();
        server.reset();
        if (master) master->shutdown();
        master.reset();
    }
    sim::BotClient& bot(const char* name, std::string token)
    {
        sim::BotConfig b;
        b.port = kPort;
        b.name = name;
        b.contentHash = content->contentHash;
        b.streamRadius = 2;
        b.stationary = true;
        b.spawn = {6.5f, 6.5f};
        b.sessionToken = std::move(token);
        bots.push_back(std::make_unique<sim::BotClient>(b));
        REQUIRE(bots.back()->start());
        return *bots.back();
    }
    void drop(sim::BotClient& b)
    {
        std::erase_if(bots, [&](const auto& p)
        { return p.get() == &b; });
        pumpUntil(0.3, []
        { return false; });
    }
    bool pumpUntil(double timeout, const std::function<bool()>& done)
    {
        const double until = secondsSince(start) + timeout;
        while (secondsSince(start) < until)
        {
            const double now = secondsSince(start);
            server->service(now, tick);
            if (now >= nextTick)
            {
                server->tick(tick++, now);
                nextTick = now + 0.05;
            }
            for (auto& b : bots) b->update(now);
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
    // Connects `b` and returns its refusal (nullopt: it got in).
    std::optional<net::ServerReject> outcome(sim::BotClient& b)
    {
        REQUIRE(pumpUntil(8.0, [&]
        { return b.connected() || b.state() == net::ConnectionState::Rejected; }));
        if (b.connected()) // how long it took, for the load test (milestone 13)
        {
            const auto s = b.stats();
            CHECK((s.lobbyAfter > 0.0) == !b.config().sessionToken.empty()); // key file servers have no lobby
            CHECK(s.welcomeAfter >= s.lobbyAfter);
            return std::nullopt;
        }
        REQUIRE(b.rejection());
        return b.rejection();
    }
};

} // namespace

TEST_CASE("Login: a Master Server token lets a player in; bad ones are refused with a reason")
{
    Rig rig;
    rig.startServer(sim::AuthMode::Master);

    SUBCASE("a good token")
    {
        auto& alice = rig.bot("Alice", "tok_alice");
        CHECK_FALSE(rig.outcome(alice));
        CHECK(rig.validations == 1);
        CHECK(rig.server->playerCount() == 1);
    }
    SUBCASE("no token: refused without asking")
    {
        auto& b = rig.bot("Nobody", "");
        const auto r = rig.outcome(b);
        REQUIRE(r);
        CHECK(r->reason == net::DisconnectReason::AuthFailed);
        CHECK(r->message.find("sign in") != std::string::npos);
        CHECK(rig.validations == 0);
    }
    SUBCASE("an unknown token")
    {
        const auto r = rig.outcome(rig.bot("Faker", "tok_forged"));
        REQUIRE(r);
        CHECK(r->reason == net::DisconnectReason::AuthFailed);
    }
    SUBCASE("an expired token")
    {
        const auto r = rig.outcome(rig.bot("Late", "tok_old"));
        REQUIRE(r);
        CHECK(r->reason == net::DisconnectReason::TokenExpired);
    }
    SUBCASE("a banned account")
    {
        const auto r = rig.outcome(rig.bot("Banned", "tok_banned"));
        REQUIRE(r);
        CHECK(r->reason == net::DisconnectReason::AuthFailed);
    }
    SUBCASE("the login service is down")
    {
        const auto r = rig.outcome(rig.bot("Unlucky", "tok_down"));
        REQUIRE(r);
        CHECK(r->reason == net::DisconnectReason::AuthFailed);
        CHECK(r->message.find("couldn't be reached") != std::string::npos);
    }
    CHECK(rig.server->playerCount() <= 1);
}

TEST_CASE("Login: characters belong to the Master Server player, up to the server's limit")
{
    Rig rig;
    rig.startServer(sim::AuthMode::Master, 2);

    auto& alice = rig.bot("Alice", "tok_alice");
    REQUIRE_FALSE(rig.outcome(alice));

    // Bob can't play Alice's character; Alice can't be in twice.
    {
        const auto r = rig.outcome(rig.bot("Alice", "tok_bob"));
        REQUIRE(r);
        CHECK(r->reason == net::DisconnectReason::NameTaken);
        const auto twice = rig.outcome(rig.bot("Alice", "tok_alice_laptop"));
        REQUIRE(twice);
        CHECK(twice->reason == net::DisconnectReason::AlreadyOnline);
    }
    rig.drop(alice);

    // Another session of the same player plays the same character.
    auto& laptop = rig.bot("Alice", "tok_alice_laptop");
    CHECK_FALSE(rig.outcome(laptop));
    rig.drop(laptop);

    // A second character fits; a third doesn't.
    auto& second = rig.bot("Alicia", "tok_alice");
    CHECK_FALSE(rig.outcome(second));
    rig.drop(second);
    {
        const auto r = rig.outcome(rig.bot("Alyce", "tok_alice"));
        REQUIRE(r);
        CHECK(r->reason == net::DisconnectReason::CharacterLimit);
    }
    // Bob still has room.
    CHECK_FALSE(rig.outcome(rig.bot("Bob", "tok_bob")));

    // After a restart in key mode, a key file can't take a Master Server player's character.
    rig.stopServer();
    rig.startServer(sim::AuthMode::Key);
    {
        const auto r = rig.outcome(rig.bot("Alice", ""));
        REQUIRE(r);
        CHECK(r->reason == net::DisconnectReason::NameTaken);
    }
    CHECK_FALSE(rig.outcome(rig.bot("Keyholder", ""))); // key mode still works for new names
}

TEST_CASE("Login: a login service that doesn't answer in time is a refusal, not a hang")
{
    Rig rig;
    rig.startServer(sim::AuthMode::Master, 4, 0.5);
    auto& slow = rig.bot("Slow", "tok_slow");
    const auto r = rig.outcome(slow);
    REQUIRE(r);
    CHECK(r->reason == net::DisconnectReason::AuthFailed);
    CHECK(r->message.find("in time") != std::string::npos);
    // The answer arrives later and is ignored: nobody is let in.
    rig.pumpUntil(1.5, []
    { return false; });
    CHECK(rig.server->playerCount() == 0);
}

TEST_CASE("Login: failed sign-ins shut an address out for a while, without asking the Master Server (milestone 11)")
{
    Rig rig;
    rig.startServer(sim::AuthMode::Master, 4, 10.0, true);
    const auto reasonOf = [&](const char* token)
    {
        sim::BotClient& b = rig.bot("Mira", token);
        const auto r = rig.outcome(b);
        const auto reason = r ? r->reason : net::DisconnectReason::Unknown;
        rig.drop(b);
        return reason;
    };
    CHECK(reasonOf("tok_banned") == net::DisconnectReason::AuthFailed); // a banned account isn't a guess
    for (int i = 0; i < 5; ++i) CHECK(reasonOf(i % 2 ? "tok_old" : "tok_wrong") != net::DisconnectReason::TooManyRequests);
    const int asked = rig.validations;
    CHECK(asked == 6);
    CHECK(reasonOf("tok_wrong") == net::DisconnectReason::TooManyRequests);
    CHECK(reasonOf("tok_alice") == net::DisconnectReason::TooManyRequests);
    CHECK(rig.validations == asked);
    rig.start -= std::chrono::seconds(301);
    CHECK(reasonOf("tok_old") == net::DisconnectReason::TokenExpired); // asked again
    CHECK(rig.validations == asked + 1);
}

TEST_CASE("Login: the hello carries the session token, within its length")
{
    net::ClientHello h;
    h.playerName = "Alice";
    h.sessionToken = std::string(64, 'a');
    const auto back = net::decodeClientHello(net::encode(h));
    REQUIRE(back);
    CHECK(back->sessionToken == h.sessionToken);

    h.sessionToken = std::string(net::kMaxSessionTokenLength + 10, 'b'); // cut to the limit when sent
    const auto cut = net::decodeClientHello(net::encode(h));
    REQUIRE(cut);
    CHECK(cut->sessionToken.size() == net::kMaxSessionTokenLength);
    CHECK(net::nameOf(net::DisconnectReason::CharacterLimit) == std::string("CharacterLimit"));
}
