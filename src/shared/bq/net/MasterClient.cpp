#include "bq/net/MasterClient.h"

#include "bq/core/Log.h"
#include "bq/core/VersionNumber.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <format>

namespace bq::net
{

using json = nlohmann::json;

namespace
{

std::string trimTrailingSlash(std::string s)
{
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s;
}

} // namespace

MasterClient::MasterClient(MasterServerConfig cfg, HttpFn http) : m_cfg(std::move(cfg)), m_http(std::move(http))
{
    m_cfg.url = trimTrailingSlash(m_cfg.url);
    m_cfg.maxCharacters = std::clamp<u32>(m_cfg.maxCharacters, 1, 32);
    m_cfg.heartbeatSeconds = std::clamp(m_cfg.heartbeatSeconds, 5.0, 300.0);
    if (!m_http) m_http = httpRequest;
}

MasterClient::~MasterClient()
{
    shutdown();
}

std::string MasterClient::endpoint(std::string_view path) const
{
    return m_cfg.url + std::string(path);
}

void MasterClient::start(u32 initialOnlinePlayers)
{
    if (m_running.exchange(true)) return;
    m_onlinePlayers.store(initialOnlinePlayers, std::memory_order_relaxed);
    m_worker = std::thread([this]()
    { workerLoop(); });
}

void MasterClient::shutdown()
{
    if (!m_running.exchange(false)) return;
    m_cv.notify_all();
    if (m_worker.joinable()) m_worker.join();
    unregisterNow();
}

u64 MasterClient::validateTokenAsync(std::string token)
{
    const u64 id = m_nextRequestId.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pendingValidations.emplace_back(id, std::move(token));
    }
    m_cv.notify_one();
    return id;
}

std::vector<TokenValidationResult> MasterClient::takeValidationResults()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<TokenValidationResult> out;
    out.swap(m_completedValidations);
    return out;
}

std::string MasterClient::serverId() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_serverId;
}

bool MasterClient::registerNow()
{
    json payload = {
        {"name", m_cfg.serverName},
        {"host", m_cfg.publicHost},
        {"port", m_cfg.port},
        {"region", m_cfg.region},
        {"max_players", m_cfg.maxPlayers},
        {"online_players", m_onlinePlayers.load(std::memory_order_relaxed)},
        {"max_characters", m_cfg.maxCharacters},
        {"public_key", m_cfg.publicKey},
        {"version", m_cfg.version},
        {"protocol", m_cfg.protocolVersion},
        {"content_hash", m_cfg.contentHash ? std::format("{:016x}", m_cfg.contentHash) : std::string()},
    };
    HttpRequest req;
    req.method = "POST";
    req.url = endpoint("/servers/register");
    req.bearerToken = m_cfg.serverSecret;
    req.body = payload.dump();

    const HttpResponse res = m_http(req);
    if (!res.is2xx())
    {
        BQ_LOG_WARN("master", "register failed (status {}): {}", res.statusCode, res.error.empty() ? res.body : res.error);
        m_registered.store(false, std::memory_order_relaxed);
        return false;
    }

    try
    {
        const json j = json::parse(res.body);
        const std::string id = j.value("serverId", "");
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_serverId = id;
        }
        m_registered.store(true, std::memory_order_relaxed);
        BQ_LOG_INFO("master", "registered with {} as '{}' (maxCharacters={})", m_cfg.url, id, m_cfg.maxCharacters);
        return true;
    }
    catch (const std::exception& e)
    {
        BQ_LOG_WARN("master", "register response parse failed: {}", e.what());
        m_registered.store(false, std::memory_order_relaxed);
        return false;
    }
}

bool MasterClient::heartbeatNow()
{
    json payload = {
        {"online_players", m_onlinePlayers.load(std::memory_order_relaxed)},
    };
    HttpRequest req;
    req.method = "POST";
    req.url = endpoint("/servers/heartbeat");
    req.bearerToken = m_cfg.serverSecret;
    req.body = payload.dump();

    const HttpResponse res = m_http(req);
    if (res.is2xx()) return true;

    // Master server may have restarted or purged stale entry: re-register next.
    if (res.statusCode == 404)
    {
        BQ_LOG_WARN("master", "heartbeat returned 404; re-registering");
        m_registered.store(false, std::memory_order_relaxed);
        return registerNow();
    }

    BQ_LOG_WARN("master", "heartbeat failed (status {}): {}", res.statusCode, res.error.empty() ? res.body : res.error);
    return false;
}

