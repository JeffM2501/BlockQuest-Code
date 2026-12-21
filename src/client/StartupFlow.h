#pragma once
// Startup menu state machine and backend-hook data types (Login -> Server Select -> Character Select).
// All three stages currently run against local stubs so real auth, realm-directory, and character
// roster services can plug in later without reworking the UI screens.
#include "bq/core/Types.h"
#include "bq/net/Protocol.h"

#include <string>
#include <vector>

namespace bq::client
{

enum class AppFlow : u8
{
    Login,
    ServerSelect,
    CharacterSelect,
    Connecting,
    InGame,
    OfflinePreview, // Debug/Dev only (--no-connect)
};

inline bool isStartupMenu(AppFlow f)
{
    return f == AppFlow::Login || f == AppFlow::ServerSelect || f == AppFlow::CharacterSelect || f == AppFlow::Connecting;
}

struct LoginRequest
{
    std::string username;
    std::string password;
    bool rememberAccount = true;
};

struct LoginResult
{
    bool ok = false;
    std::string accountId;
    std::string sessionToken; // unused until auth backend exists
    std::string error;
};

struct ServerEntry
{
    std::string id;
    std::string name;
    std::string host = "127.0.0.1";
    u16 port = net::kDefaultPort;
    std::string region = "Local";
    std::string status = "Unknown"; // "Online", "Offline", "Maintenance", "Unknown"
    std::string population = "—";
    int pingMs = -1; // -1 = not probed
};

struct CharacterSummary
{
    std::string id;
    std::string name;
    u32 level = 0;       // 0 = unknown / local stub
    std::string clsName; // empty = unassigned / local stub
    std::string zone;
};

struct StartupState
{
    bool enabled = false; // true in Release (BQ_SHIPPING) or with --startup-menu
    std::string masterUrl; // optional Master Server URL (--master-url)

    // Login
    std::string username;
    std::string password;
    bool rememberAccount = true;
    std::string accountId;
    std::string sessionToken;
    std::string loginStatus;
    bool loginError = false;

    // Server select
    std::vector<ServerEntry> servers;
    int selectedServer = -1;
    std::string directHost;
    std::string serverStatus;
    bool serverError = false;

    // Character select
    std::vector<CharacterSummary> characters;
    int selectedCharacter = -1;
    std::string newCharName;
    std::string charStatus;
    bool charError = false;
    std::string previewImage; // UI image name (or empty)
};

} // namespace bq::client
