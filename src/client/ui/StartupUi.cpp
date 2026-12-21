// Startup menus: Login -> Server Select -> Character Select (assets/ui/screens/{login,server_select,character_select}.json).
// Uses local stub adapters behind each screen so real auth, realm discovery, and character roster RPCs
// can plug in later without changing the UI layer.
#include "ClientApp.h"

#include "bq/core/Log.h"
#include "bq/net/MasterClient.h"
#include "ui/UiHelpers.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <filesystem>
#include <format>
#include <fstream>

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

} // namespace

void ClientApp::initStartupState()
{
    loadStartupPrefs(m_assets.paths.cacheRoot, m_startup);
    if (auto u = m_cli.get("master-url"); u && !u->empty()) m_startup.masterUrl = *u;
    if (m_startup.directHost.empty())
        m_startup.directHost = std::format("{}:{}", m_host, m_port);
    refreshServerList();
}

void ClientApp::refreshServerList()
{
    m_startup.servers.clear();

    // If configured with a Master Server URL, fetch the live server directory first.
    if (!m_startup.masterUrl.empty())
    {
        const auto res = net::fetchMasterServers(m_startup.masterUrl);
        if (res.ok)
        {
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
                m_startup.servers.push_back(std::move(s));
            }
            m_startup.selectedServer = m_startup.servers.empty() ? -1 : 0;
            m_startup.serverStatus = res.servers.empty()
                ? "Master server reachable, but no game servers are online yet. Use Direct Connect or Refresh."
                : std::format("{} online server(s) loaded from {}.", res.servers.size(), m_startup.masterUrl);
            m_startup.serverError = false;
            return;
        }
        BQ_LOG_WARN("master", "failed to fetch servers from {}: {}", m_startup.masterUrl, res.error);
        m_startup.serverStatus = std::format("Could not reach master server ({}). Using local list.", res.error);
        m_startup.serverError = true;
    }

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
    m_startup.serverStatus = "Realm directory service not yet connected. Pick a server or use Direct Connect.";
    m_startup.serverError = false;
}

void ClientApp::submitStartupLogin()
{
    if (!m_startup.masterUrl.empty())
    {
        const std::string user = trim(m_startup.username);
        if (user.empty())
        {
            m_startup.loginStatus = "Please enter an account name.";
            m_startup.loginError = true;
            return;
        }
        const auto res = net::masterDevLogin(m_startup.masterUrl, user, user);
        if (!res.ok)
        {
            m_startup.loginStatus = res.error;
            m_startup.loginError = true;
            return;
        }
        m_startup.accountId = res.playerId;
        m_startup.sessionToken = res.token;
        m_startup.password.clear();
        m_startup.loginStatus.clear();
        m_startup.loginError = false;
        saveStartupPrefs(m_assets.paths.cacheRoot, m_startup);
        refreshServerList();
        m_flow = AppFlow::ServerSelect;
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
    m_startup.selectedServer = index;
    const ServerEntry& s = m_startup.servers[static_cast<size_t>(index)];
    m_host = s.host;
    m_port = s.port;
    m_startup.directHost = serverKey(s);
    saveStartupPrefs(m_assets.paths.cacheRoot, m_startup);
    refreshCharacterList();
    m_startup.charStatus.clear();
    m_startup.charError = false;
    m_flow = AppFlow::CharacterSelect;
}

void ClientApp::refreshCharacterList()
{
    if (m_startup.selectedServer < 0 || m_startup.selectedServer >= static_cast<int>(m_startup.servers.size()))
    {
        m_startup.characters.clear();
        m_startup.selectedCharacter = -1;
        return;
    }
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

void ClientApp::createStartupCharacter()
{
    if (m_startup.selectedServer < 0 || m_startup.selectedServer >= static_cast<int>(m_startup.servers.size()))
        return;
    const std::string name = trim(m_startup.newCharName);
    std::string err;
    if (!validCharacterName(name, err))
    {
        m_startup.charStatus = err;
        m_startup.charError = true;
        return;
    }
    for (size_t i = 0; i < m_startup.characters.size(); ++i)
    {
        if (m_startup.characters[i].name == name)
        {
            m_startup.selectedCharacter = static_cast<int>(i);
            m_startup.newCharName.clear();
            m_startup.charStatus = std::format("Selected existing character '{}'.", name);
            m_startup.charError = false;
            return;
        }
    }
    CharacterSummary cs;
    cs.id = name;
    cs.name = name;
    m_startup.characters.push_back(std::move(cs));
    m_startup.selectedCharacter = static_cast<int>(m_startup.characters.size()) - 1;
    m_startup.newCharName.clear();
    m_startup.charStatus = std::format("Added '{}' locally. Character state is loaded from the server on connect.", name);
    m_startup.charError = false;
    const ServerEntry& s = m_startup.servers[static_cast<size_t>(m_startup.selectedServer)];
    saveCharacters(m_assets.paths.cacheRoot, serverKey(s), m_startup.characters);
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
    // ---- Login ----
    if (ui::Node* r = m_ui.screen("login"))
    {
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
        if (ui::Node* pass = r->find("login.pass"))
        {
            pass->edit.setText(m_startup.password);
            pass->onChange = [this](const std::string& t) { m_startup.password = t; };
            pass->onSubmit = [this](const std::string& t)
            {
                m_startup.password = t;
                submitStartupLogin();
            };
        }
        if (ui::Node* rem = r->find("login.remember"))
        {
            rem->checked = m_startup.rememberAccount;
            rem->onClick = [this] { m_startup.rememberAccount = !m_startup.rememberAccount; };
        }
        if (ui::Node* b = r->find("login.submit"))
            b->onClick = [this] { submitStartupLogin(); };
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
                if (!m_startup.masterUrl.empty() && !m_startup.sessionToken.empty())
                    net::masterLogout(m_startup.masterUrl, m_startup.sessionToken);
                m_startup.accountId.clear();
                m_startup.sessionToken.clear();
                m_startup.password.clear();
                m_flow = AppFlow::Login;
            };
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
                if (m_flow == AppFlow::Connecting) m_net.disconnect(net::DisconnectReason::ClientQuit, 0);
                m_flow = AppFlow::ServerSelect;
            };
        if (ui::Node* b = r->find("chars.quit"))
            b->onClick = [this] { m_quitRequested = true; };
        if (ui::Node* inp = r->find("chars.new_name"))
        {
            inp->edit.setText(m_startup.newCharName);
            inp->onChange = [this](const std::string& t) { m_startup.newCharName = t; };
            inp->onSubmit = [this](const std::string& t)
            {
                m_startup.newCharName = t;
                createStartupCharacter();
            };
        }
        if (ui::Node* b = r->find("chars.create"))
            b->onClick = [this] { createStartupCharacter(); };
        if (ui::Node* b = r->find("chars.enter"))
            b->onClick = [this] { enterWorldFromStartup(); };
    }
}

