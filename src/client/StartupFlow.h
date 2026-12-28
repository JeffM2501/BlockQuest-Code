#pragma once
// Startup menu state machine and backend-hook data types (Login -> Server Select -> Character Select).
// All three stages currently run against local stubs so real auth, realm-directory, and character
// roster services can plug in later without reworking the UI screens.
#include "bq/core/Types.h"
#include "bq/model/AppearanceCatalog.h"
#include "bq/net/MasterClient.h"
#include "bq/net/Protocol.h"

#include <filesystem>
#include <future>
#include <optional>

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
    std::string publicKey; // Stage 16: the identity key the directory lists (64 hex digits; "" = none)
    // Stage 17 milestone 11: a listed server that would refuse this game can't be picked.
    std::string version;       // "0.17.0"; "" = not known
    bool otherVersion = false;
};

struct CharacterSummary
{
    std::string id;
    std::string name;
    u32 level = 0;       // 0 = unknown / local stub
    std::string clsName; // empty = unassigned / local stub
    std::string zone;
    std::vector<u8> appearance; // Stage 16: an encoded EntityAppearance from the server's list
    // Key-mode servers: the create screen's choices, given once the new character is in.
    std::string pendingClass;
    std::optional<model::CharacterLook> pendingLook;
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
    // Stage 16 milestone 5: signing in through the Master Server in the browser.
    std::vector<std::string> providers; // what the Master Server offers ("google", "github", "discord", "dev")
    struct BrowserLogin
    {
        std::string provider, code, pollKey, url;
        double until = 0.0;    // stop waiting (frame time)
        double nextPoll = 0.0; // frame time
        double every = 2.0;
    };
    std::optional<BrowserLogin> browserLogin;
    std::future<net::MasterLoginPoll> loginPoll; // the poll in flight
    // Stage 17 milestone 11: questions to the Master Server on their way. The screens never wait for them.
    std::future<std::vector<std::string>> askedProviders;
    std::future<std::optional<net::ClientRelease>> askedRelease;
    std::future<net::MasterServerListResult> askedServers;
    std::optional<net::ClientRelease> newRelease; // a later version than this one: the notice shows it

    // Server select
    std::vector<ServerEntry> servers;
    int selectedServer = -1;
    std::string directHost;
    std::string serverStatus;
    bool serverError = false;

    // Character select
    std::vector<CharacterSummary> characters;
    int selectedCharacter = -1;
    std::string charStatus;
    bool charError = false;
    std::string previewImage; // UI image name (or empty)

    // Stage 16 milestone 4: signed in through the Master Server, the list is the server's lobby.
    bool lobby = false;        // this server's list comes from its character lobby
    bool lobbyWaiting = false; // asked the lobby something; waiting for its answer
    u32 maxSlots = 0;          // the server's character limit (0 = unknown)
    std::string selectedKey;   // keeps the selection across new lists
    // The delete confirmation: the name typed.
    bool confirmDelete = false;
    std::string deleteTyped;
    // Stage 16 milestone 7: claiming a key file's character: its name, and which key file.
    bool claiming = false;
    std::string claimName;
    std::vector<std::filesystem::path> claimKeys; // this server's first
    size_t claimKey = 0;
    bool claimTried = false; // --claim
    bool enterTried = false; // --enter
    // The create screen.
    bool creating = false;
    std::string createName;
    std::string createClass;
    model::CharacterLook createLook;
    std::string createStatus;
    bool createError = false;
    std::string figureKey; // what the preview image holds
};

} // namespace bq::client
