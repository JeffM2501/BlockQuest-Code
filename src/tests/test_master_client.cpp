#include <doctest.h>

#include "bq/net/HttpClient.h"
#include "bq/net/MasterClient.h"

#include <atomic>
#include <chrono>
#include <mutex>
#include <nlohmann/json.hpp>
#include <thread>
#include <vector>

using namespace bq;
using namespace bq::net;
using json = nlohmann::json;

TEST_CASE("HttpClient: parseUrl handles http, https, ports, and errors")
{
    ParsedUrl u;
    std::string err;

    REQUIRE(parseUrl("http://127.0.0.1:8080/servers", u, &err));
    CHECK_FALSE(u.https);
    CHECK(u.host == "127.0.0.1");
    CHECK(u.port == 8080);
    CHECK(u.path == "/servers");

    REQUIRE(parseUrl("https://auth.example.com", u, &err));
    CHECK(u.https);
    CHECK(u.host == "auth.example.com");
    CHECK(u.port == 443);
    CHECK(u.path == "/");

    REQUIRE(parseUrl("https://auth.example.com:8443/auth/validate", u, &err));
    CHECK(u.https);
    CHECK(u.host == "auth.example.com");
    CHECK(u.port == 8443);
    CHECK(u.path == "/auth/validate");

    CHECK_FALSE(parseUrl("ftp://example.com", u, &err));
    CHECK_FALSE(parseUrl("http://", u, &err));
    CHECK_FALSE(parseUrl("http://localhost:99999/x", u, &err));
}

TEST_CASE("MasterClient: defaults maxCharacters to 4")
{
    MasterServerConfig cfg;
    CHECK(cfg.maxCharacters == 4);
    CHECK(cfg.port == 27015);
}

TEST_CASE("MasterClient: register, validate async, and unregister cleanly")
{
    std::mutex mu;
    std::vector<HttpRequest> seen;

    auto fakeHttp = [&](const HttpRequest& req) -> HttpResponse
    {
        {
            std::lock_guard<std::mutex> lock(mu);
            seen.push_back(req);
        }
        HttpResponse res;
        res.transportOk = true;
        res.statusCode = 200;

        if (req.method == "POST" && req.url == "http://127.0.0.1:8080/servers/register")
        {
            res.body = R"({"ok":true,"serverId":"srv_test","maxCharacters":4})";
            return res;
        }
        if (req.method == "POST" && req.url == "http://127.0.0.1:8080/auth/validate")
        {
            const json j = json::parse(req.body);
            if (j.value("token", "") == "good_tok")
                res.body = R"({"valid":true,"playerId":"p_123","displayName":"Alice","expiresAt":9999999999})";
            else
                res.body = R"({"valid":false})";
            return res;
        }
        if (req.method == "DELETE" && req.url == "http://127.0.0.1:8080/servers/srv_test")
        {
            res.body = R"({"ok":true})";
            return res;
        }
        res.statusCode = 404;
        return res;
    };

    MasterServerConfig cfg;
    cfg.url = "http://127.0.0.1:8080/"; // trailing slash should be trimmed
    cfg.serverSecret = "bqs_secret";
    cfg.serverName = "Test Realm";
    cfg.publicHost = "127.0.0.1";
    cfg.port = 27015;
    cfg.region = "US-West";
    cfg.maxPlayers = 64;
    cfg.maxCharacters = 4;
    cfg.heartbeatSeconds = 60.0;

    MasterClient client(cfg, fakeHttp);
    client.start(2);

    const u64 idGood = client.validateTokenAsync("good_tok");
    const u64 idBad = client.validateTokenAsync("bad_tok");

    std::vector<TokenValidationResult> results;
    for (int i = 0; i < 200 && results.size() < 2; ++i)
    {
        auto batch = client.takeValidationResults();
        results.insert(results.end(), batch.begin(), batch.end());
        if (results.size() < 2) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    REQUIRE(results.size() == 2);
    CHECK(client.isRegistered());
    CHECK(client.serverId() == "srv_test");

    bool sawGood = false, sawBad = false;
    for (const auto& r : results)
    {
        if (r.requestId == idGood)
        {
            sawGood = true;
            CHECK(r.valid);
            CHECK(r.playerId == "p_123");
            CHECK(r.displayName == "Alice");
            CHECK(r.error.empty());
        }
        else if (r.requestId == idBad)
        {
            sawBad = true;
            CHECK_FALSE(r.valid);
            CHECK(r.error.empty());
        }
    }
    CHECK(sawGood);
    CHECK(sawBad);

    client.shutdown();
    CHECK_FALSE(client.isRegistered());

    std::lock_guard<std::mutex> lock(mu);
    REQUIRE(seen.size() >= 4);
    CHECK(seen.front().url == "http://127.0.0.1:8080/servers/register");
    CHECK(seen.front().bearerToken == "bqs_secret");
    const json regBody = json::parse(seen.front().body);
    CHECK(regBody["max_characters"] == 4);
    CHECK(regBody["online_players"] == 2);
    CHECK(seen.back().method == "DELETE");
    CHECK(seen.back().url == "http://127.0.0.1:8080/servers/srv_test");
}

TEST_CASE("MasterClient API: fetchProviders, fetchServers, devLogin, logout")
{
    auto fakeHttp = [](const HttpRequest& req) -> HttpResponse
    {
        HttpResponse res;
        res.transportOk = true;
        res.statusCode = 200;
        if (req.method == "GET" && req.url == "http://127.0.0.1:8080/auth/providers")
        {
            res.body = R"({"providers":["google","github","dev"]})";
            return res;
        }
        if (req.method == "GET" && req.url == "http://127.0.0.1:8080/servers")
        {
            res.body = R"({"servers":[{"id":"srv_1","name":"Official","host":"play.example.com","port":27015,"region":"US-West","players":5,"maxPlayers":128,"maxCharacters":4,"status":"Online"}]})";
            return res;
        }
        if (req.method == "POST" && req.url == "http://127.0.0.1:8080/auth/dev/login")
        {
            res.body = R"({"token":"tok_abc","playerId":"p_xyz","displayName":"Hero","expiresAt":9999999999})";
            return res;
        }
        if (req.method == "POST" && req.url == "http://127.0.0.1:8080/auth/logout")
        {
            res.body = req.bearerToken == "tok_abc" ? R"({"ok":true})" : R"({"ok":false})";
            return res;
        }
        res.statusCode = 404;
        return res;
    };

    const auto providers = fetchAuthProviders("http://127.0.0.1:8080/", fakeHttp);
    REQUIRE(providers.size() == 3);
    CHECK(providers[0] == "google");
    CHECK(providers[1] == "github");

    const auto list = fetchMasterServers("http://127.0.0.1:8080", fakeHttp);
    REQUIRE(list.ok);
    REQUIRE(list.servers.size() == 1);
    CHECK(list.servers[0].name == "Official");
    CHECK(list.servers[0].maxCharacters == 4);
    CHECK(list.servers[0].players == 5);

    const auto login = masterDevLogin("http://127.0.0.1:8080", "u1", "Hero", fakeHttp);
    REQUIRE(login.ok);
    CHECK(login.token == "tok_abc");
    CHECK(login.playerId == "p_xyz");

    CHECK(masterLogout("http://127.0.0.1:8080", login.token, fakeHttp));
}
