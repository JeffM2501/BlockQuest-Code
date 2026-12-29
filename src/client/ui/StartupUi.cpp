// Startup menus: Login -> Server Select -> Character Select -> Create Character
// (assets/ui/screens/{login,server_select,character_select,character_create}.json).
// Signed in through the Master Server, the character list is the server's character lobby (Stage 16
// milestone 4, docs/PERSISTENCE.md#the-character-lobby). Without a sign-in (key-mode servers) it is
// a local list: the hello's name is the character.
#include "ClientApp.h"

#include "bq/core/Crash.h"
#include "bq/core/Log.h"
#include "bq/core/Version.h"
#include "bq/core/VersionNumber.h"
#include "bq/net/ItemMessages.h"
#include "bq/net/MasterClient.h"
#include "ui/UiHelpers.h"

#include <nlohmann/json.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <thread>

namespace bq::client
{

namespace
{

std::filesystem::path startupPrefsFile(const std::filesystem::path& cacheRoot)
{
    return cacheRoot / "client" / "startup.json";
}

std::filesystem::path charactersFile(const std::filesystem::path& cacheRoot)
{
    return cacheRoot / "client" / "characters.json";
}

std::filesystem::path serversFile(const std::filesystem::path& cacheRoot)
{
    return cacheRoot / "client" / "servers.json";
}

// Stage 16 milestone 5: the Master Server session, kept for its 30 days so the next start skips
// the login. Logging out deletes it.
std::filesystem::path sessionFile(const std::filesystem::path& cacheRoot)
{
    return cacheRoot / "client" / "identity" / "session.json";
}

const char* providerLabel(const std::string& provider)
{
    if (provider == "google") return "Sign in with Google";
    if (provider == "github") return "Sign in with GitHub";
    if (provider == "discord") return "Sign in with Discord";
    if (provider == "dev") return "Sign in (development)";
    return "Sign in";
}

std::string providerName(const std::string& provider)
{
    if (provider == "google") return "Google";
    if (provider == "github") return "GitHub";
    if (provider == "discord") return "Discord";
    return "the Master Server";
}

std::string trim(std::string s)
{
    auto notSpace = [](unsigned char c) { return !std::isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), notSpace));
    s.erase(std::find_if(s.rbegin(), s.rend(), notSpace).base(), s.end());
    return s;
}

std::string serverKey(const ServerEntry& s)
{
    return std::format("{}:{}", s.host, s.port);
}

bool parseHostPort(const std::string& input, std::string& outHost, u16& outPort, u16 defaultPort)
{
    std::string s = trim(input);
    if (s.empty()) return false;
    outHost = s;
    outPort = defaultPort;
    const auto colon = s.rfind(':');
    if (colon != std::string::npos)
    {
        outHost = trim(s.substr(0, colon));
        if (outHost.empty()) return false;
        unsigned p = 0;
        const char* begin = s.data() + colon + 1;
        const char* end = s.data() + s.size();
        const auto res = std::from_chars(begin, end, p);
        if (res.ec != std::errc{} || res.ptr != end || p == 0 || p > 65535) return false;
        outPort = static_cast<u16>(p);
    }
    return true;
}

// Local auth stub: accepts any non-empty username until an auth backend exists.
LoginResult stubAuthenticate(const LoginRequest& req)
{
    LoginResult r;
    const std::string user = trim(req.username);
    if (user.empty())
    {
        r.error = "Please enter an account name.";
        return r;
    }
    if (user.size() > 64)
    {
        r.error = "Account name is too long (max 64 characters).";
        return r;
    }
    r.ok = true;
    r.accountId = user;
    r.sessionToken.clear();
    return r;
}

// Local character name validation matching Protocol.h limits.
bool validCharacterName(const std::string& name, std::string& err)
{
    if (name.empty())
    {
        err = "Enter a character name.";
        return false;
    }
    if (name.size() > net::kMaxPlayerNameLength)
    {
        err = std::format("Name is too long (max {} characters).", net::kMaxPlayerNameLength);
        return false;
    }
    for (unsigned char c : name)
    {
        if (c < 32 || c == 127)
        {
            err = "Name contains invalid characters.";
            return false;
        }
    }
    return true;
}

void saveStartupPrefs(const std::filesystem::path& cacheRoot, const StartupState& s)
{
    nlohmann::json j;
    j["remember_account"] = s.rememberAccount;
    if (s.rememberAccount && !s.username.empty()) j["username"] = s.username;
    if (!s.directHost.empty()) j["direct_host"] = s.directHost;
    const auto path = startupPrefsFile(cacheRoot);
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream(path) << j.dump(2);
}

void loadStartupPrefs(const std::filesystem::path& cacheRoot, StartupState& s)
{
    std::ifstream f(startupPrefsFile(cacheRoot));
    if (!f) return;
    const auto j = nlohmann::json::parse(f, nullptr, false);
    if (!j.is_object()) return;
    s.rememberAccount = j.value("remember_account", true);
    if (s.rememberAccount && j.contains("username") && j["username"].is_string())
        s.username = j["username"].get<std::string>();
    if (j.contains("direct_host") && j["direct_host"].is_string())
        s.directHost = j["direct_host"].get<std::string>();
}

void saveCharacters(const std::filesystem::path& cacheRoot, const std::string& key, const std::vector<CharacterSummary>& chars)
{
    const auto path = charactersFile(cacheRoot);
    nlohmann::json root = nlohmann::json::object();
    if (std::ifstream f(path); f)
    {
        const auto old = nlohmann::json::parse(f, nullptr, false);
        if (old.is_object()) root = old;
    }
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& c : chars)
    {
        arr.push_back({
            {"id", c.id},
            {"name", c.name},
            {"level", c.level},
            {"class", c.clsName},
            {"zone", c.zone},
        });
    }
    root[key] = std::move(arr);
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream(path) << root.dump(2);
}

std::vector<CharacterSummary> loadCharacters(const std::filesystem::path& cacheRoot, const std::string& key)
{
    std::vector<CharacterSummary> out;
    std::ifstream f(charactersFile(cacheRoot));
    if (!f) return out;
    const auto root = nlohmann::json::parse(f, nullptr, false);
    if (!root.is_object() || !root.contains(key) || !root[key].is_array()) return out;
    for (const auto& item : root[key])
    {
        if (!item.is_object() || !item.contains("name") || !item["name"].is_string()) continue;
        CharacterSummary cs;
        cs.id = item.value("id", item["name"].get<std::string>());
        cs.name = item["name"].get<std::string>();
        cs.level = item.value("level", 0u);
        cs.clsName = item.value("class", std::string());
        cs.zone = item.value("zone", std::string());
        out.push_back(std::move(cs));
    }
    return out;
}