void MasterClient::unregisterNow()
{
    const std::string id = serverId();
    if (!m_registered.load(std::memory_order_relaxed) || id.empty()) return;

    HttpRequest req;
    req.method = "DELETE";
    req.url = endpoint("/servers/" + id);
    req.bearerToken = m_cfg.serverSecret;

    const HttpResponse res = m_http(req);
    if (res.is2xx())
        BQ_LOG_INFO("master", "unregistered '{}' from {}", id, m_cfg.url);
    else
        BQ_LOG_WARN("master", "unregister failed (status {}): {}", res.statusCode, res.error.empty() ? res.body : res.error);

    m_registered.store(false, std::memory_order_relaxed);
}

TokenValidationResult MasterClient::validateTokenSync(const std::string& token, u64 requestId) const
{
    TokenValidationResult out;
    out.requestId = requestId;

    json payload = {{"token", token}};
    HttpRequest req;
    req.method = "POST";
    req.url = endpoint("/auth/validate");
    req.bearerToken = m_cfg.serverSecret;
    req.body = payload.dump();

    const HttpResponse res = m_http(req);
    if (!res.is2xx())
    {
        out.error = res.error.empty() ? ("HTTP " + std::to_string(res.statusCode) + ": " + res.body) : res.error;
        return out;
    }

    try
    {
        const json j = json::parse(res.body);
        out.valid = j.value("valid", false);
        if (out.valid)
        {
            out.playerId = j.value("playerId", "");
            out.displayName = j.value("displayName", "");
            out.expiresAt = j.value("expiresAt", i64{0});
        }
        else
        {
            out.reason = j.value("reason", std::string("invalid"));
        }
    }
    catch (const std::exception& e)
    {
        out.error = std::string("Invalid validate response JSON: ") + e.what();
    }
    return out;
}

void MasterClient::workerLoop()
{
    using Clock = std::chrono::steady_clock;
    registerNow();
    auto nextHeartbeat = Clock::now() + std::chrono::milliseconds(static_cast<i64>(m_cfg.heartbeatSeconds * 1000.0));

    while (m_running.load(std::memory_order_relaxed))
    {
        std::pair<u64, std::string> job;
        bool hasJob = false;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            if (m_pendingValidations.empty())
            {
                m_cv.wait_until(lock, nextHeartbeat, [this]()
                { return !m_running.load(std::memory_order_relaxed) || !m_pendingValidations.empty(); });
            }
            if (!m_pendingValidations.empty())
            {
                job = std::move(m_pendingValidations.front());
                m_pendingValidations.pop_front();
                hasJob = true;
            }
        }

        if (hasJob)
        {
            TokenValidationResult result = validateTokenSync(job.second, job.first);
            std::lock_guard<std::mutex> lock(m_mutex);
            m_completedValidations.push_back(std::move(result));
            continue;
        }

        if (!m_running.load(std::memory_order_relaxed)) break;

        if (Clock::now() >= nextHeartbeat)
        {
            if (m_registered.load(std::memory_order_relaxed))
                heartbeatNow();
            else
                registerNow();
            nextHeartbeat = Clock::now() + std::chrono::milliseconds(static_cast<i64>(m_cfg.heartbeatSeconds * 1000.0));
        }
    }
}

// ---- Client-facing Master Server API helpers (Milestone 5) ----

std::vector<std::string> fetchAuthProviders(std::string_view masterUrl, MasterClient::HttpFn http)
{
    if (!http) http = httpRequest;
    const std::string base = trimTrailingSlash(std::string(masterUrl));
    HttpRequest req;
    req.method = "GET";
    req.url = base + "/auth/providers";
    const HttpResponse res = http(req);
    if (!res.is2xx()) return {};
    try
    {
        const json j = json::parse(res.body);
        std::vector<std::string> out;
        if (j.contains("providers") && j["providers"].is_array())
            for (const auto& item : j["providers"])
                if (item.is_string()) out.push_back(item.get<std::string>());
        return out;
    }
    catch (const std::exception&)
    {
        return {};
    }
}

