#pragma once
// Game-server client for the BlockQuest Master Server (registration, heartbeats, async token validation).
// All HTTP calls run on a dedicated background thread so the 20 Hz simulation tick never blocks.
#include "bq/core/Types.h"
#include "bq/net/HttpClient.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace bq::net
{

struct MasterServerConfig
{
    std::string url;               // e.g. "http://127.0.0.1:8080" or "https://auth.yourdomain.com"
    std::string serverSecret;      // approved server key (from manage_servers.py / BQ_SERVER_SECRET)
    std::string serverName = "BlockQuest Server";
    std::string publicHost = "127.0.0.1";
    u16 port = 27015;
    std::string region = "Local";
    u32 maxPlayers = 128;
    u32 maxCharacters = 4;         // configurable character slots per player on this server
    std::string publicKey;         // Stage 16: the identity key's 64 hex digits, listed for clients
    double heartbeatSeconds = 30.0;
    // Stage 17 milestone 11: what a game must have in common with this server to join it.
    std::string version;           // BQ_VERSION, to name it to players
    u32 protocolVersion = 0;
    u64 contentHash = 0;
};

struct TokenValidationResult
{
    u64 requestId = 0;
    bool valid = false;
    std::string playerId;
    std::string displayName;
    i64 expiresAt = 0;
    std::string reason; // Stage 16: when not valid: "expired", "banned" or "invalid"
    std::string error; // non-empty on network/HTTP failure
};

class MasterClient
{
public:
    using HttpFn = std::function<HttpResponse(const HttpRequest&)>;

    explicit MasterClient(MasterServerConfig cfg, HttpFn http = httpRequest);
    ~MasterClient();

    MasterClient(const MasterClient&) = delete;
    MasterClient& operator=(const MasterClient&) = delete;

    // Starts the background thread and immediately queues POST /servers/register.
    void start(u32 initialOnlinePlayers = 0);

    // Stops the background thread and sends DELETE /servers/{serverId} if registered.
    void shutdown();

    // Thread-safe: updates the online player count reported in the next heartbeat.
    void setOnlinePlayers(u32 count) { m_onlinePlayers.store(count, std::memory_order_relaxed); }

    // Queues POST /auth/validate on the background thread. Returns a correlation requestId.
    u64 validateTokenAsync(std::string token);

    // Drains completed token validation results (call from the tick thread; never blocks).
    std::vector<TokenValidationResult> takeValidationResults();

    // Returns the server_id assigned by the Master Server on register (empty until registered).
    std::string serverId() const;
    bool isRegistered() const { return m_registered.load(std::memory_order_relaxed); }

    // Synchronous helper (used by tests and CLI tools).
    TokenValidationResult validateTokenSync(const std::string& token, u64 requestId = 0) const;

private:
    std::string endpoint(std::string_view path) const;
    bool registerNow();
    bool heartbeatNow();
    void unregisterNow();
    void workerLoop();

    MasterServerConfig m_cfg;
    HttpFn m_http;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_registered{false};
    std::atomic<u32> m_onlinePlayers{0};
    std::atomic<u64> m_nextRequestId{1};

    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::string m_serverId;
    std::deque<std::pair<u64, std::string>> m_pendingValidations;
    std::vector<TokenValidationResult> m_completedValidations;
    std::thread m_worker;
};

// ---- Client-facing Master Server API helpers (Milestone 5) ----

struct RemoteServerInfo
{
    std::string id;
    std::string name;
    std::string host;
    u16 port = 27015;
    std::string region;
    u32 players = 0;
    u32 maxPlayers = 128;
    u32 maxCharacters = 4;
    std::string status = "Online";
    std::string publicKey; // Stage 16: its identity key (64 hex digits; "" = not listed)
    // Stage 17 milestone 11. An older server lists none of them.
    std::string version;     // "0.17.0"
    u32 protocolVersion = 0; // 0 = not listed
    u64 contentHash = 0;     // 0 = not listed
};

// Whether a listed server would refuse a game with this protocol and content (docs/UPDATES.md).
// One that doesn't say is given the benefit of the doubt.
bool runsOtherVersion(const RemoteServerInfo& server, u32 protocolVersion, u64 contentHash);

struct MasterLoginResult
{
    bool ok = false;
    std::string token;
    std::string playerId;
    std::string displayName;
    i64 expiresAt = 0;
    std::string error;
};

struct MasterServerListResult
{
    bool ok = false;
    std::vector<RemoteServerInfo> servers;
    std::string error;
};

// Calls GET /auth/providers on the Master Server.
std::vector<std::string> fetchAuthProviders(std::string_view masterUrl, MasterClient::HttpFn http = httpRequest);

// Calls GET /servers on the Master Server.
MasterServerListResult fetchMasterServers(std::string_view masterUrl, MasterClient::HttpFn http = httpRequest);

// Stage 17 milestone 11: the newest version of the game (GET /client/latest).
struct ClientRelease
{
    std::string version; // "0.18.0"
    std::string page;    // where to get it: always https://
    std::string notes;   // what's new, for the player to read; may be empty
};
// Nothing when the Master Server can't be reached, knows of no version, or answers something odd:
// none of that may keep anyone from playing.
std::optional<ClientRelease> fetchLatestRelease(std::string_view masterUrl, MasterClient::HttpFn http = httpRequest);

// Calls POST /auth/dev/login (only succeeds when Master Server has ALLOW_DEV_LOGIN=true).
MasterLoginResult masterDevLogin(
    std::string_view masterUrl, std::string_view userId, std::string_view displayName, MasterClient::HttpFn http = httpRequest);

// Stage 16 milestone 5: signing in from the game. Start a login with a provider ("google",
// "github", "discord", or "dev" on development Master Servers), open `url` in the browser, and
// poll with the code and poll key every `pollSeconds` until it's done, failed or expired.
struct MasterLoginStart
{
    bool ok = false;
    std::string code;
    std::string userCode; // short, on the browser's page too: the player sees that they belong together ("" from an older Master Server)
    std::string pollKey;  // only this game knows it: the browser sees the code alone
    std::string url;
    i64 expiresAt = 0;
    int pollSeconds = 2;
    std::string error;
};
MasterLoginStart masterLoginStart(std::string_view masterUrl, std::string_view provider, MasterClient::HttpFn http = httpRequest);

enum class MasterLoginState : u8
{
    Pending,
    Done,
    Failed,  // refused (a ban, the provider said no): `login.error` says why
    Expired, // nobody signed in in time
    Error,   // the Master Server couldn't be asked, or didn't know the code
};
struct MasterLoginPoll
{
    MasterLoginState state = MasterLoginState::Error;
    MasterLoginResult login; // Done: the session; Failed and Error: login.error
};
MasterLoginPoll masterLoginPoll(std::string_view masterUrl, std::string_view code, std::string_view pollKey,
    MasterClient::HttpFn http = httpRequest);

// Calls POST /auth/logout to revoke a session token on the Master Server.
bool masterLogout(std::string_view masterUrl, std::string_view token, MasterClient::HttpFn http = httpRequest);

} // namespace bq::net
