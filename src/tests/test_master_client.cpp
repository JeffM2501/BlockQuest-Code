#include <doctest.h>

#include "bq/core/VersionNumber.h"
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

TEST_CASE("MasterClient API: signing in with a login code, and the listed server key")
{
    // Stage 16 milestone 5: start, then poll until the browser sign-in is done.
    int polls = 0;
    std::string lastBody;
    auto fakeHttp = [&](const HttpRequest& req) -> HttpResponse
    {
        HttpResponse res;
        res.transportOk = true;
        res.statusCode = 200;
        lastBody = req.body;
        if (req.url == "http://m.test/auth/login/start")
        {
            const json j = json::parse(req.body);
            if (j.value("provider", "") == "discord")
            {
                res.statusCode = 429;
                return res;
            }
            if (j.value("provider", "") != "github")
            {
                res.statusCode = 404;
                return res;
            }
            res.body = R"({"code":"c0de1234","userCode":"K7QX-2M4P","pollKey":"secretpollkey_abcdefgh","url":"http://m.test/auth/github/start?login=c0de1234","expiresAt":4102444800,"pollSeconds":2})";
            return res;
        }
        if (req.url == "http://m.test/auth/login/poll")
        {
            const json j = json::parse(req.body);
            if (j.value("code", "") != "c0de1234" || j.value("pollKey", "") != "secretpollkey_abcdefgh")
            {
                res.statusCode = 404;
                return res;
            }
            ++polls;
            res.body = polls < 3 ? R"({"status":"pending"})" :
                                   R"({"status":"done","token":"tok_1","playerId":"p_1","displayName":"Hero","expiresAt":4102444800})";
            return res;
        }
        if (req.url == "http://m.test/servers")
        {
            res.body = R"({"servers":[{"id":"s","name":"S","host":"h","port":1,"publicKey":")" + std::string(64, 'a') + R"("}]})";
            return res;
        }
        res.statusCode = 404;
        return res;
    };

    const auto none = masterLoginStart("http://m.test", "google", fakeHttp);
    CHECK_FALSE(none.ok);
    CHECK(none.error.find("isn't available") != std::string::npos);

    const auto start = masterLoginStart("http://m.test/", "github", fakeHttp);
    REQUIRE(start.ok);
    CHECK(start.url == "http://m.test/auth/github/start?login=c0de1234");
    CHECK(start.url.find(start.pollKey) == std::string::npos);
    CHECK(start.pollSeconds == 2);
    CHECK(start.userCode == "K7QX-2M4P");
    CHECK(masterLoginStart("http://m.test", "discord", fakeHttp).error.find("Wait a minute") != std::string::npos);

    MasterLoginPoll r;
    for (int i = 0; i < 5; ++i)
    {
        r = masterLoginPoll("http://m.test", start.code, start.pollKey, fakeHttp);
        if (r.state != MasterLoginState::Pending) break;
    }
    REQUIRE(r.state == MasterLoginState::Done);
    CHECK(polls == 3);
    CHECK(r.login.token == "tok_1");
    CHECK(r.login.displayName == "Hero");

    const auto wrong = masterLoginPoll("http://m.test", start.code, "not_the_key_at_all", fakeHttp);
    CHECK(wrong.state == MasterLoginState::Error);
    CHECK_FALSE(wrong.login.error.empty());

    const auto list = fetchMasterServers("http://m.test", fakeHttp);
    REQUIRE(list.ok);
    REQUIRE(list.servers.size() == 1);
    CHECK(list.servers[0].publicKey == std::string(64, 'a'));
}