MasterServerListResult fetchMasterServers(std::string_view masterUrl, MasterClient::HttpFn http)
{
    MasterServerListResult out;
    if (!http) http = httpRequest;
    const std::string base = trimTrailingSlash(std::string(masterUrl));
    HttpRequest req;
    req.method = "GET";
    req.url = base + "/servers";
    const HttpResponse res = http(req);
    if (!res.is2xx())
    {
        out.error = res.error.empty() ? ("HTTP " + std::to_string(res.statusCode)) : res.error;
        return out;
    }
    try
    {
        const json j = json::parse(res.body);
        if (j.contains("servers") && j["servers"].is_array())
        {
            for (const auto& item : j["servers"])
            {
                if (!item.is_object()) continue;
                RemoteServerInfo info;
                info.id = item.value("id", "");
                info.name = item.value("name", info.id);
                info.host = item.value("host", "127.0.0.1");
                info.port = static_cast<u16>(std::clamp(item.value("port", 27015), 1, 65535));
                info.region = item.value("region", "Unknown");
                info.players = static_cast<u32>(std::max(0, item.value("players", 0)));
                info.maxPlayers = static_cast<u32>(std::max(1, item.value("maxPlayers", 128)));
                info.maxCharacters = static_cast<u32>(std::clamp(item.value("maxCharacters", 4), 1, 32));
                info.status = item.value("status", "Online");
                info.publicKey = item.value("publicKey", "");
                if (std::string v = item.value("version", ""); parseVersion(v)) info.version = std::move(v);
                info.protocolVersion = static_cast<u32>(std::max(0, item.value("protocol", 0)));
                const std::string hash = item.value("contentHash", "");
                const auto r = std::from_chars(hash.data(), hash.data() + hash.size(), info.contentHash, 16);
                if (r.ec != std::errc{} || r.ptr != hash.data() + hash.size()) info.contentHash = 0;
                out.servers.push_back(std::move(info));
            }
        }
        out.ok = true;
    }
    catch (const std::exception& e)
    {
        out.error = std::string("Invalid server list JSON: ") + e.what();
    }
    return out;
}

bool runsOtherVersion(const RemoteServerInfo& server, u32 protocolVersion, u64 contentHash)
{
    return (server.protocolVersion != 0 && server.protocolVersion != protocolVersion) || (server.contentHash != 0 && server.contentHash != contentHash);
}

std::optional<ClientRelease> fetchLatestRelease(std::string_view masterUrl, MasterClient::HttpFn http)
{
    if (!http) http = httpRequest;
    HttpRequest req;
    req.method = "GET";
    req.url = trimTrailingSlash(std::string(masterUrl)) + "/client/latest";
    const HttpResponse res = http(req);
    if (!res.is2xx()) return std::nullopt;
    try
    {
        const json j = json::parse(res.body);
        ClientRelease out;
        out.version = j.value("version", "");
        out.page = j.value("page", "");
        out.notes = j.value("notes", "");
        // The page is opened with a click: nothing but a web page may ever be behind it.
        if (!parseVersion(out.version) || !out.page.starts_with("https://")) return std::nullopt;
        for (const char c : out.page)
            if (static_cast<unsigned char>(c) <= ' ' || c == '"' || c == '\\') return std::nullopt;
        // The window has room for the 600 characters the Master Server takes, and no more.
        if (constexpr size_t kMost = 2400; out.notes.size() > kMost)
        {
            size_t cut = kMost;
            while (cut > 0 && (static_cast<unsigned char>(out.notes[cut]) & 0xC0) == 0x80) --cut; // whole letters only
            out.notes.resize(cut);
        }
        return out;
    }
    catch (const std::exception&)
    {
        return std::nullopt;
    }
}

MasterLoginResult masterDevLogin(std::string_view masterUrl, std::string_view userId, std::string_view displayName, MasterClient::HttpFn http)
{
    MasterLoginResult out;
    if (!http) http = httpRequest;
    const std::string base = trimTrailingSlash(std::string(masterUrl));
    json payload = {
        {"user_id", std::string(userId)},
        {"display_name", std::string(displayName)},
    };
    HttpRequest req;
    req.method = "POST";
    req.url = base + "/auth/dev/login";
    req.body = payload.dump();
    const HttpResponse res = http(req);
    if (!res.is2xx())
    {
        out.error = res.error.empty() ? ("Login failed (HTTP " + std::to_string(res.statusCode) + ")") : res.error;
        return out;
    }
    try
    {
        const json j = json::parse(res.body);
        out.token = j.value("token", "");
        log::hide(out.token); // whoever has it is this player
        out.playerId = j.value("playerId", "");
        out.displayName = j.value("displayName", "");
        out.expiresAt = j.value("expiresAt", i64{0});
        out.ok = !out.token.empty() && !out.playerId.empty();
        if (!out.ok) out.error = "Incomplete login response from Master Server";
    }
    catch (const std::exception& e)
    {
        out.error = std::string("Invalid login response JSON: ") + e.what();
    }
    return out;
}