std::string lower(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Asks something that may take seconds, without anyone waiting: unlike std::async's, this future
// can be dropped (a player who quits doesn't wait for a Master Server that isn't there).
template <class F>
auto askInBackground(F f) -> std::future<decltype(f())>
{
    std::promise<decltype(f())> promise;
    auto answer = promise.get_future();
    std::thread([f = std::move(f), promise = std::move(promise)]() mutable
    {
        try { promise.set_value(f()); }
        catch (...) { promise.set_exception(std::current_exception()); }
    }).detach();
    return answer;
}

template <class T>
bool answered(const std::future<T>& f)
{
    return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

u32 randomSeed()
{
    return static_cast<u32>(std::chrono::steady_clock::now().time_since_epoch().count() * 2654435761ull);
}

} // namespace

void ClientApp::initStartupState()
{
    if (!m_crashFolder.empty())
        if (const auto report = crash::unseenReport(m_crashFolder)) m_crashReport = *report;
    loadStartupPrefs(m_assets.paths.cacheRoot, m_startup);
    // The packaged game knows its Master Server (bq.config.json); an empty --master-url plays without.
    m_startup.masterUrl = m_cli.get("master-url").value_or(m_assets.paths.masterUrl);
    if (!m_startup.masterUrl.empty())
    {
        if (m_startup.enabled)
        {
            askProviders();
            m_startup.askedRelease = askInBackground([url = m_startup.masterUrl]
            { return net::fetchLatestRelease(url); });
        }
        // A session from last time, still good for a while.
        if (std::ifstream f(sessionFile(m_assets.paths.cacheRoot)); f)
        {
            const auto j = nlohmann::json::parse(f, nullptr, false);
            if (j.is_object() && j.value("master", std::string()) == m_startup.masterUrl &&
                j.value("expiresAt", i64{0}) > static_cast<i64>(std::time(nullptr)) + 3600)
            {
                m_startup.sessionToken = j.value("token", std::string());
                log::hide(m_startup.sessionToken);
                m_startup.accountId = j.value("displayName", std::string());
            }
        }
    }
    if (m_startup.directHost.empty())
        m_startup.directHost = std::format("{}:{}", m_host, m_port);
    // Without the start screens (or straight to a server's characters) the connection comes next, and
    // checks the server's key against the list: that is worth waiting for.
    refreshServerList(!m_startup.enabled || m_cli.has("session-token"));
}

void ClientApp::askProviders()
{
    m_startup.askedProviders = askInBackground([url = m_startup.masterUrl]
    { return net::fetchAuthProviders(url); });
    m_startup.loginStatus = "Reaching the login service...";
    m_startup.loginError = false;
}

void ClientApp::pumpMasterAnswers()
{
    if (answered(m_startup.askedProviders))
    {
        m_startup.providers = m_startup.askedProviders.get();
        if (!m_startup.browserLogin) // --sign-in may be further already
        {
            m_startup.loginError = m_startup.providers.empty();
            m_startup.loginStatus = m_startup.loginError ? std::format("Couldn't reach the login service at {}.", m_startup.masterUrl) : "";
        }
    }
    if (answered(m_startup.askedServers)) takeServerList(m_startup.askedServers.get());
    if (answered(m_startup.askedRelease))
        if (auto r = m_startup.askedRelease.get(); r && laterVersion(r->version, BQ_VERSION))
        {
            BQ_LOG_INFO("client", "version {} is out: {}", r->version, r->page);
            m_startup.newRelease = std::move(r);
        }
}

void ClientApp::refreshServerList(bool wait)
{
    if (m_startup.masterUrl.empty())
    {
        loadLocalServers();
        m_startup.serverStatus = "Pick a server, or type an address under Direct Connect.";
        m_startup.serverError = false;
        return;
    }
    m_startup.askedServers = askInBackground([url = m_startup.masterUrl]
    { return net::fetchMasterServers(url); });
    m_startup.serverStatus = "Asking for the servers...";
    m_startup.serverError = false;
    if (wait) takeServerList(m_startup.askedServers.get());
}

void ClientApp::takeServerList(const net::MasterServerListResult& res)
{
    // What was picked stays picked, an address typed in too.
    std::optional<ServerEntry> picked;
    if (m_startup.selectedServer >= 0 && m_startup.selectedServer < static_cast<int>(m_startup.servers.size()))
        picked = m_startup.servers[static_cast<size_t>(m_startup.selectedServer)];
    if (res.ok)
    {
        m_startup.servers.clear();
        size_t others = 0;
        for (const auto& r : res.servers)
        {
            ServerEntry s;
            s.id = r.id;
            s.name = r.name;
            s.host = r.host;
            s.port = r.port;
            s.region = r.region;
            s.status = r.status;
            s.population = std::format("{} / {}", r.players, r.maxPlayers);
            s.pingMs = -1;
            s.publicKey = r.publicKey;
            s.version = r.version;
            s.otherVersion = net::runsOtherVersion(r, m_protocolVersion, m_content.contentHash);
            if (s.otherVersion) ++others;
            m_startup.servers.push_back(std::move(s));
        }
        if (res.servers.empty()) m_startup.serverStatus = "No servers are online right now. Refresh asks again.";
        else if (others == 0) m_startup.serverStatus.clear();
        else
            m_startup.serverStatus = std::format("{} run another version than your game ({}), so you can't join them.",
                others == res.servers.size() ? "The servers online" : "The servers marked in red", BQ_VERSION);
        m_startup.serverError = others > 0 && others == res.servers.size();
    }
    else
    {
        BQ_LOG_WARN("master", "failed to fetch servers from {}: {}", m_startup.masterUrl, res.error);
        loadLocalServers();
        m_startup.serverStatus = "Couldn't get the list of servers. Refresh asks again; Direct Connect works without it.";
        m_startup.serverError = true;
    }
    auto& servers = m_startup.servers;
    m_startup.selectedServer = -1;
    if (picked)
    {
        for (size_t i = 0; i < servers.size(); ++i)
            if (serverKey(servers[i]) == serverKey(*picked)) m_startup.selectedServer = static_cast<int>(i);
        if (m_startup.selectedServer < 0 && picked->region == "Direct")
        {
            servers.push_back(std::move(*picked));
            m_startup.selectedServer = static_cast<int>(servers.size()) - 1;
        }
    }
    for (size_t i = 0; i < servers.size() && m_startup.selectedServer < 0; ++i)
        if (!servers[i].otherVersion) m_startup.selectedServer = static_cast<int>(i);
}

void ClientApp::loadLocalServers()
{
    m_startup.servers.clear();
    // Optional user/config server list in cache/client/servers.json.
    if (std::ifstream f(serversFile(m_assets.paths.cacheRoot)); f)
    {
        const auto arr = nlohmann::json::parse(f, nullptr, false);
        if (arr.is_array())
        {
            for (const auto& item : arr)
            {
                if (!item.is_object()) continue;
                ServerEntry s;
                s.host = item.value("host", std::string("127.0.0.1"));
                s.port = static_cast<u16>(item.value("port", static_cast<int>(m_content.config.defaultPort)));
                s.id = item.value("id", serverKey(s));
                s.name = item.value("name", s.id);
                s.region = item.value("region", std::string("Custom"));
                s.status = item.value("status", std::string("Unknown"));
                s.population = item.value("population", std::string("—"));
                s.pingMs = item.value("ping_ms", -1);
                m_startup.servers.push_back(std::move(s));
            }
        }
    }
    if (m_startup.servers.empty())
    {
        ServerEntry local;
        local.id = "local";
        local.name = "Local Server";
        local.host = m_host.empty() ? "127.0.0.1" : m_host;
        local.port = m_port ? m_port : m_content.config.defaultPort;
        local.region = "Local";
        local.status = "Unknown";
        local.population = "—";
        local.pingMs = -1;
        m_startup.servers.push_back(std::move(local));
    }
    m_startup.selectedServer = m_startup.servers.empty() ? -1 : 0;
}

// Stage 16 milestone 5: a provider's sign-in page in the browser; the game polls for the result.
void ClientApp::startBrowserLogin(const std::string& provider)
{
    if (m_startup.browserLogin) return;
    const auto start = net::masterLoginStart(m_startup.masterUrl, provider);
    if (!start.ok)
    {
        m_startup.loginStatus = start.error;
        m_startup.loginError = true;
        return;
    }
    StartupState::BrowserLogin login;
    login.provider = provider;
    login.code = start.code;
    login.pollKey = start.pollKey;
    login.url = start.url;
    login.every = start.pollSeconds;
    login.nextPoll = m_frameTime + login.every;
    login.until = m_frameTime + std::clamp<double>(static_cast<double>(start.expiresAt - static_cast<i64>(std::time(nullptr))), 30.0, 900.0);
    m_startup.browserLogin = login;
    // --no-browser (Dev, tests): the page's address in the log instead.
    if (m_cli.has("no-browser")) BQ_LOG_INFO("client", "sign-in page: {}", start.url);
    else if (!SDL_OpenURL(start.url.c_str())) BQ_LOG_WARN("client", "couldn't open the browser: {}", SDL_GetError());
    m_startup.loginStatus = start.userCode.empty() ? std::format("Finish signing in with {} in your browser. Waiting...", providerName(provider)) :
                                                     std::format("Finish signing in with {} in your browser. It must show this code: {}", providerName(provider), start.userCode);
    m_startup.loginError = false;
}

void ClientApp::pumpBrowserLogin()
{
    if (!m_startup.browserLogin) return;
    auto& login = *m_startup.browserLogin;
    if (m_startup.loginPoll.valid())
    {
        if (m_startup.loginPoll.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        const net::MasterLoginPoll r = m_startup.loginPoll.get();
        switch (r.state)
        {
            case net::MasterLoginState::Pending: login.nextPoll = m_frameTime + login.every; break;
            case net::MasterLoginState::Done:
                m_startup.browserLogin.reset();
                finishSignIn(r.login);
                return;
            case net::MasterLoginState::Expired:
                m_startup.browserLogin.reset();
                m_startup.loginStatus = "The sign-in timed out. Try again.";
                m_startup.loginError = true;
                return;
            case net::MasterLoginState::Failed:
            case net::MasterLoginState::Error:
                m_startup.browserLogin.reset();
                m_startup.loginStatus = r.login.error.empty() ? "Sign-in failed. Try again." : r.login.error;
                m_startup.loginError = true;
                return;
        }
    }
    if (m_frameTime > login.until)
    {
        m_startup.browserLogin.reset();
        m_startup.loginStatus = "The sign-in timed out. Try again.";
        m_startup.loginError = true;
        return;
    }
    if (m_frameTime >= login.nextPoll)
        m_startup.loginPoll = std::async(std::launch::async, [url = m_startup.masterUrl, code = login.code, key = login.pollKey]
        { return net::masterLoginPoll(url, code, key); });
}

void ClientApp::finishSignIn(const net::MasterLoginResult& login)
{
    m_startup.accountId = login.displayName;
    m_startup.sessionToken = login.token;
    m_startup.loginStatus.clear();
    m_startup.loginError = false;
    nlohmann::json j = {{"master", m_startup.masterUrl}, {"token", login.token}, {"playerId", login.playerId},
        {"displayName", login.displayName}, {"expiresAt", login.expiresAt}};
    const auto path = sessionFile(m_assets.paths.cacheRoot);
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream(path) << j.dump(2);
    BQ_LOG_INFO("client", "signed in as {}", login.displayName);
    refreshServerList();
    m_flow = AppFlow::ServerSelect;
}

// Log out: the Master Server revokes the session and this machine forgets it.
void ClientApp::forgetSession()
{
    if (!m_startup.masterUrl.empty() && !m_startup.sessionToken.empty()) net::masterLogout(m_startup.masterUrl, m_startup.sessionToken);
    std::error_code ec;
    std::filesystem::remove(sessionFile(m_assets.paths.cacheRoot), ec);
    m_startup.accountId.clear();
    m_startup.sessionToken.clear();
    m_startup.password.clear();
}

// Without a Master Server (key-mode servers): the account name is only a label.
void ClientApp::submitStartupLogin()
{
    if (!m_startup.masterUrl.empty())
    {
        askProviders(); // Retry
        return;
    }

    LoginRequest req{m_startup.username, m_startup.password, m_startup.rememberAccount};
    const LoginResult res = stubAuthenticate(req);
    if (!res.ok)
    {
        m_startup.loginStatus = res.error;
        m_startup.loginError = true;
        return;
    }
    m_startup.accountId = res.accountId;
    m_startup.sessionToken = res.sessionToken;
    m_startup.password.clear(); // never keep password in memory longer than needed
    m_startup.loginStatus.clear();
    m_startup.loginError = false;
    saveStartupPrefs(m_assets.paths.cacheRoot, m_startup);
    refreshServerList();
    m_flow = AppFlow::ServerSelect;
}

void ClientApp::selectStartupServer(int index)
{
    if (index < 0 || index >= static_cast<int>(m_startup.servers.size()))
    {
        m_startup.serverStatus = "Select a server first.";
        m_startup.serverError = true;
        return;
    }
    if (m_startup.askedServers.valid()) return; // the list has the servers' keys and versions: a moment more
    m_startup.selectedServer = index;
    const ServerEntry& s = m_startup.servers[static_cast<size_t>(index)];
    if (s.otherVersion)
    {
        m_startup.serverStatus = s.version.empty() || s.version == BQ_VERSION
            ? std::format("{} runs another build of the game than yours, so you can't join it.", s.name)
            : std::format("{} runs version {}. Your game is {}, so you can't join it.", s.name, s.version, BQ_VERSION);
        m_startup.serverError = true;
        return;
    }
    m_host = s.host;
    m_port = s.port;
    m_startup.directHost = serverKey(s);
    saveStartupPrefs(m_assets.paths.cacheRoot, m_startup);
    m_startup.charStatus.clear();
    m_startup.charError = false;
    m_startup.confirmDelete = false;
    m_startup.claiming = false;
    m_startup.creating = false;
    m_flow = AppFlow::CharacterSelect;
    // Signed in through the Master Server: the server's lobby has the characters.
    m_startup.lobby = !m_startup.sessionToken.empty();
    if (m_startup.lobby) connectLobby();
    else refreshCharacterList();
}

// Stage 16 milestone 4: connect, sign in with the session token and wait in the lobby for the list.
void ClientApp::connectLobby()
{
    if (m_net.state() != net::ConnectionState::Disconnected) m_net.disconnect(net::DisconnectReason::ClientQuit, 0);
    m_startup.characters.clear();
    m_startup.selectedCharacter = -1;
    m_startup.maxSlots = 0;
    m_startup.lobbyWaiting = true;
    m_startup.confirmDelete = false;
    const std::string serverName = m_startup.selectedServer >= 0 && m_startup.selectedServer < static_cast<int>(m_startup.servers.size())
        ? m_startup.servers[static_cast<size_t>(m_startup.selectedServer)].name
        : std::format("{}:{}", m_host, m_port);
    m_startup.charStatus = std::format("Connecting to {}...", serverName);
    m_startup.charError = false;
    if (m_playerName.empty()) m_playerName = "Adventurer"; // the hello needs a name; the lobby's choice replaces it
    connect(false);
}

// The lobby's answers: the list, and how each create, delete or select went.
void ClientApp::pumpLobby()
{
    const auto state = m_net.state();
    if (state == net::ConnectionState::Rejected || state == net::ConnectionState::Failed || state == net::ConnectionState::Disconnected)
    {
        // Lost while choosing (refused, timed out, the server went away).
        if (m_startup.lobbyWaiting || !m_startup.characters.empty())
        {
            if (const auto& rej = m_net.rejection();
                rej && (rej->reason == net::DisconnectReason::AuthFailed || rej->reason == net::DisconnectReason::TokenExpired))
            {
                // The session is no good (expired, revoked, banned): sign in again.
                forgetSession();
                m_startup.loginStatus = rej->message;
                m_startup.loginError = true;
                m_startup.lobbyWaiting = false;
                m_startup.characters.clear();
                m_startup.lobby = false;
                m_flow = AppFlow::Login;
                return;
            }
            if (const auto& rej = m_net.rejection())
                m_startup.charStatus = std::format("{} ({})", rej->message, net::nameOf(rej->reason));
            else if (m_startup.lobbyWaiting)
                m_startup.charStatus = "Couldn't reach the server.";
            else if (m_net.lastDisconnectReason() == net::DisconnectReason::ServerShutdown)
                m_startup.charStatus = "The server has shut down.";
            else
                m_startup.charStatus = "The server closed the connection.";
            m_startup.charError = true;
            m_startup.lobbyWaiting = false;
            m_startup.characters.clear();
            m_startup.selectedCharacter = -1;
            m_startup.creating = false;
            if (m_flow == AppFlow::Connecting) m_flow = AppFlow::CharacterSelect;
        }
        return;
    }
    if (state != net::ConnectionState::Lobby) return;
    for (const auto& msg : m_net.takeMessages())
    {
        if (const auto list = net::decodeCharacterList(msg))
        {
            m_startup.lobbyWaiting = false;
            m_startup.maxSlots = list->maxSlots;
            if (m_startup.charStatus.starts_with("Connecting to")) m_startup.charStatus.clear();
            m_startup.characters.clear();
            m_startup.selectedCharacter = -1;
            for (const auto& c : list->characters)
            {
                CharacterSummary cs;
                cs.id = c.key;
                cs.name = c.name;
                cs.level = c.level;
                if (const ClassDef* cls = m_content.combat.cls(c.cls)) cs.clsName = cls->name;
                cs.appearance = c.appearance;
                if (c.key == m_startup.selectedKey) m_startup.selectedCharacter = static_cast<int>(m_startup.characters.size());
                m_startup.characters.push_back(std::move(cs));
            }
            if (m_startup.selectedCharacter < 0 && !m_startup.characters.empty()) m_startup.selectedCharacter = 0;
            // --claim NAME (tests): the claim box, filled in and sent, once.
            if (const auto name = m_cli.get("claim"); name && !m_startup.claimTried)
            {
                m_startup.claimTried = true;
                openClaimBox();
                m_startup.claimName = *name;
                claimStartupCharacter();
            }
            // --enter NAME (tests): into the world with that character, once.
            if (const auto name = m_cli.get("enter"); name && !m_startup.enterTried)
                for (size_t i = 0; i < m_startup.characters.size(); ++i)
                    if (lower(m_startup.characters[i].name) == lower(*name))
                    {
                        m_startup.enterTried = true;
                        m_startup.selectedCharacter = static_cast<int>(i);
                        enterWorldFromStartup();
                        break;
                    }
        }
        else if (const auto r = net::decodeCharacterActionResult(msg))
        {
            m_startup.lobbyWaiting = false;
            if (m_startup.creating)
            {
                if (r->ok)
                {
                    m_startup.creating = false;
                    m_startup.selectedKey = lower(m_startup.createName);
                    m_startup.charStatus = r->message;
                    m_startup.charError = false;
                }
                else
                {
                    m_startup.createStatus = r->message;
                    m_startup.createError = true;
                }
                continue;
            }
            m_startup.charStatus = r->message;
            m_startup.charError = !r->ok;
            if (r->ok && m_startup.claiming)
            {
                m_startup.claiming = false;
                m_startup.selectedKey = lower(trim(m_startup.claimName)); // the new list selects it
            }
            if (r->ok) m_startup.confirmDelete = false;
            if (!r->ok && m_flow == AppFlow::Connecting) m_flow = AppFlow::CharacterSelect; // the select was refused
        }
    }
}

void ClientApp::refreshCharacterList()
{
    if (m_startup.selectedServer < 0 || m_startup.selectedServer >= static_cast<int>(m_startup.servers.size()))
    {
        m_startup.characters.clear();
        m_startup.selectedCharacter = -1;
        return;
    }
    if (m_startup.lobby) return; // the server's lobby sends it
    const ServerEntry& s = m_startup.servers[static_cast<size_t>(m_startup.selectedServer)];
    m_startup.characters = loadCharacters(m_assets.paths.cacheRoot, serverKey(s));
    if (m_startup.characters.empty())
    {
        m_startup.selectedCharacter = -1;
    }
    else if (m_startup.selectedCharacter < 0 || m_startup.selectedCharacter >= static_cast<int>(m_startup.characters.size()))
    {
        m_startup.selectedCharacter = 0;
    }
}

void ClientApp::openCreateScreen()
{
    if (m_startup.lobby && m_startup.maxSlots > 0 && m_startup.characters.size() >= m_startup.maxSlots)
    {
        m_startup.charStatus = std::format("You have {} characters on this server, the most it allows. Delete one to make another.",
            m_startup.characters.size());
        m_startup.charError = true;
        return;
    }
    m_startup.creating = true;
    m_startup.claiming = false;
    m_startup.confirmDelete = false;
    m_startup.createName.clear();
    m_startup.createStatus.clear();
    m_startup.createError = false;
    const auto starters = m_content.combat.starters();
    m_startup.createClass = starters.empty() ? std::string() : starters.front()->id;
    if (!m_content.appearance.empty()) m_startup.createLook = m_content.appearance.randomLook("humanoid", randomSeed());
    if (ui::Node* r = m_ui.screen("character_create"))
        if (ui::Node* inp = r->find("create.name")) inp->edit.setText("");
}

// The create screen's Create: the lobby makes it, or (key-mode servers) the local list gets it.
void ClientApp::createStartupCharacter()
{
    if (m_startup.selectedServer < 0 || m_startup.selectedServer >= static_cast<int>(m_startup.servers.size()))
        return;
    const std::string name = trim(m_startup.createName);
    std::string err;
    if (!validCharacterName(name, err))
    {
        m_startup.createStatus = err;
        m_startup.createError = true;
        return;
    }
    if (m_startup.lobby)
    {
        if (m_net.state() != net::ConnectionState::Lobby)
        {
            m_startup.createStatus = "Not connected to the server. Go back and reconnect.";
            m_startup.createError = true;
            return;
        }
        net::EntityAppearance look;
        look.id = 1; // no entity yet
        if (!m_content.appearance.empty()) look.look = m_startup.createLook;
        m_net.send(net::Channel::Control, net::encode(net::CharacterCreate{name, m_startup.createClass, net::encode(look)}), true);
        m_startup.createName = name;
        m_startup.createStatus = std::format("Creating {}...", name);
        m_startup.createError = false;
        m_startup.lobbyWaiting = true;
        return;
    }
    for (size_t i = 0; i < m_startup.characters.size(); ++i)
        if (lower(m_startup.characters[i].name) == lower(name))
        {
            m_startup.createStatus = std::format("You already have a character named {}.", m_startup.characters[i].name);
            m_startup.createError = true;
            return;
        }
    CharacterSummary cs;
    cs.id = name;
    cs.name = name;
    cs.pendingClass = m_startup.createClass;
    if (!m_content.appearance.empty()) cs.pendingLook = m_startup.createLook;
    m_startup.characters.push_back(std::move(cs));
    m_startup.selectedCharacter = static_cast<int>(m_startup.characters.size()) - 1;
    m_startup.creating = false;
    m_startup.charStatus = std::format("{} is ready. Their class and look are set when they first enter the world.", name);
    m_startup.charError = false;
    const ServerEntry& s = m_startup.servers[static_cast<size_t>(m_startup.selectedServer)];
    saveCharacters(m_assets.paths.cacheRoot, serverKey(s), m_startup.characters);
}

void ClientApp::deleteStartupCharacter()
{
    if (m_startup.selectedCharacter < 0 || m_startup.selectedCharacter >= static_cast<int>(m_startup.characters.size())) return;
    const CharacterSummary& c = m_startup.characters[static_cast<size_t>(m_startup.selectedCharacter)];
    if (lower(trim(m_startup.deleteTyped)) != lower(c.name))
    {
        m_startup.charStatus = std::format("Type {} to delete them.", c.name);
        m_startup.charError = true;
        return;
    }
    if (m_startup.lobby)
    {
        if (m_net.state() != net::ConnectionState::Lobby) return;
        m_net.send(net::Channel::Control, net::encode(net::CharacterDelete{c.id}), true);
        m_startup.lobbyWaiting = true;
        m_startup.charStatus = std::format("Deleting {}...", c.name);
        m_startup.charError = false;
        return;
    }
    // A local list entry: only this list forgets it (a key-mode server keeps the character).
    m_startup.charStatus = std::format("{} is removed from this list.", c.name);
    m_startup.charError = false;
    m_startup.characters.erase(m_startup.characters.begin() + m_startup.selectedCharacter);
    m_startup.selectedCharacter = m_startup.characters.empty() ? -1 : 0;
    m_startup.confirmDelete = false;
    const ServerEntry& s = m_startup.servers[static_cast<size_t>(m_startup.selectedServer)];
    saveCharacters(m_assets.paths.cacheRoot, serverKey(s), m_startup.characters);
}

// Stage 16 milestone 7: a character played with a key file (ADR-0023) moves to this account. Key
// files are kept per server address, so a world that moved to a new one has its key under the old:
// the player picks the file. They're never all tried: whoever gets a key can play its characters.
void ClientApp::openClaimBox()
{
    m_startup.claiming = !m_startup.claiming;
    m_startup.confirmDelete = false;
    if (!m_startup.claiming) return;
    m_startup.claimName.clear();
    if (ui::Node* r = m_ui.screen("character_select"))
        if (ui::Node* inp = r->find("chars.claim_name")) inp->edit.setText("");
    m_startup.claimKeys.clear();
    m_startup.claimKey = 0;
    std::error_code ec;
    const auto own = accountKeyFile(m_host, m_port);
    if (std::filesystem::exists(own, ec)) m_startup.claimKeys.push_back(own);
    std::vector<std::filesystem::path> others;
    for (std::filesystem::directory_iterator it(m_assets.paths.cacheRoot / "client" / "identity", ec), end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == ".key" && it->path().filename() != own.filename()) others.push_back(it->path());
    std::sort(others.begin(), others.end());
    m_startup.claimKeys.insert(m_startup.claimKeys.end(), others.begin(), others.end());
}

void ClientApp::claimStartupCharacter()
{
    if (!m_startup.lobby || m_startup.lobbyWaiting || m_net.state() != net::ConnectionState::Lobby) return;
    const auto fail = [&](std::string why)
    {
        m_startup.charStatus = std::move(why);
        m_startup.charError = true;
    };
    net::CharacterClaim claim;
    claim.name = trim(m_startup.claimName);
    if (claim.name.empty()) return fail("Type the character's name.");
    if (m_startup.claimKey >= m_startup.claimKeys.size()) return fail("There is no key file on this computer.");
    const auto& file = m_startup.claimKeys[m_startup.claimKey];
    std::ifstream f(file, std::ios::binary);
    f.read(reinterpret_cast<char*>(claim.accountKey.data()), static_cast<std::streamsize>(claim.accountKey.size()));
    if (f.gcount() != static_cast<std::streamsize>(claim.accountKey.size())) return fail(std::format("Couldn't read the key file {}.", file.filename().string()));
    m_net.send(net::Channel::Control, net::encode(claim), true);
    m_startup.lobbyWaiting = true;
    m_startup.charStatus = std::format("Claiming {}...", claim.name);
    m_startup.charError = false;
}

// Key-mode servers: a character made on the create screen gets its class and look once it's in.
void ClientApp::applyStartupChoices()
{
    if (m_startup.lobby || m_startup.selectedCharacter < 0 || m_startup.selectedCharacter >= static_cast<int>(m_startup.characters.size()))
        return;
    CharacterSummary& c = m_startup.characters[static_cast<size_t>(m_startup.selectedCharacter)];
    if (c.name != m_playerName) return;
    if (!c.pendingClass.empty()) sendAction(net::ActionKind::ChooseClass, {}, {c.pendingClass});
    if (c.pendingLook) applyLocalLook(*c.pendingLook);
    c.pendingClass.clear();
    c.pendingLook.reset();
}

void ClientApp::enterWorldFromStartup()
{
    if (m_startup.selectedCharacter < 0 || m_startup.selectedCharacter >= static_cast<int>(m_startup.characters.size()))
    {
        m_startup.charStatus = "Create or select a character first.";
        m_startup.charError = true;
        return;
    }
    if (m_startup.selectedServer < 0 || m_startup.selectedServer >= static_cast<int>(m_startup.servers.size()))
    {
        m_flow = AppFlow::ServerSelect;
        return;
    }
    const ServerEntry& s = m_startup.servers[static_cast<size_t>(m_startup.selectedServer)];
    const CharacterSummary& ch = m_startup.characters[static_cast<size_t>(m_startup.selectedCharacter)];
    if (m_startup.lobby)
    {
        if (m_net.state() != net::ConnectionState::Lobby) return connectLobby();
        m_playerName = ch.name;
        m_startup.selectedKey = ch.id;
        m_net.send(net::Channel::Control, net::encode(net::CharacterSelect{ch.id}), true);
        m_startup.charStatus = std::format("Entering the world as {}...", ch.name);
        m_startup.charError = false;
        m_flow = AppFlow::Connecting;
        return;
    }
    m_host = s.host;
    m_port = s.port;
    m_playerName = ch.name;
    m_startup.charStatus = std::format("Connecting to {} ({}:{}) as {}...", s.name, s.host, s.port, ch.name);
    m_startup.charError = false;
    m_flow = AppFlow::Connecting;
    connect();
}

void ClientApp::bindStartupUi()
{
    // ---- A crash report from last time (Stage 17 milestone 9, docs/CRASH_REPORTS.md) ----
    if (ui::Node* r = m_ui.screen("crash_notice"))
    {
        if (ui::Node* b = r->find("crash.open"))
            b->onClick = [this]
            {
                const auto path = m_crashReport.u8string();
                if (!SDL_OpenURL(std::string(path.begin(), path.end()).c_str())) BQ_LOG_WARN("client", "couldn't open the folder: {}", SDL_GetError());
            };
        if (ui::Node* b = r->find("crash.close"))
            b->onClick = [this]
            {
                crash::markSeen(m_crashFolder);
                m_crashReport.clear();
            };
    }
    // ---- A new version (Stage 17 milestone 11, docs/UPDATES.md) ----
    if (ui::Node* r = m_ui.screen("update_notice"))
    {
        if (ui::Node* b = r->find("update.open"))
            b->onClick = [this]
            {
                if (m_startup.newRelease && !SDL_OpenURL(m_startup.newRelease->page.c_str())) BQ_LOG_WARN("client", "couldn't open the browser: {}", SDL_GetError());
            };
        if (ui::Node* b = r->find("update.later"))
            b->onClick = [this] { m_startup.newRelease.reset(); };
        if (ui::Node* b = r->find("update.quit"))
            b->onClick = [this] { m_quitRequested = true; };
    }
    // ---- Login ----
    if (ui::Node* r = m_ui.screen("login"))
    {
        if (ui::Node* v = r->find("login.version")) v->text = std::format("Version {}", BQ_VERSION);
        if (ui::Node* user = r->find("login.user"))
        {
            user->edit.setText(m_startup.username);
            user->onChange = [this](const std::string& t) { m_startup.username = t; };
            user->onSubmit = [this](const std::string& t)
            {
                m_startup.username = t;
                submitStartupLogin();
            };
        }
        if (ui::Node* l = r->find("login.providers")) l->userText.clear();
        if (ui::Node* b = r->find("login.cancel"))
            b->onClick = [this]
            {
                m_startup.browserLogin.reset();
                m_startup.loginStatus.clear();
                m_startup.loginError = false;
            };
        if (ui::Node* b = r->find("login.reopen"))
            b->onClick = [this]
            {
                if (m_startup.browserLogin) SDL_OpenURL(m_startup.browserLogin->url.c_str());
            };
        if (ui::Node* rem = r->find("login.remember"))
        {
            rem->checked = m_startup.rememberAccount;
            rem->onClick = [this] { m_startup.rememberAccount = !m_startup.rememberAccount; };
        }
        if (ui::Node* b = r->find("login.submit"))
            b->onClick = [this] { submitStartupLogin(); };
        if (ui::Node* b = r->find("login.settings"))
            b->onClick = [this] { openSettings(); };
        if (ui::Node* b = r->find("login.quit"))
            b->onClick = [this] { m_quitRequested = true; };
    }

    // ---- Server Select ----
    if (ui::Node* r = m_ui.screen("server_select"))
    {
        if (ui::Node* l = r->find("servers.list")) l->userText.clear();
        if (ui::Node* b = r->find("servers.logout"))
            b->onClick = [this]
            {
                forgetSession();
                m_flow = AppFlow::Login;
            };
        if (ui::Node* b = r->find("servers.settings"))
            b->onClick = [this] { openSettings(); };
        if (ui::Node* b = r->find("servers.back"))
            b->onClick = [this] { m_flow = AppFlow::Login; };
        if (ui::Node* b = r->find("servers.refresh"))
            b->onClick = [this] { refreshServerList(); };
        if (ui::Node* b = r->find("servers.select"))
            b->onClick = [this] { selectStartupServer(m_startup.selectedServer); };
        auto useDirect = [this]
        {
            std::string host;
            u16 port = m_content.config.defaultPort;
            if (!parseHostPort(m_startup.directHost, host, port, m_content.config.defaultPort))
            {
                m_startup.serverStatus = "Enter a valid address (host or host:port).";
                m_startup.serverError = true;
                return;
            }
            const std::string key = std::format("{}:{}", host, port);
            for (size_t i = 0; i < m_startup.servers.size(); ++i)
            {
                if (serverKey(m_startup.servers[i]) == key)
                {
                    if (m_startup.servers[i].otherVersion) return selectStartupServer(static_cast<int>(i)); // says why not
                    m_startup.selectedServer = static_cast<int>(i);
                    m_startup.serverStatus = std::format("Selected {}.", m_startup.servers[i].name);
                    m_startup.serverError = false;
                    return;
                }
            }
            ServerEntry entry;
            entry.id = key;
            entry.name = std::format("Direct ({})", key);
            entry.host = host;
            entry.port = port;
            entry.region = "Direct";
            entry.status = "Unknown";
            entry.population = "—";
            m_startup.servers.push_back(std::move(entry));
            m_startup.selectedServer = static_cast<int>(m_startup.servers.size()) - 1;
            m_startup.serverStatus = std::format("Added direct server {}.", key);
            m_startup.serverError = false;
        };
        if (ui::Node* inp = r->find("servers.direct_host"))
        {
            inp->edit.setText(m_startup.directHost);
            inp->onChange = [this](const std::string& t) { m_startup.directHost = t; };
            inp->onSubmit = [this, useDirect](const std::string& t)
            {
                m_startup.directHost = t;
                useDirect();
            };
        }
        if (ui::Node* b = r->find("servers.direct_connect"))
            b->onClick = useDirect;
    }

    // ---- Character Select ----
    if (ui::Node* r = m_ui.screen("character_select"))
    {
        if (ui::Node* l = r->find("chars.list")) l->userText.clear();
        if (ui::Node* b = r->find("chars.back"))
            b->onClick = [this]
            {
                if (m_flow == AppFlow::Connecting || m_startup.lobby) m_net.disconnect(net::DisconnectReason::ClientQuit, 0);
                m_startup.lobby = false;
                m_startup.lobbyWaiting = false;
                m_startup.creating = false;
                m_flow = AppFlow::ServerSelect;
            };
        if (ui::Node* b = r->find("chars.settings"))
            b->onClick = [this] { openSettings(); };
        if (ui::Node* b = r->find("chars.quit"))
            b->onClick = [this] { m_quitRequested = true; };
        if (ui::Node* b = r->find("chars.create"))
            b->onClick = [this] { openCreateScreen(); };
        if (ui::Node* b = r->find("chars.enter"))
            b->onClick = [this]
            {
                if (m_startup.lobby && m_net.state() != net::ConnectionState::Lobby) connectLobby(); // Reconnect
                else enterWorldFromStartup();
            };
        if (ui::Node* b = r->find("chars.delete"))
            b->onClick = [this]
            {
                m_startup.confirmDelete = !m_startup.confirmDelete;
                m_startup.claiming = false;
                m_startup.deleteTyped.clear();
                if (ui::Node* root = m_ui.screen("character_select"))
                    if (ui::Node* inp = root->find("chars.delete_name")) inp->edit.setText("");
            };
        if (ui::Node* inp = r->find("chars.delete_name"))
        {
            inp->onChange = [this](const std::string& t) { m_startup.deleteTyped = t; };
            inp->onSubmit = [this](const std::string& t)
            {
                m_startup.deleteTyped = t;
                deleteStartupCharacter();
            };
        }
        if (ui::Node* b = r->find("chars.claim"))
            b->onClick = [this] { openClaimBox(); };
        if (ui::Node* inp = r->find("chars.claim_name"))
        {
            inp->onChange = [this](const std::string& t) { m_startup.claimName = t; };
            inp->onSubmit = [this](const std::string& t)
            {
                m_startup.claimName = t;
                claimStartupCharacter();
            };
        }
        if (ui::Node* b = r->find("chars.claim_key"))
            b->onClick = [this]
            {
                if (!m_startup.claimKeys.empty()) m_startup.claimKey = (m_startup.claimKey + 1) % m_startup.claimKeys.size();
            };
        if (ui::Node* b = r->find("chars.claim_yes"))
            b->onClick = [this] { claimStartupCharacter(); };
        if (ui::Node* b = r->find("chars.claim_no"))
            b->onClick = [this] { m_startup.claiming = false; };
        if (ui::Node* b = r->find("chars.delete_yes"))
            b->onClick = [this] { deleteStartupCharacter(); };
        if (ui::Node* b = r->find("chars.delete_no"))
            b->onClick = [this] { m_startup.confirmDelete = false; };
    }

    // ---- Create Character (Stage 16 milestone 4) ----
    if (ui::Node* r = m_ui.screen("character_create"))
    {
        for (const char* id : {"create.classes", "create.look"})
            if (ui::Node* l = r->find(id)) l->userText.clear();
        if (ui::Node* inp = r->find("create.name"))
        {
            inp->onChange = [this](const std::string& t) { m_startup.createName = t; };
            inp->onSubmit = [this](const std::string& t)
            {
                m_startup.createName = t;
                createStartupCharacter();
            };
        }
        if (ui::Node* b = r->find("create.cancel"))
            b->onClick = [this] { m_startup.creating = false; };
        if (ui::Node* b = r->find("create.submit"))
            b->onClick = [this] { createStartupCharacter(); };
    }
}

void ClientApp::updateStartupUi()
{
    pumpMasterAnswers();
    const bool showLogin = (m_flow == AppFlow::Login);
    const bool showServers = (m_flow == AppFlow::ServerSelect);
    const bool showCreate = m_flow == AppFlow::CharacterSelect && m_startup.creating;
    const bool showChars = (m_flow == AppFlow::CharacterSelect || m_flow == AppFlow::Connecting) && !showCreate;
    m_ui.show("login", showLogin);
    const bool showCrash = !m_crashReport.empty() && isStartupMenu(m_flow) && m_flow != AppFlow::Connecting;
    m_ui.show("crash_notice", showCrash);
    if (ui::Node* r = showCrash ? m_ui.screen("crash_notice") : nullptr)
        if (ui::Node* l = r->find("crash.folder"))
        {
            const auto path = m_crashReport.u8string();
            l->text = std::string(path.begin(), path.end());
        }
    // One notice at a time: the crash first.
    const bool showUpdate = m_startup.newRelease && !showCrash && isStartupMenu(m_flow) && m_flow != AppFlow::Connecting;
    m_ui.show("update_notice", showUpdate);
    if (ui::Node* r = showUpdate ? m_ui.screen("update_notice") : nullptr)
    {
        if (ui::Node* l = r->find("update.versions"))
            l->text = std::format("Version {} can be downloaded. You have {}.", m_startup.newRelease->version, BQ_VERSION);
        if (ui::Node* l = r->find("update.notes"))
        {
            l->text = m_startup.newRelease->notes;
            l->visible = !l->text.empty();
        }
        if (ui::Node* l = r->find("update.page")) l->text = m_startup.newRelease->page;
    }
    m_ui.show("server_select", showServers);
    m_ui.show("character_select", showChars);
    m_ui.show("character_create", showCreate);
    const bool lobbyLive = m_startup.lobby && m_net.state() == net::ConnectionState::Lobby;
    // How a character is drawn: the server's look and gear for it, or a look from its name.
    const auto figureOf = [this](const std::string& image, const std::string& name, const std::vector<u8>& appearance) -> std::string
    {
        if (m_content.appearance.empty()) return {};
        const auto a = appearance.empty() ? std::nullopt : net::decodeEntityAppearance(appearance);
        const model::CharacterLook look = a && a->look ? *a->look : m_content.appearance.randomLook("humanoid", model::hashAppearanceId(name));
        return figurePortrait(image, look, a ? &*a : nullptr);
    };

    if (showLogin)
    {
        pumpBrowserLogin();
        if (ui::Node* r = m_ui.screen("login"))
        {
            if (ui::Node* rem = r->find("login.remember")) rem->checked = m_startup.rememberAccount;
            if (ui::Node* st = r->find("login.status"))
            {
                st->text = m_startup.loginStatus;
                st->style = m_startup.loginError ? "bad" : "small";
            }
            const bool master = !m_startup.masterUrl.empty();
            const bool waiting = m_startup.browserLogin.has_value();
            const bool asking = m_startup.askedProviders.valid();
            if (ui::Node* sub = r->find("login.subtitle"))
                sub->text = master ? "Sign in to play" : "Play on servers without sign-in";
            if (ui::Node* local = r->find("login.local")) local->visible = !master;
            if (ui::Node* list = r->find("login.providers"))
            {
                list->visible = master && !m_startup.providers.empty();
                std::string key = waiting ? "waiting|" : "|";
                for (const auto& p : m_startup.providers) key += p + ";";
                if (uih::changed(*list, key))
                    for (const auto& p : m_startup.providers)
                    {
                        auto b = uih::button(providerLabel(p), [this, p] { startBrowserLogin(p); });
                        b->fillW = true;
                        b->size.y = 36.0f;
                        b->enabled = !waiting;
                        list->add(std::move(b));
                    }
            }
            if (ui::Node* b = r->find("login.cancel")) b->visible = waiting;
            if (ui::Node* b = r->find("login.reopen")) b->visible = waiting;
            if (ui::Node* btn = r->find("login.submit"))
            {
                // Without a Master Server: Play. With one it couldn't reach: Retry.
                btn->visible = !waiting && (!master || m_startup.providers.empty());
                btn->text = master ? "Retry" : "Play";
                btn->enabled = master ? !asking : !trim(m_startup.username).empty();
            }
        }
    }

    if (showServers)
    {
        if (ui::Node* r = m_ui.screen("server_select"))
        {
            if (ui::Node* acc = r->find("servers.account"))
                acc->text = m_startup.accountId.empty() ? "" : std::format("Signed in as {}", m_startup.accountId);
            if (ui::Node* st = r->find("servers.status"))
            {
                st->text = m_startup.serverStatus;
                st->style = m_startup.serverError ? "bad" : "small";
            }
            if (ui::Node* selBtn = r->find("servers.select"))
                selBtn->enabled = !m_startup.askedServers.valid() && m_startup.selectedServer >= 0 && m_startup.selectedServer < static_cast<int>(m_startup.servers.size()) &&
                    !m_startup.servers[static_cast<size_t>(m_startup.selectedServer)].otherVersion;
            if (ui::Node* b = r->find("servers.refresh")) b->enabled = !m_startup.askedServers.valid();
            if (ui::Node* list = r->find("servers.list"))
            {
                std::string key = std::format("{}|", m_startup.selectedServer);
                for (const auto& s : m_startup.servers)
                    key += std::format("{}:{}:{}:{}:{}:{}:{}:{};", s.name, s.host, s.port, s.status, s.population, s.pingMs, s.version, s.otherVersion);
                if (uih::changed(*list, key))
                {
                    for (size_t i = 0; i < m_startup.servers.size(); ++i)
                    {
                        const ServerEntry& s = m_startup.servers[i];
                        const bool sel = (static_cast<int>(i) == m_startup.selectedServer);
                        auto row = uih::node(ui::NodeType::Button, sel ? "choice_on" : "choice");
                        row->stack = ui::Stack::Row;
                        row->spacing = 8.0f;
                        row->cross = ui::Align::Center;
                        row->fillW = true;
                        row->enabled = !s.otherVersion;
                        auto name = uih::label(s.name, sel ? "bold" : s.otherVersion ? "small" : "default");
                        name->size.x = 220.0f;
                        auto region = uih::label(s.region, "small");
                        region->size.x = 80.0f;
                        const bool sameNumber = s.version.empty() || s.version == BQ_VERSION; // two builds of one version
                        auto status = s.otherVersion ? uih::label(sameNumber ? "Other build" : "Version " + s.version, "bad") :
                                                       uih::label(s.status, s.status == "Online" ? "good" : (s.status == "Offline" ? "bad" : "small"));
                        status->size.x = 100.0f;
                        auto pop = uih::label(s.population, "small");
                        pop->size.x = 100.0f;
                        auto ping = uih::label(s.pingMs >= 0 ? std::format("{} ms", s.pingMs) : "—", "small");
                        ping->fillW = true;
                        row->add(std::move(name));
                        row->add(std::move(region));
                        row->add(std::move(status));
                        row->add(std::move(pop));
                        row->add(std::move(ping));
                        const int idx = static_cast<int>(i);
                        row->onClick = [this, idx] { m_startup.selectedServer = idx; };
                        row->onDoubleClick = [this, idx] { selectStartupServer(idx); };
                        list->add(std::move(row));
                    }
                }
            }
        }
    }

    if (showChars)
    {
        if (ui::Node* r = m_ui.screen("character_select"))
        {
            const bool connecting = (m_flow == AppFlow::Connecting);
            if (ui::Node* srv = r->find("chars.server"))
            {
                if (m_startup.selectedServer >= 0 && m_startup.selectedServer < static_cast<int>(m_startup.servers.size()))
                    srv->text = m_startup.servers[static_cast<size_t>(m_startup.selectedServer)].name;
                else
                    srv->text.clear();
            }
            if (ui::Node* list = r->find("chars.list"))
            {
                std::string key = std::format("{}|{}|{}|{}|", m_startup.selectedCharacter, connecting ? 1 : 0, m_startup.lobbyWaiting ? 1 : 0, lobbyLive ? 1 : 0);
                for (const auto& c : m_startup.characters)
                    key += std::format("{}:{}:{};", c.name, c.level, c.clsName);
                if (uih::changed(*list, key))
                {
                    if (m_startup.characters.empty())
                    {
                        list->add(uih::wrapped(m_startup.lobby && m_startup.lobbyWaiting ? "Asking the server for your characters..." :
                                                                         m_startup.lobby && !lobbyLive           ? "Not connected. Press Reconnect to see your characters." :
                                                                                              "No characters on this server yet. Click Create New Character.",
                            280.0f, "small"));
                    }
                    else
                    {
                        for (size_t i = 0; i < m_startup.characters.size(); ++i)
                        {
                            const CharacterSummary& c = m_startup.characters[i];
                            const bool sel = (static_cast<int>(i) == m_startup.selectedCharacter);
                            auto row = uih::node(ui::NodeType::Button, sel ? "choice_on" : "choice");
                            row->stack = ui::Stack::Column;
                            row->spacing = 2.0f;
                            row->fillW = true;
                            row->enabled = !connecting;
                            row->add(uih::label(c.name, sel ? "bold" : "default"));
                            const std::string sub = c.level > 0 ? std::format("Level {} {}", c.level, c.clsName.empty() ? "Adventurer" : c.clsName)
                                : !c.pendingClass.empty()       ? "New character"
                                                                : "Local character slot";
                            row->add(uih::label(sub, "small"));
                            const int idx = static_cast<int>(i);
                            row->onClick = [this, idx] { m_startup.selectedCharacter = idx; };
                            row->onDoubleClick = [this, idx]
                            {
                                m_startup.selectedCharacter = idx;
                                enterWorldFromStartup();
                            };
                            list->add(std::move(row));
                        }
                    }
                }
            }
            if (ui::Node* nameNode = r->find("chars.selected_name"))
            {
                if (m_startup.selectedCharacter >= 0 && m_startup.selectedCharacter < static_cast<int>(m_startup.characters.size()))
                    nameNode->text = m_startup.characters[static_cast<size_t>(m_startup.selectedCharacter)].name;
                else
                    nameNode->text = "No character selected";
            }
            if (ui::Node* infoNode = r->find("chars.selected_info"))
            {
                if (m_startup.selectedCharacter >= 0 && m_startup.selectedCharacter < static_cast<int>(m_startup.characters.size()))
                {
                    const CharacterSummary& c = m_startup.characters[static_cast<size_t>(m_startup.selectedCharacter)];
                    if (m_startup.lobby) infoNode->text = std::format("Level {} {}", c.level, c.clsName.empty() ? "Adventurer" : c.clsName);
                    else
                        infoNode->text = c.level > 0
                            ? std::format("Level {} {} — {}", c.level, c.clsName.empty() ? "Adventurer" : c.clsName, c.zone.empty() ? "Unknown Zone" : c.zone)
                            : "Character details are loaded from the server when you enter the world.";
                }
                else
                {
                    infoNode->text = "Create or select a character to enter the world.";
                }
            }
            const bool haveSel = m_startup.selectedCharacter >= 0 && m_startup.selectedCharacter < static_cast<int>(m_startup.characters.size());
            const bool canAsk = !connecting && (!m_startup.lobby || (lobbyLive && !m_startup.lobbyWaiting));
            if (ui::Node* preview = r->find("chars.preview"))
            {
                preview->image = m_startup.previewImage;
                if (haveSel)
                {
                    const CharacterSummary& c = m_startup.characters[static_cast<size_t>(m_startup.selectedCharacter)];
                    preview->image = c.appearance.empty() && c.pendingLook ? figurePortrait("select_figure", *c.pendingLook, nullptr)
                                                                           : figureOf("select_figure", c.name, c.appearance);
                }
            }
            if (ui::Node* slots = r->find("chars.slots"))
                slots->text = lobbyLive && m_startup.maxSlots > 0 ? std::format("{} of {}", m_startup.characters.size(), m_startup.maxSlots) : "";
            if (ui::Node* createBtn = r->find("chars.create"))
                createBtn->enabled = canAsk;
            // Only a lobby has an account to move a character to.
            if (ui::Node* b = r->find("chars.claim"))
            {
                b->visible = m_startup.lobby;
                b->enabled = canAsk;
            }
            if (ui::Node* box = r->find("chars.claim_box"))
            {
                box->visible = m_startup.lobby && m_startup.claiming;
                const bool have = m_startup.claimKey < m_startup.claimKeys.size();
                const auto own = accountKeyFile(m_host, m_port).filename();
                const bool elsewhere = have && m_startup.claimKeys[m_startup.claimKey].filename() != own;
                if (ui::Node* prompt = box->find("chars.claim_prompt"))
                {
                    prompt->text = !have ? "This computer has no key file. Claim the character from the computer it was played on." :
                        elsewhere        ? "This key is from another address. Send it only if this is the same world, moved: a server can play characters whose key it has." :
                                           "Move a character you played here before signing in to your account. Its key file will no longer open it.";
                    prompt->style = elsewhere ? "bad" : "small";
                }
                if (ui::Node* b = box->find("chars.claim_key"))
                {
                    // "127.0.0.1_27015.key" is that address's.
                    std::string label = have ? m_startup.claimKeys[m_startup.claimKey].stem().string() : "none";
                    if (const size_t at = label.rfind('_'); at != std::string::npos) label[at] = ':';
                    b->text = std::format("Key: {}", label);
                    b->enabled = canAsk && m_startup.claimKeys.size() > 1;
                }
                if (ui::Node* yes = box->find("chars.claim_yes")) yes->enabled = canAsk && have && !trim(m_startup.claimName).empty();
            }
            if (ui::Node* del = r->find("chars.delete"))
            {
                del->enabled = canAsk && haveSel;
                del->text = m_startup.confirmDelete ? "Keep Character" : "Delete Character";
            }
            if (ui::Node* box = r->find("chars.delete_box"))
            {
                box->visible = m_startup.confirmDelete && haveSel;
                if (ui::Node* prompt = box->find("chars.delete_prompt"); prompt && haveSel)
                {
                    const CharacterSummary& c = m_startup.characters[static_cast<size_t>(m_startup.selectedCharacter)];
                    prompt->text = m_startup.lobby ?
                        std::format("Type {} to delete them. {}", c.name,
                            c.level >= 10 ? "An admin can restore them for 30 days; their name is free at once." : "This can't be undone.") :
                        std::format("Type {} to remove them from this list.", c.name);
                }
                if (ui::Node* yes = box->find("chars.delete_yes")) yes->enabled = canAsk;
            }
            if (ui::Node* enterBtn = r->find("chars.enter"))
            {
                const bool reconnect = m_startup.lobby && !lobbyLive && !m_startup.lobbyWaiting && !connecting;
                enterBtn->enabled = reconnect || (canAsk && haveSel);
                enterBtn->text = connecting ? "Entering..." : reconnect ? "Reconnect" : "Enter World";
            }
            if (ui::Node* st = r->find("chars.status"))
            {
                st->text = m_startup.charStatus;
                st->style = m_startup.charError ? "bad" : "small";
            }
        }
    }

    if (showCreate)
        if (ui::Node* r = m_ui.screen("character_create"))
        {
            if (ui::Node* srv = r->find("create.server"))
                srv->text = m_startup.selectedServer >= 0 && m_startup.selectedServer < static_cast<int>(m_startup.servers.size())
                    ? m_startup.servers[static_cast<size_t>(m_startup.selectedServer)].name
                    : std::string();
            const ClassDef* chosen = m_content.combat.cls(m_startup.createClass);
            if (ui::Node* list = r->find("create.classes"); list && uih::changed(*list, m_startup.createClass))
                for (const ClassDef* c : m_content.combat.starters())
                {
                    const bool sel = c->id == m_startup.createClass;
                    auto row = uih::node(ui::NodeType::Button, sel ? "choice_on" : "choice");
                    row->stack = ui::Stack::Column;
                    row->spacing = 2.0f;
                    row->fillW = true;
                    row->add(uih::label(c->name, sel ? "bold" : "default"));
                    row->add(uih::wrapped(c->description, 270.0f, "small"));
                    row->onClick = [this, id = c->id] { m_startup.createClass = id; };
                    list->add(std::move(row));
                }
            if (ui::Node* look = r->find("create.look"); look && !m_content.appearance.empty())
            {
                const model::CharacterLook& l = m_startup.createLook;
                std::string key;
                for (u32 v : {l.bodyType, l.skinColor, l.hairColor, l.eyeColor, l.accentColor, l.primaryColor, l.secondaryColor, l.complexion, l.marking,
                         l.eyes, l.brows, l.mouth, l.facialHair, l.hair, l.accessory, l.accessory2, l.top, l.hands, l.waist, l.legs, l.feet})
                    key += std::format("{:x}:", v);
                if (uih::changed(*look, key))
                    buildLookEditor(*look, l, [this](const model::CharacterLook& next) { m_startup.createLook = next; });
            }
            if (ui::Node* preview = r->find("create.preview"))
                preview->image = m_content.appearance.empty() ? std::string() : figurePortrait("create_figure", m_startup.createLook, nullptr);
            if (ui::Node* n = r->find("create.preview_name")) n->text = trim(m_startup.createName);
            if (ui::Node* info = r->find("create.class_info"))
                info->text = chosen ? chosen->name : "";
            if (ui::Node* b = r->find("create.submit"))
            {
                b->enabled = !trim(m_startup.createName).empty() && chosen && !m_startup.lobbyWaiting;
                b->text = m_startup.lobbyWaiting ? "Creating..." : "Create";
            }
            if (ui::Node* st = r->find("create.status"))
            {
                st->text = m_startup.createStatus;
                st->style = m_startup.createError ? "bad" : "small";
            }
        }
}

} // namespace bq::client