TEST_CASE("MasterClient: registering sends the server's identity key")
{
    std::mutex mu;
    std::string registerBody;
    auto fakeHttp = [&](const HttpRequest& req) -> HttpResponse
    {
        HttpResponse res;
        res.transportOk = true;
        res.statusCode = 200;
        res.body = "{}";
        if (req.url.ends_with("/servers/register"))
        {
            std::lock_guard<std::mutex> lock(mu);
            registerBody = req.body;
            res.body = R"({"ok":true,"serverId":"srv_k","maxCharacters":4})";
        }
        return res;
    };
    MasterServerConfig cfg;
    cfg.url = "http://m.test";
    cfg.serverSecret = "s";
    cfg.publicKey = std::string(64, 'b');
    cfg.heartbeatSeconds = 300.0;
    MasterClient client(cfg, fakeHttp);
    client.start(1);
    for (int i = 0; i < 200 && client.serverId().empty(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    client.shutdown();
    std::lock_guard<std::mutex> lock(mu);
    REQUIRE_FALSE(registerBody.empty());
    CHECK(json::parse(registerBody).value("public_key", "") == std::string(64, 'b'));
}

TEST_CASE("Updates: version numbers are read and compared as numbers")
{
    // Stage 17 milestone 11.
    CHECK(parseVersion("0.17.0") == VersionNumber{0, 17, 0});
    for (const char* bad : {"", "1", "1.2", "1.2.", "1.2.3.4", "1.2.3 ", " 1.2.3", "v1.2.3", "1.-2.3", "1..3", "1.2.3-beta", "1.2.99999999999"})
    {
        CAPTURE(bad);
        CHECK_FALSE(parseVersion(bad));
        CHECK_FALSE(laterVersion(bad, "0.0.1"));
        CHECK_FALSE(laterVersion("9.9.9", bad));
    }
    CHECK(laterVersion("0.18.0", "0.17.9"));
    CHECK(laterVersion("0.17.10", "0.17.9")); // not as texts
    CHECK(laterVersion("1.0.0", "0.99.99"));
    CHECK_FALSE(laterVersion("0.17.0", "0.17.0"));
    CHECK_FALSE(laterVersion("0.16.9", "0.17.0"));
}

TEST_CASE("Updates: the newest version from the Master Server, and nothing from a bad answer")
{
    HttpResponse answer;
    std::string asked;
    auto fakeHttp = [&](const HttpRequest& req) -> HttpResponse
    {
        asked = req.method + " " + req.url;
        return answer;
    };
    const auto say = [&](const json& j)
    {
        answer = {};
        answer.transportOk = true;
        answer.statusCode = 200;
        answer.body = j.dump();
        return fetchLatestRelease("http://m.test/", fakeHttp);
    };
    const auto r = say({{"version", "0.18.0"}, {"page", "https://example.com/v0.18.0"}, {"notes", "Boats."}, {"publishedAt", 1}});
    REQUIRE(r);
    CHECK(asked == "GET http://m.test/client/latest");
    CHECK(r->version == "0.18.0");
    CHECK(r->page == "https://example.com/v0.18.0");
    CHECK(r->notes == "Boats.");

    // A click opens the page: only web pages, never a file or a program.
    for (const char* page : {"", "http://example.com", "file:///C:/Windows/System32/calc.exe", "C:\\Windows\\System32\\calc.exe", "https://example.com/a b", "https://example.com/\"x"})
    {
        CAPTURE(page);
        CHECK_FALSE(say({{"version", "0.18.0"}, {"page", page}}));
    }
    CHECK_FALSE(say({{"version", "soon"}, {"page", "https://example.com"}}));
    CHECK_FALSE(say({{"version", 18}, {"page", "https://example.com"}}));
    CHECK_FALSE(say(json::array()));

    // Far too long notes are cut between letters, not through one.
    std::string notes = "x";
    for (int i = 0; i < 2000; ++i) notes += "\xC3\xA9";
    const auto cut = say({{"version", "0.18.0"}, {"page", "https://example.com"}, {"notes", notes}});
    REQUIRE(cut);
    CHECK(cut->notes.size() == 2399);

    answer = {}; // no answer at all
    answer.error = "timed out";
    CHECK_FALSE(fetchLatestRelease("http://m.test", fakeHttp));
    answer.transportOk = true;
    answer.statusCode = 404; // nothing published, or an older Master Server
    CHECK_FALSE(fetchLatestRelease("http://m.test", fakeHttp));
    answer.statusCode = 200;
    answer.body = "<html>";
    CHECK_FALSE(fetchLatestRelease("http://m.test", fakeHttp));
}

TEST_CASE("Updates: a server says what it runs, and the list tells who can't join it")
{
    std::mutex mu;
    json registered;
    auto fakeHttp = [&](const HttpRequest& req) -> HttpResponse
    {
        HttpResponse res;
        res.transportOk = true;
        res.statusCode = 200;
        res.body = "{}";
        if (req.url.ends_with("/servers/register"))
        {
            std::lock_guard<std::mutex> lock(mu);
            registered = json::parse(req.body);
            res.body = R"({"ok":true,"serverId":"srv_v","maxCharacters":4})";
        }
        else if (req.method == "GET")
            res.body = R"({"servers":[
                {"id":"same","version":"0.17.0","protocol":38,"contentHash":"00ab00cd00ef0011"},
                {"id":"protocol","version":"0.18.0","protocol":39,"contentHash":"00ab00cd00ef0011"},
                {"id":"content","version":"0.17.0","protocol":38,"contentHash":"00ab00cd00ef0012"},
                {"id":"old"},
                {"id":"odd","version":"<b>","protocol":-1,"contentHash":"12xy"}]})";
        return res;
    };
    MasterServerConfig cfg;
    cfg.url = "http://m.test";
    cfg.serverSecret = "s";
    cfg.version = "0.17.0";
    cfg.protocolVersion = 38;
    cfg.contentHash = 0x00ab00cd00ef0011ull;
    cfg.heartbeatSeconds = 300.0;
    {
        MasterClient client(cfg, fakeHttp);
        client.start(1);
        for (int i = 0; i < 200 && client.serverId().empty(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        client.shutdown();
    }
    CHECK(registered.value("version", "") == "0.17.0");
    CHECK(registered.value("protocol", 0) == 38);
    CHECK(registered.value("content_hash", "") == "00ab00cd00ef0011"); // all 16 digits

    const auto list = fetchMasterServers("http://m.test", fakeHttp);
    REQUIRE(list.ok);
    REQUIRE(list.servers.size() == 5);
    const auto other = [&](size_t i)
    { return runsOtherVersion(list.servers[i], cfg.protocolVersion, cfg.contentHash); };
    CHECK_FALSE(other(0));
    CHECK(other(1));
    CHECK(list.servers[1].version == "0.18.0");
    CHECK(other(2));
    CHECK_FALSE(other(3)); // it doesn't say: it can be tried
    CHECK_FALSE(other(4));
    CHECK(list.servers[4].version.empty());
}