MasterLoginStart masterLoginStart(std::string_view masterUrl, std::string_view provider, MasterClient::HttpFn http)
{
    MasterLoginStart out;
    if (!http) http = httpRequest;
    HttpRequest req;
    req.method = "POST";
    req.url = trimTrailingSlash(std::string(masterUrl)) + "/auth/login/start";
    req.body = json{{"provider", std::string(provider)}}.dump();
    const HttpResponse res = http(req);
    if (!res.is2xx())
    {
        if (!res.error.empty())
            out.error = "The login service couldn't be reached (" + res.error + ")";
        else if (res.statusCode == 404)
            out.error = std::format("Signing in with {} isn't available here.", provider);
        else if (res.statusCode == 429 || res.statusCode == 503)
            out.error = "Too many sign-ins right now. Wait a minute and try again.";
        else
            out.error = std::format("The login service refused (HTTP {})", res.statusCode);
        return out;
    }
    try
    {
        const json j = json::parse(res.body);
        out.code = j.value("code", "");
        out.userCode = j.value("userCode", "").substr(0, 16);
        out.pollKey = j.value("pollKey", "");
        log::hide(out.pollKey);
        out.url = j.value("url", "");
        out.expiresAt = j.value("expiresAt", i64{0});
        out.pollSeconds = std::clamp(j.value("pollSeconds", 2), 1, 30);
        out.ok = !out.code.empty() && !out.pollKey.empty() && (out.url.starts_with("https://") || out.url.starts_with("http://"));
        if (!out.ok) out.error = "Incomplete login response from the Master Server";
    }
    catch (const std::exception& e)
    {
        out.error = std::string("Invalid login response JSON: ") + e.what();
    }
    return out;
}

MasterLoginPoll masterLoginPoll(std::string_view masterUrl, std::string_view code, std::string_view pollKey, MasterClient::HttpFn http)
{
    MasterLoginPoll out;
    if (!http) http = httpRequest;
    HttpRequest req;
    req.method = "POST";
    req.url = trimTrailingSlash(std::string(masterUrl)) + "/auth/login/poll";
    req.body = json{{"code", std::string(code)}, {"pollKey", std::string(pollKey)}}.dump();
    const HttpResponse res = http(req);
    if (!res.is2xx())
    {
        if (res.statusCode == 404)
            out.login.error = "The login service doesn't know this sign-in any more.";
        else
            out.login.error = res.error.empty() ? std::format("HTTP {}", res.statusCode) : res.error;
        return out;
    }
    try
    {
        const json j = json::parse(res.body);
        const std::string status = j.value("status", "");
        if (status == "pending") out.state = MasterLoginState::Pending;
        else if (status == "expired") out.state = MasterLoginState::Expired;
        else if (status == "failed")
        {
            out.state = MasterLoginState::Failed;
            out.login.error = j.value("error", "Sign-in failed");
        }
        else if (status == "done")
        {
            out.login.token = j.value("token", "");
            log::hide(out.login.token);
            out.login.playerId = j.value("playerId", "");
            out.login.displayName = j.value("displayName", "");
            out.login.expiresAt = j.value("expiresAt", i64{0});
            out.login.ok = !out.login.token.empty() && !out.login.playerId.empty();
            out.state = out.login.ok ? MasterLoginState::Done : MasterLoginState::Error;
            if (!out.login.ok) out.login.error = "Incomplete login response from the Master Server";
        }
        else
            out.login.error = "Unexpected login status '" + status + "'";
    }
    catch (const std::exception& e)
    {
        out.login.error = std::string("Invalid login response JSON: ") + e.what();
    }
    return out;
}

bool masterLogout(std::string_view masterUrl, std::string_view token, MasterClient::HttpFn http)
{
    if (masterUrl.empty() || token.empty()) return false;
    if (!http) http = httpRequest;
    const std::string base = trimTrailingSlash(std::string(masterUrl));
    HttpRequest req;
    req.method = "POST";
    req.url = base + "/auth/logout";
    req.bearerToken = std::string(token);
    const HttpResponse res = http(req);
    return res.is2xx();
}

} // namespace bq::net