void ClientApp::updateStartupUi()
{
    const bool showLogin = (m_flow == AppFlow::Login);
    const bool showServers = (m_flow == AppFlow::ServerSelect);
    const bool showChars = (m_flow == AppFlow::CharacterSelect || m_flow == AppFlow::Connecting);
    m_ui.show("login", showLogin);
    m_ui.show("server_select", showServers);
    m_ui.show("character_select", showChars);

    if (showLogin)
    {
        if (ui::Node* r = m_ui.screen("login"))
        {
            if (ui::Node* rem = r->find("login.remember")) rem->checked = m_startup.rememberAccount;
            if (ui::Node* st = r->find("login.status"))
            {
                st->text = m_startup.loginStatus;
                st->style = m_startup.loginError ? "bad" : "small";
            }
            if (ui::Node* btn = r->find("login.submit")) btn->enabled = !trim(m_startup.username).empty();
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
                selBtn->enabled = (m_startup.selectedServer >= 0 && m_startup.selectedServer < static_cast<int>(m_startup.servers.size()));
            if (ui::Node* list = r->find("servers.list"))
            {
                std::string key = std::format("{}|", m_startup.selectedServer);
                for (const auto& s : m_startup.servers)
                    key += std::format("{}:{}:{}:{}:{};", s.name, s.host, s.port, s.status, s.pingMs);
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
                        auto name = uih::label(s.name, sel ? "bold" : "default");
                        name->size.x = 220.0f;
                        auto region = uih::label(s.region, "small");
                        region->size.x = 80.0f;
                        auto status = uih::label(s.status, s.status == "Online" ? "good" : (s.status == "Offline" ? "bad" : "small"));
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
                std::string key = std::format("{}|{}|", m_startup.selectedCharacter, connecting ? 1 : 0);
                for (const auto& c : m_startup.characters)
                    key += std::format("{}:{}:{};", c.name, c.level, c.clsName);
                if (uih::changed(*list, key))
                {
                    if (m_startup.characters.empty())
                    {
                        list->add(uih::wrapped("No characters on this server yet. Enter a name below and click Create.", 280.0f, "small"));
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
                            const std::string sub = c.level > 0
                                ? std::format("Level {} {}", c.level, c.clsName.empty() ? "Adventurer" : c.clsName)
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
                    infoNode->text = c.level > 0
                        ? std::format("Level {} {} — {}", c.level, c.clsName.empty() ? "Adventurer" : c.clsName, c.zone.empty() ? "Unknown Zone" : c.zone)
                        : "Character details are loaded from the server when you enter the world.";
                }
                else
                {
                    infoNode->text = "Create or select a character to enter the world.";
                }
            }
            if (ui::Node* preview = r->find("chars.preview"))
                preview->image = m_startup.previewImage;
            if (ui::Node* inp = r->find("chars.new_name"))
            {
                inp->enabled = !connecting;
                if (m_startup.newCharName.empty() && !inp->edit.text().empty() && !connecting)
                    inp->edit.setText("");
            }
            if (ui::Node* createBtn = r->find("chars.create"))
                createBtn->enabled = !connecting;
            if (ui::Node* enterBtn = r->find("chars.enter"))
            {
                enterBtn->enabled = !connecting && m_startup.selectedCharacter >= 0 && m_startup.selectedCharacter < static_cast<int>(m_startup.characters.size());
                enterBtn->text = connecting ? "Connecting..." : "Enter World";
            }
            if (ui::Node* st = r->find("chars.status"))
            {
                st->text = m_startup.charStatus;
                st->style = m_startup.charError ? "bad" : "small";
            }
        }
    }
}

} // namespace bq::client
