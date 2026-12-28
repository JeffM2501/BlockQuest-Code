#include "ClientApp.h"

#include "EmbeddedAssets.h"
#include "ImGuiGlue.h"
#include "bq/core/Clock.h"
#include "bq/core/FrameWatch.h"
#include "bq/core/Crash.h"
#include "bq/core/Log.h"
#include "bq/core/Sha256.h"
#include "bq/world/Water.h"
#include "bq/worldgen/WorldPreview.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/geometric.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>

namespace bq::client
{
namespace
{

constexpr float kPhysicsStep = 1.0f / 60.0f;
constexpr float kPi = 3.14159265f;
constexpr double kFreezeMs = 250.0; // frames this long are logged with what they did

const char* buildFlavor()
{
#if defined(BQ_SHIPPING)
    return "Release";
#elif defined(BQ_DEBUG)
    return "Debug";
#else
    return "Dev";
#endif
}

// "host:port" or "host"
void parseEndpoint(const std::string& s, std::string& host, u16& port)
{
    const auto colon = s.rfind(':');
    if (colon == std::string::npos)
    {
        if (!s.empty()) host = s;
        return;
    }
    host = s.substr(0, colon);
    unsigned p = port;
    std::from_chars(s.data() + colon + 1, s.data() + s.size(), p);
    port = static_cast<u16>(p);
}

ImVec4 stateColor(net::ConnectionState s)
{
    switch (s)
    {
        case net::ConnectionState::Connected: return {0.4f, 1.0f, 0.4f, 1.0f};
        case net::ConnectionState::Connecting:
        case net::ConnectionState::Handshaking:
        case net::ConnectionState::Lobby: return {1.0f, 0.9f, 0.3f, 1.0f};
        default: return {1.0f, 0.45f, 0.4f, 1.0f};
    }
}

const char* shapeName(VoxelShape s)
{
    switch (s)
    {
        case VoxelShape::Empty: return "empty";
        case VoxelShape::Full: return "full";
        case VoxelShape::Partial: return "partial";
        case VoxelShape::Ramp: return "ramp";
        case VoxelShape::InnerCorner: return "inner corner";
        case VoxelShape::OuterCorner: return "outer corner";
    }
    return "?";
}

const char* orientName(Orientation o)
{
    static const char* names[] = {"N", "E", "S", "W"};
    return names[static_cast<int>(o) & 3];
}

const char* markerName(StampMarkerType t)
{
    switch (t)
    {
        case StampMarkerType::MobSpawn: return "mob_spawn";
        case StampMarkerType::LootChest: return "loot_chest";
        case StampMarkerType::NpcAnchor: return "npc_anchor";
        case StampMarkerType::CraftingStation: return "crafting_station";
        case StampMarkerType::Custom: return "custom";
        case StampMarkerType::Interactive: return "interactive";
    }
    return "?";
}

} // namespace

// ---- setup ----------------------------------------------------------------------------------

bool ClientApp::init()
{
    BQ_LOG_INFO("client", "BlockQuest client starting ({} build)", buildFlavor());
    if (!vfs::initAssetSystem(m_assets, m_cli, makeEmbeddedSource())) return false;

    std::string err;
    auto content = loadGameContent(m_assets.vfs, &err);
    if (!content)
    {
        BQ_LOG_ERROR("client", "content load failed: {}", err);
        return false;
    }
    m_content = std::move(*content);
    // --only-stamp ID (the Editor's "Test in game", offline): every POI in the world is that stamp,
    // in any biome, so one is always close; dungeon rooms stay for dungeon layouts.
    if (auto only = m_cli.get("only-stamp"))
    {
        StampLibrary lib;
        bool found = false;
        for (const auto& st : m_content.stamps.stamps())
        {
            if (st.meta.isDungeonRoom()) lib.add(st);
            else if (st.meta.id == *only)
            {
                CookedStamp copy = st;
                copy.meta.placement.biomes.clear();
                copy.meta.placement.weight = 1.0f;
                lib.add(std::move(copy));
                found = true;
            }
        }
        if (found)
        {
            m_content.stamps = std::move(lib);
            m_content.worldgen.params.towns.enabled = false; // their parts are gone from the library
        }
        else BQ_LOG_WARN("client", "--only-stamp: no stamp '{}'", *only);
    }

    // --only-town ID (the Editor's Town tab "Test in game", offline): every town is that type, in
    // any biome, and towns are as common as they can be (its relief limits still apply).
    if (auto only = m_cli.get("only-town"))
    {
        auto& towns = m_content.worldgen.towns;
        if (towns.find(*only))
        {
            towns.keepOnly(*only, true);
            m_content.worldgen.params.towns.density = 1.0f;
            for (auto& b : m_content.worldgen.biomes) b.townDensity = 1.0f;
        }
        else BQ_LOG_WARN("client", "--only-town: no town type '{}'", *only);
    }

    loadSettings(); // Stage 17: settings.json and the flags that win over it (docs/SETTINGS.md)

    // --ui-screenshot DIR: the game UI's screens drawn offline (no window or GPU needed).
    if (m_cli.has("ui-screenshot"))
    {
        initGameplayClient();
        initGameUi();
        // A local world for the minimap, with the block colours from the textures.
        m_jobs = std::make_unique<JobSystem>();
        m_world = std::make_unique<ClientWorld>(m_content, *m_jobs);
        m_world->reset(m_content.config.worldSeed);
        if (auto atlas = buildBlockAtlas(m_assets.vfs, 8192, &err)) setMapBlockColors(*atlas, m_content.blocks);
        return m_uiReady;
    }

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS))
    {
        BQ_LOG_ERROR("client", "SDL_Init failed: {}", SDL_GetError());
        return false;
    }
    m_sdlReady = true;
    const int w = m_cli.getIntOr("width", 1280), h = m_cli.getIntOr("height", 720);
    m_windowMode = m_settings.index(Opt::WindowMode) == 0 ? 0 : 1; // full screen from the first frame; applyAllSettings does the rest
    m_window = SDL_CreateWindow("BlockQuest", w, h, (m_windowMode ? SDL_WINDOW_FULLSCREEN : 0) | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | (m_cli.has("hidden") ? SDL_WINDOW_HIDDEN : 0));
    if (!m_window)
    {
        BQ_LOG_ERROR("client", "SDL_CreateWindow failed: {}", SDL_GetError());
        return false;
    }
#if defined(BQ_DEBUG)
    const bool gpuDebug = !m_cli.has("no-gpu-debug");
#else
    const bool gpuDebug = m_cli.has("gpu-debug");
#endif
    m_firstPersonArms = m_cli.has("first-person-arms");
    m_bench.observe = m_cli.has("bench-observe");
    m_bench.active = m_cli.has("bench") || m_bench.observe;
    m_bench.duration = static_cast<float>(std::max(5, m_cli.getIntOr(m_bench.observe ? "bench-observe" : "bench", 60)));
    m_bench.minPlayers = static_cast<u32>(std::max(0, m_cli.getIntOr("bench-min-players", 32)));
    if (!m_renderer.init(m_window, m_assets.vfs, m_cli.getOr("gpu-driver", ""), gpuDebug, m_content.blockRegistry, m_settings.on(Opt::Vsync)))
        return false;
    m_renderer.loadColorGrade(m_assets.vfs);
    SDL_SetWindowTitle(m_window, std::format("BlockQuest [{} | {}]", buildFlavor(), m_renderer.driverName()).c_str());
    rebuildAtlas(true);
    initGameplayClient();
    initModels();
#if !defined(BQ_SHIPPING)
    m_textureWatch = std::make_unique<vfs::FileWatcher>(m_assets.vfs);
    m_textureWatch->watchDirectory("assets:/textures/blocks", ".png");
    m_textureWatch->watchDirectory("assets:/data/blocks", ".json");
    m_textureWatch->watchDirectory("assets:/render", ".json"); // grading.json: re-graded live
    m_textureWatch->startBackground(); // scans off the main thread (no hitch every half second)
#endif

    if (!imguiInit(m_window, m_renderer)) // no imgui.ini dropped into the working dir
    {
        BQ_LOG_ERROR("client", "Dear ImGui failed to start");
        return false;
    }
    m_imguiReady = true;
    initGameUi();
    initAudio();
    initVfx();

    m_jobs = std::make_unique<JobSystem>();
    if (m_models) m_models->preload(*m_jobs);
    m_world = std::make_unique<ClientWorld>(m_content, *m_jobs);
    applyAllSettings();
    BQ_LOG_INFO("client", "world: {} worker threads, view radius {} columns", m_jobs->workerCount(), m_world->viewRadius());

    const u64 seed = m_cli.has("seed") ? std::stoull(m_cli.getOr("seed", "0")) : m_content.config.worldSeed;
    startWorld(seed);

    parseEndpoint(m_cli.getOr("connect", "127.0.0.1"), m_host, m_port);
    if (m_port == net::kDefaultPort) m_port = m_content.config.defaultPort;
    m_playerName = m_cli.getOr("name", std::format("dev{}", SDL_GetTicks() % 1000));
    m_protocolVersion = static_cast<u32>(m_cli.getIntOr("protocol-override", static_cast<int>(net::kProtocolVersion)));
    // Startup menus: enabled by default in Release (BQ_SHIPPING), opt-in via --startup-menu in Dev/Debug.
#if defined(BQ_SHIPPING)
    m_startup.enabled = !m_bench.active; // nobody is there to sign in for a benchmark (--bench, --bench-observe)
#else
    m_startup.enabled = m_cli.has("startup-menu") || m_cli.has("start-screen");
#endif
    initStartupState();
    if (m_startup.enabled)
    {
        const std::string startScreen = m_cli.getOr("start-screen", "login");
        if (startScreen == "servers") m_flow = AppFlow::ServerSelect;
        else if (startScreen == "characters") m_flow = AppFlow::CharacterSelect;
        else m_flow = AppFlow::Login;
        // Stage 16 milestone 5: still signed in from last time.
        if (m_flow == AppFlow::Login && !m_startup.sessionToken.empty())
        {
            refreshServerList();
            m_flow = AppFlow::ServerSelect;
        }
        bindStartupUi();
        // --sign-in PROVIDER (Dev, tests): start signing in at once (with --no-browser the page's
        // address goes to the log instead of the browser).
        if (const auto p = m_cli.get("sign-in"); p && !p->empty() && m_flow == AppFlow::Login) startBrowserLogin(*p);
        // Stage 16 milestone 4 (Dev, tests): --start-screen characters --connect host:port
        // --session-token T opens that server's character lobby without the login and server screens.
        if (const auto t = m_cli.get("session-token"); t && !t->empty() && startScreen == "characters")
        {
            m_startup.sessionToken = *t;
            // The directory's entry when the Master Server lists it (its key is checked), else a
            // direct one.
            int index = -1;
            for (size_t i = 0; i < m_startup.servers.size(); ++i)
                if (m_startup.servers[i].host == m_host && m_startup.servers[i].port == m_port) index = static_cast<int>(i);
            if (index < 0)
            {
                ServerEntry direct;
                direct.id = std::format("{}:{}", m_host, m_port);
                direct.name = std::format("Direct ({})", direct.id);
                direct.host = m_host;
                direct.port = m_port;
                m_startup.servers = {direct};
                index = 0;
            }
            selectStartupServer(index);
        }
    }
    else
    {
        m_flow = AppFlow::OfflinePreview;
    }
    // Debug/screenshot helpers: --sun <elevation radians> --yaw/--pitch <degrees> --hide-overlay
    if (m_cli.has("sun")) m_sunElevation = std::stof(m_cli.getOr("sun", "0.85"));
    m_sunFixed = m_cli.has("sun");
    m_dayClock = m_content.config.day;
    m_dayHour = m_cli.has("time") ? DayClock::wrap(std::stod(m_cli.getOr("time", "8"))) : m_dayClock.startHour; // --time H (offline)
    m_dayAt = m_frameTime;
    if (m_cli.has("yaw")) m_yaw = glm::radians(std::stof(m_cli.getOr("yaw", "0")));
    if (m_cli.has("pitch")) m_pitch = glm::radians(std::stof(m_cli.getOr("pitch", "0")));
#if defined(BQ_DEV)
    m_devTools = !m_cli.has("no-dev-tools");
#else
    m_devTools = m_cli.has("dev-tools") || m_cli.has("debug-window");
#endif
    if (m_cli.has("debug-window")) m_showDebug = true; // open the F3 Debug window at start
    // --stall-demo (offline; with --spawn-town city): every Bazaar stall near you but one rented and
    // stocked with sample goods, and you stand in front of the nearest (screenshots of milestone 8).
    m_stallDemo = m_cli.has("stall-demo");
    if (m_cli.has("open-settings")) openSettings(m_cli.getOr("open-settings", "")); // --open-settings [TAB]: screenshots
    m_showMenu = m_cli.has("open-menu"); // --open-menu [help]: screenshots
    m_showHelp = m_cli.getOr("open-menu", "") == "help";
    m_autoWalk = m_cli.has("auto-walk");
    m_autoClimb = m_cli.has("auto-climb");
    // --vfx NAME [--vfx-tint #RRGGBB] [--vfx-radius R]: an effect looping in front of the camera.
    m_vfxDemoName = m_cli.getOr("vfx", "");
    if (auto c = parseColor(m_cli.getOr("vfx-tint", ""))) m_vfxDemoTint = *c;
    if (m_cli.has("vfx-radius")) m_vfxDemoRadius = std::stof(m_cli.getOr("vfx-radius", "3"));
    if (m_cli.has("vfx-ahead")) m_vfxDemoAhead = std::stof(m_cli.getOr("vfx-ahead", "4"));
    if (m_cli.has("vfx-every")) m_vfxDemoEvery = std::max(0.2f, std::stof(m_cli.getOr("vfx-every", "2")));
    {
        std::stringstream list(m_cli.getOr("auto-cast", ""));
        for (std::string id; std::getline(list, id, ',');)
            if (!id.empty()) m_autoCast.push_back(id);
    }
    if (m_cli.has("auto-cast-every")) m_autoCastEvery = std::max(0.3, std::stod(m_cli.getOr("auto-cast-every", "2")));
    m_hideUi = m_cli.has("hide-ui"); // screenshots of the world alone
    if (!m_cli.has("no-discord"))
    {
        std::string appId = m_cli.getOr("discord-app-id", "");
        if (appId.empty())
        {
            if (const char* env = std::getenv("BQ_DISCORD_APP_ID")) appId = env;
        }
        m_discord.init(std::move(appId));
    }
    if (!m_startup.enabled && !m_cli.has("no-connect") && (!m_bench.active || m_bench.observe))
    {
        m_flow = AppFlow::Connecting;
        connect();
    }
    return true;
}

DiscordActivity ClientApp::buildDiscordActivity() const
{
    DiscordActivity act;
    if (!online())
    {
        if (m_flow == AppFlow::Login)
        {
            act.details = "At Login";
            act.state = "BlockQuest";
            return act;
        }
        if (m_flow == AppFlow::ServerSelect)
        {
            act.details = "Selecting Server";
            act.state = "Main Menu";
            return act;
        }
        if (m_flow == AppFlow::CharacterSelect || m_flow == AppFlow::Connecting)
        {
            act.details = m_flow == AppFlow::Connecting ? "Connecting" : "Selecting Character";
            act.state = "Main Menu";
            return act;
        }
        act.details = m_game.inDungeon && !m_game.realmName.empty() ? std::format("Previewing {}", m_game.realmName) : "Offline Preview";
        act.state = "Main Menu";
        return act;
    }

    if (m_game.encounter && m_game.encounter->phase > 0 && !m_game.encounter->cleared && !m_game.encounter->name.empty())
        act.details = std::format("Fighting {}", m_game.encounter->name);
    else if (m_game.inDungeon && !m_game.realmName.empty())
        act.details = std::format("In {}", m_game.realmName);
    else if (!m_map.town.empty())
        act.details = std::format("In {}", m_map.town);
    else
        act.details = "Exploring the World";

    if (m_game.character)
    {
        const auto& ch = *m_game.character;
        const ClassDef* cls = ch.spec != 0 ? m_content.combat.classByHash(ch.spec) : nullptr;
        if (!cls && ch.cls != 0) cls = m_content.combat.classByHash(ch.cls);
        if (cls && !cls->name.empty())
            act.state = std::format("Level {} {}", ch.level, cls->name);
        else
            act.state = std::format("Level {}", ch.level);
    }
    else
    {
        act.state = "Online";
    }

    if (m_game.party && !m_game.party->members.empty())
    {
        act.partyId = std::format("bq-party-{}", m_game.party->partyId);
        act.partySize = static_cast<int>(m_game.party->members.size());
        act.partyMax = static_cast<int>(net::kMaxPartySize);
    }
    return act;
}

void ClientApp::rebuildAtlas(bool initial)
{
    std::vector<BlockDef> defs = m_content.blocks;
    if (!initial)
    {
        std::vector<BlockDef> fresh;
        for (const auto& path : m_assets.vfs.list("assets:/data/blocks"))
        {
            if (!path.ends_with(".json")) continue;
            auto res = parseBlockDefs(m_assets.vfs.readText(path).value_or(""));
            if (!res.ok())
            {
                BQ_LOG_WARN("textures", "{}: {} (keeping the previous texture mapping)", path, res.errors.front());
                return;
            }
            fresh.insert(fresh.end(), res.items.begin(), res.items.end());
        }
        defs = std::move(fresh);
    }
    const auto t0 = Clock::now();
    std::string err;
    auto atlas = buildBlockAtlas(m_assets.vfs, m_renderer.maxTextureSize(), &err);
    if (!atlas)
    {
        BQ_LOG_ERROR("textures", "block atlas failed: {}", err);
        return;
    }
    std::vector<std::string> warnings = atlas->warnings;
    const auto lookup = buildAtlasLookup(defs, *atlas, &warnings);
    setMapBlockColors(*atlas, defs);
    for (const auto& w : warnings) BQ_LOG_WARN("textures", "{}", w);
    if (m_renderer.setAtlas(*atlas, lookup))
    {
        m_atlasTiles = static_cast<u32>(atlas->ids.size());
        if (!initial) ++m_atlasReloads;
        BQ_LOG_INFO("textures", "{} {} textures in {:.1f} ms", initial ? "packed" : "hot-reloaded", atlas->ids.size() - 1,
            secondsSince(t0) * 1000.0);
    }
}

// The secret that proves this client owns its name on a server (ADR-0023): 32 random bytes made
// on first connect and kept in cache/client/identity/<host>_<port>.key. --key-file overrides the
// path (several clients with different names on one machine can share the default file: the key
// is per name on the server side, so sharing is harmless).
std::filesystem::path ClientApp::accountKeyFile(const std::string& host, u16 port) const
{
    if (m_cli.has("key-file")) return std::filesystem::path(m_cli.getOr("key-file", ""));
    std::string safe;
    for (char c : host) safe += (std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-') ? c : '_';
    return m_assets.paths.cacheRoot / "client" / "identity" / std::format("{}_{}.key", safe, port);
}

std::array<u8, net::kAccountKeySize> ClientApp::accountKeyFor(const std::string& host, u16 port)
{
    std::array<u8, net::kAccountKeySize> key{};
    const auto file = accountKeyFile(host, port);
    if (std::ifstream f(file, std::ios::binary); f)
    {
        f.read(reinterpret_cast<char*>(key.data()), static_cast<std::streamsize>(key.size()));
        if (f.gcount() == static_cast<std::streamsize>(key.size())) return key;
    }
    if (!secureRandomBytes(key))
    {
        BQ_LOG_ERROR("net", "no secure random source: cannot create an account key");
        return key;
    }
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(key.data()), static_cast<std::streamsize>(key.size()));
    if (!out) BQ_LOG_WARN("net", "could not save the account key to {}", file.generic_string());
    else BQ_LOG_INFO("net", "new account key saved to {}", file.generic_string());
    return key;
}

void ClientApp::connect(bool autoCharacter)
{
    net::ClientHello hello;
    hello.protocolVersion = m_protocolVersion;
    hello.contentHash = m_content.contentHash;
    hello.playerName = m_playerName;
    m_streamRadiusTold = m_world->viewRadius();
    hello.streamRadius = static_cast<u8>(m_streamRadiusTold);
    hello.accountKey = accountKeyFor(m_host, m_port);
    // Stage 16 milestone 2: a Master Server sign-in's token, for servers run with --auth master
    // (it travels only inside the encrypted session). --session-token overrides it (tests).
    if (const auto t = m_cli.get("session-token"); t && !t->empty()) hello.sessionToken = *t;
    else if (!m_startup.masterUrl.empty()) hello.sessionToken = m_startup.sessionToken;
    // --spawn x,z asks for a debug spawn (honoured only by servers run with --allow-debug-spawn).
    if (auto spawn = m_cli.get("spawn"); spawn && spawn->find(',') != std::string::npos)
    {
        hello.hasDebugSpawn = true;
        hello.debugSpawnX = std::stof(spawn->substr(0, spawn->find(','))) + 0.5f;
        hello.debugSpawnZ = std::stof(spawn->substr(spawn->find(',') + 1)) + 0.5f;
    }
    // Stage 16 (ADR-0031): trust a server's key on first sight and refuse one that changed, like
    // SSH. The list is cache/client/identity/known_servers.txt (--known-servers overrides).
    const std::string hostPort = std::format("{}:{}", m_host, m_port);
    // Stage 16 milestone 5: a server the Master Server lists must have the key listed with it.
    std::string listedKey;
    for (const auto& s : m_startup.servers)
        if (s.host == m_host && s.port == m_port && !s.publicKey.empty()) listedKey = s.publicKey;
    const auto knownFile = m_cli.has("known-servers") ? std::filesystem::path(m_cli.getOr("known-servers", ""))
                                                      : m_assets.paths.cacheRoot / "client" / "identity" / "known_servers.txt";
    m_net.onCheckServerKey = [hostPort, knownFile, listedKey](const net::crypto::Key& key) -> std::optional<std::string>
    {
        if (!listedKey.empty())
        {
            if (net::crypto::keyToHex(key) == listedKey) return std::nullopt;
            return std::format("{} isn't the server the directory lists: its identity key is {}, the listed one {}. "
                               "Someone may be pretending to be it.",
                hostPort, net::crypto::fingerprint(key),
                net::crypto::keyFromHex(listedKey) ? net::crypto::fingerprint(*net::crypto::keyFromHex(listedKey)) : listedKey);
        }
        net::crypto::KnownServers known(knownFile);
        switch (known.check(hostPort, key))
        {
            case net::crypto::KnownServers::Result::Known: return std::nullopt;
            case net::crypto::KnownServers::Result::New:
                BQ_LOG_INFO("net", "first connection to {}: remembered its key {}", hostPort, net::crypto::fingerprint(key));
                return std::nullopt;
            case net::crypto::KnownServers::Result::Changed: break;
        }
        return std::format("{}'s identity key changed (now {}). It may have been reinstalled, or someone may be "
                           "pretending to be it. If you trust it, remove its line from {} and connect again.",
            hostPort, net::crypto::fingerprint(key), knownFile.generic_string());
    };
    // Stage 16: on a server with a character lobby, play (or make) the character with this name
    // (--connect, bots), unless the startup screens drive the lobby (milestone 4).
    m_net.setAutoCharacter(autoCharacter ? m_playerName : std::string());
    m_net.connect(m_host, m_port, hello);
}

void ClientApp::startWorld(u64 seed)
{
    BQ_FRAME_SECTION("starting the world");
    m_renderer.clearMeshes();
    m_world->reset(seed);
    m_pois.clear();
    m_poiIndex = -1;
    if (m_world->networkMode()) return; // Stage 17: the server says where we are; the rest looks around spawn
    BQ_FRAME_SECTION("places near spawn");
    m_pois = placementsAround(m_world->generator(), 0, 0, 1024);
    const u64 digest = placementDigest(m_pois);
    std::sort(m_pois.begin(), m_pois.end(), [](const PlacedStamp& a, const PlacedStamp& b)
    {
        const auto d = [](const PlacedStamp& p)
        {
            const float x = static_cast<float>(p.minX + p.sizeX / 2), z = static_cast<float>(p.minZ + p.sizeZ / 2);
            return x * x + z * z;
        };
        return d(a) < d(b);
    });
    BQ_LOG_INFO("world", "seed {}: {} POIs within 1 km of spawn, digest {:016x}", seed, m_pois.size(), digest);
    for (size_t i = 0; i < std::min<size_t>(m_pois.size(), 12); ++i)
        BQ_LOG_DEBUG("world", "  POI #{}: {}", i + 1, describePlacement(m_pois[i]));
    m_poiIndex = -1;

    float sx = 0.5f, sz = 0.5f;
    if (auto spawn = m_cli.get("spawn"))
    {
        const auto comma = spawn->find(',');
        if (comma != std::string::npos)
        {
            sx = std::stof(spawn->substr(0, comma)) + 0.5f;
            sz = std::stof(spawn->substr(comma + 1)) + 0.5f;
        }
    }
    if (auto cell = m_cli.get("spawn-cave"); cell && std::count(cell->begin(), cell->end(), ',') == 2)
    { // --spawn-cave x,y,z: stand in that cell (debug; for looking around a known cave)
        const auto c1 = cell->find(','), c2 = cell->find(',', c1 + 1);
        m_player = {};
        m_player.position = {std::stof(cell->substr(0, c1)) + 0.5f, std::stof(cell->substr(c1 + 1, c2 - c1 - 1)), std::stof(cell->substr(c2 + 1)) + 0.5f};
        m_playerPrev = m_player;
        m_spawned = false;
        return;
    }
    if (m_cli.has("spawn-cave"))
    { // --spawn-cave: stand inside the nearest cave tunnel (debug)
        const auto& gen = m_world->generator();
        for (i32 ring = 0; ring < 6; ++ring)
            for (i32 cz = -ring; cz <= ring; ++cz)
                for (i32 cx = -ring; cx <= ring; ++cx)
                {
                    if (std::max(std::abs(cx), std::abs(cz)) != ring) continue;
                    const auto column = gen.generateColumn({cx, cz});
                    for (i32 lz = 4; lz < kChunkSize - 4; lz += 3)
                        for (i32 lx = 4; lx < kChunkSize - 4; lx += 3)
                        {
                            const i32 wx = cx * kChunkSize + lx, wz = cz * kChunkSize + lz;
                            const i32 surface = static_cast<i32>(gen.surfaceHeight(wx, wz));
                            for (i32 wy = surface - 8; wy > kWorldMinY + 4; --wy)
                            {
                                auto at = [&](i32 y)
                                {
                                    const i32 ry = y - kWorldMinY;
                                    return column[static_cast<size_t>(ry / kChunkSize)].get(lx, ry % kChunkSize, lz);
                                };
                                if (!at(wy - 1).isEmpty() && at(wy).isEmpty() && at(wy + 1).isEmpty() && at(wy + 2).isEmpty())
                                {
                                    m_player = {};
                                    m_player.position = {static_cast<float>(wx) + 0.5f, static_cast<float>(wy), static_cast<float>(wz) + 0.5f};
                                    m_playerPrev = m_player;
                                    m_spawned = false;
                                    BQ_LOG_INFO("client", "spawned in a cave at {}, {}, {} ({} m below the surface)", wx, wy, wz, surface - wy);
                                    return;
                                }
                            }
                        }
                }
        BQ_LOG_WARN("client", "no cave found near spawn");
    }
    if (m_cli.has("spawn-water"))
    { // --spawn-water [lake|stream|step|fall|dive]: stand on the shore of the nearest lake (or beside a
      // stream, or below a one-block step or a bigger fall in one), facing it; `dive` starts over the lake's middle with Ctrl
      // held, to look around under water (offline)
        const auto& gen = m_world->generator();
        const auto area = gen.water().gather(-1024, -1024, 1024, 1024);
        const std::string mode = m_cli.getOr("spawn-water", "lake");
        const bool fall = mode == "fall", step = mode == "step" || fall, stream = mode == "stream" || step, dive = mode == "dive";
        float bestD = 1e30f;
        glm::vec2 at{0.0f}, look{0.0f};
        if (!stream)
            for (const auto& l : area.lakes)
            {
                const float d = l.cx * l.cx + l.cz * l.cz;
                if (d >= bestD) continue;
                bestD = d;
                // On the rim beyond the short axis.
                const float off = dive ? l.minor * 0.35f : l.minor * 1.35f + 3.0f;
                at = {l.cx - l.axisZ * off, l.cz + l.axisX * off};
                look = dive ? glm::vec2(l.cx + l.axisZ * l.minor, l.cz - l.axisX * l.minor) : glm::vec2(l.cx, l.cz);
            }
        else
            for (const Stream* s : area.streams)
                for (size_t i = step ? 1 : s->segments.size() / 2; i < s->segments.size(); ++i)
                {
                    const i32 drop = step ? s->segments[i - 1].level - s->segments[i].level : 0;
                    if (step && (fall ? drop < 2 : drop != 1)) continue;
                    const auto& seg = s->segments[i];
                    const float d = seg.ax * seg.ax + seg.az * seg.az;
                    if (d >= bestD)
                    {
                        if (step) continue;
                        break; // (a stream's middle only)
                    }
                    bestD = d;
                    const glm::vec2 dir = glm::normalize(glm::vec2(seg.bx - seg.ax, seg.bz - seg.az));
                // Step out sideways until the ground is dry (a winding stream may pass close by again);
                // below a step, from a few blocks downstream.
                    const glm::vec2 from = glm::vec2(seg.ax, seg.az) + dir * (step ? 5.0f : 0.0f);
                    for (float off = 3.0f; off < 16.0f; off += 1.0f)
                    {
                        at = from + glm::vec2(-dir.y, dir.x) * off;
                        if (gen.waterLevelAt(floorToInt(at.x), floorToInt(at.y)) == kNoWater) break;
                    }
                    look = {seg.ax, seg.az};
                    break; // one candidate per stream
                }
        if (bestD < 1e30f)
        {
            const i32 wx = floorToInt(at.x), wz = floorToInt(at.y);
            m_player = {};
            m_player.position = {at.x, gen.surfaceHeight(wx, wz) + 0.5f, at.y};
            m_playerPrev = m_player;
            m_spawned = false;
            m_yaw = std::atan2(look.x - at.x, -(look.y - at.y));
            m_holdDive = dive;
            BQ_LOG_INFO("client", "spawned {} a {} at {}, {} (facing {:.0f}, {:.0f})", dive ? "in" : "beside", fall ? "stream fall" : step ? "stream step" :
                    stream                                                                                                                 ? "stream" :
                                                                                                                                             "lake",
                wx, wz,
                look.x, look.y);
            return;
        }
        BQ_LOG_WARN("client", "no {} found within 1 km of spawn", stream ? "stream" : "lake");
    }
    // --dungeon crypt [--dungeon-seed N]: walk a dungeon layout offline (designers previewing rooms).
    if (auto dungeonId = m_cli.get("dungeon"); dungeonId && !m_net.welcome())
    {
        if (const DungeonDef* def = m_content.dungeons.find(*dungeonId))
        {
            if (m_world->resetDungeon(*def, static_cast<u64>(m_cli.getIntOr("dungeon-seed", 1))))
            {
                m_player = {};
                m_player.position = m_world->dungeon()->layout().spawn;
                m_playerPrev = m_player;
                m_spawned = false;
                return;
            }
        }
        else
        {
            BQ_LOG_WARN("client", "--dungeon: unknown dungeon '{}'", *dungeonId);
        }
    }
    auto townId = m_cli.get("spawn-town");
    if (!townId) townId = m_cli.get("only-town");
    if (townId)
    { // --spawn-town walled_town (or "any"): the nearest town of that type, within 4 km
        std::shared_ptr<const TownPlan> best;
        float bestD = 1e30f;
        for (const auto& plan : townsAround(m_world->generator(), 0, 0, 4096))
        {
            if (*townId != "any" && plan->site.def->id != *townId) continue;
            const float d = static_cast<float>(plan->site.centerX) * static_cast<float>(plan->site.centerX) +
                static_cast<float>(plan->site.centerZ) * static_cast<float>(plan->site.centerZ);
            if (d < bestD) bestD = d, best = plan;
        }
        if (best)
        {
            BQ_LOG_INFO("client", "town {} ({}, {}) at {}, {}: {} parts", best->site.name, best->site.def->id, best->site.def->name, best->site.centerX, best->site.centerZ,
                best->parts.size());
            spawnAt(static_cast<float>(best->spawnX) + 0.5f, static_cast<float>(best->spawnZ) + 0.5f);
            return;
        }
        BQ_LOG_WARN("client", "no '{}' town within 4 km", *townId);
    }
    auto stampId = m_cli.get("spawn-stamp");
    if (!stampId) stampId = m_cli.get("only-stamp");
    if (stampId)
    { // --spawn-stamp outpost: nearest POI of that stamp
        for (size_t i = 0; i < m_pois.size(); ++i)
            if (m_pois[i].stamp->meta.id == *stampId)
            {
                m_poiIndex = static_cast<int>(i) - 1;
                teleportToPoi(1);
                return;
            }
        BQ_LOG_WARN("client", "no '{}' POI within 1 km", *stampId);
    }
    if (m_cli.has("spawn-poi") && !m_pois.empty())
    {
        m_poiIndex = m_cli.getIntOr("spawn-poi", 1) - 2; // --spawn-poi N: the N-th nearest POI (1-based)
        teleportToPoi(1);
    }
    else
    {
        spawnAt(sx, sz);
    }
}

void ClientApp::spawnAt(float x, float z)
{
    // Connected, the server owns our position: moving m_player here would only be overwritten by
    // the predictor, and clearing m_spawned would hide our body for good.
    if (m_online)
    {
        toast("Teleporting is offline-only; the server decides where you are", true);
        return;
    }
    const float h = m_world->generator().surfaceHeight(floorToInt(x), floorToInt(z));
    m_player = {};
    m_player.position = {x, h + 1.0f, z};
    m_player.flying = m_bench.active;
    if (m_cli.has("spawn-lift"))
    { // --spawn-lift M: start M metres up, flying (overhead screenshots of towns and POIs)
        m_player.position.y += std::stof(m_cli.getOr("spawn-lift", "40"));
        m_player.flying = true;
    }
    m_playerPrev = m_player;
    m_spawned = false; // physics waits until the column is loaded
}

void ClientApp::teleportToPoi(int direction)
{
    if (m_pois.empty()) return;
    if (m_online)
    {
        spawnAt(0.0f, 0.0f); // explains why it doesn't work
        return;
    }
    const int n = static_cast<int>(m_pois.size());
    m_poiIndex = ((m_poiIndex + direction) % n + n) % n;
    const auto& p = m_pois[static_cast<size_t>(m_poiIndex)];
    // Stand just outside the footprint, on the levelled ground, facing the POI.
    const float x = static_cast<float>(p.minX) - 3.0f, z = static_cast<float>(p.minZ) + static_cast<float>(p.sizeZ) * 0.5f;
    spawnAt(x, z);
    m_yaw = kPi * 0.5f; // east, toward the footprint
    m_camYawOffset = 0.0f;
    m_pitch = -0.1f;
    BQ_LOG_INFO("client", "teleport to POI {}/{}: {}", m_poiIndex + 1, n, describePlacement(p));
}

// ---- input ----------------------------------------------------------------------------------

void ClientApp::setMouseLook(bool on)
{
    if (!on) m_lmbLook = m_rmbLook = false;
    if (on == m_mouseLook) return;
    m_mouseLook = on;
    SDL_SetWindowRelativeMouseMode(m_window, on);
    if (!on) SDL_WarpMouseInWindow(m_window, m_lookCursorX, m_lookCursorY);
    ImGuiIO& io = ImGui::GetIO();
    if (on) io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
    else io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
}

bool ClientApp::gameKeysEnabled() const
{
    return !m_bench.active && !uiWantsText() && !isStartupMenu(m_flow) && !m_keyCapture;
}

bool ClientApp::HeldKey::read(bool now, bool toggles)
{
    if (now && !down) on = !on;
    down = now;
    if (!toggles) on = now;
    return on;
}

bool ClientApp::keyDown(KeyAction a) const
{
    const bool* keys = SDL_GetKeyboardState(nullptr);
    for (int slot = 0; slot < KeyBinds::kSlots; ++slot)
        if (const u16 k = m_settings.keys().get(a, slot).key; k && (k < kMouseKeys ? keys[k] : (SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_MASK(k - kMouseKeys)) != 0))
            return true;
    return false;
}

ClientApp::MoveKeys ClientApp::readMoveKeys(float dt)
{
    MoveKeys k;
    if (m_autoClimb) // --auto-climb (checking climbing): hold Space and W, as if climbing the wall ahead
    {
        k.fwd = 1.0f;
        k.jump = true;
        return k;
    }
    if (m_autoWalk) // --auto-walk (hitch hunting): walk forward, turning slowly, as if W were held
    {
        k.fwd = 1.0f;
        m_yaw += 0.12f * dt;
        return k;
    }
    if (!gameKeysEnabled())
    {
        m_sprintKey = m_blockKey = {}; // typing ends a sprint or a block pressed on
        return k;
    }
    k.fwd = (keyDown(KeyAction::Forward) ? 1.0f : 0.0f) - (keyDown(KeyAction::Back) ? 1.0f : 0.0f);
    const float lr = (keyDown(KeyAction::Right) ? 1.0f : 0.0f) - (keyDown(KeyAction::Left) ? 1.0f : 0.0f);
    if (m_lmbLook && m_rmbLook && k.fwd == 0.0f) k.fwd = 1.0f; // both buttons: run forward
    constexpr float kTurnRate = 3.2f;                                         // rad/s (~180 deg/s)
    if (m_rmbLook || (m_player.climbing && !m_player.climbAuto)) k.side = lr; // steering or climbing: A/D strafe / sidestep
    else m_yaw += lr * kTurnRate * dt;                                        // otherwise A/D turn
    k.jump = keyDown(KeyAction::Jump);
    k.flyDown = keyDown(KeyAction::Dive) || m_holdDive;
    const bool moving = k.fwd != 0.0f || k.side != 0.0f;
    if (m_wasMoving && !moving) m_sprintKey.on = false; // a sprint pressed on ends with standing still
    m_wasMoving = moving;
    k.sprint = m_sprintKey.read(keyDown(KeyAction::Sprint), m_settings.on(Opt::ToggleSprint));
    k.block = m_blockKey.read(keyDown(KeyAction::Block), m_settings.on(Opt::ToggleBlock));
    // The camera swings back behind the character once it moves, unless the left button holds it.
    if (!m_lmbLook && (k.fwd != 0.0f || k.side != 0.0f || lr != 0.0f))
    {
        m_camYawOffset *= std::exp(-dt / 0.25f);
        if (std::abs(m_camYawOffset) < 0.001f) m_camYawOffset = 0.0f;
    }
    return k;
}

namespace
{

u8 keyMods(SDL_Keymod m)
{
    return static_cast<u8>(((m & SDL_KMOD_SHIFT) ? kModShift : 0) | ((m & SDL_KMOD_CTRL) ? kModCtrl : 0) | ((m & SDL_KMOD_ALT) ? kModAlt : 0));
}

} // namespace

void ClientApp::handleEvent(const SDL_Event& ev, bool& running)
{
    imguiProcessEvent(ev);
    if (captureKeyEvent(ev)) return; // Settings, Keys: this is the new key
    // The game UI sees input first; what it uses doesn't reach the game.
    if (routeUiEvent(ev) && ev.type != SDL_EVENT_QUIT && ev.type != SDL_EVENT_WINDOW_CLOSE_REQUESTED) return;
    struct
    {
        bool WantCaptureMouse, WantTextInput;
    } io{uiWantsMouse(), uiWantsText()};
    switch (ev.type)
    {
        case SDL_EVENT_QUIT: running = false; break;
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            if (ev.window.windowID == SDL_GetWindowID(m_window)) running = false;
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            setMouseLook(false);
            m_focused = false;
            applyVolumes();
            break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            m_focused = true;
            applyVolumes();
            break;
        case SDL_EVENT_KEYMAP_CHANGED: keysChanged(); break; // another layout: other names on the same keys
        case SDL_EVENT_MOUSE_MOTION:
            if (m_mouseLook)
            {
                const float sens = 0.0022f * m_settings.get(Opt::MouseSensitivity), up = m_settings.on(Opt::InvertY) ? -sens : sens;
                m_lookTravel += std::abs(ev.motion.xrel) + std::abs(ev.motion.yrel);
                if (m_rmbLook) m_yaw += ev.motion.xrel * sens; // steer: the character turns with the view
                else m_camYawOffset = std::remainder(m_camYawOffset + ev.motion.xrel * sens, 2.0f * kPi); // orbit
                m_pitch = std::clamp(m_pitch - ev.motion.yrel * up, -1.55f, 1.55f);
            }
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            // Scroll back from first person to leave the head; scroll forward past the closest
            // distance to return to it.
            if ((m_mouseLook || !io.WantCaptureMouse) && !m_cameraOverride && !m_bench.active)
            {
                constexpr float kMinDist = 1.5f, kMaxDist = 15.0f;
                if (!m_thirdPerson)
                {
                    if (ev.wheel.y < 0.0f)
                    {
                        m_thirdPerson = true;
                        m_camDistance = 3.0f; // eases out from the head (m_camZoom)
                    }
                }
                else if (ev.wheel.y > 0.0f && m_camDistance <= kMinDist + 0.01f)
                {
                    m_thirdPerson = false;
                }
                else
                {
                    const float step = std::max(0.5f, m_camDistance * 0.15f); // finer steps up close
                    m_camDistance = std::clamp(m_camDistance - ev.wheel.y * step, kMinDist, kMaxDist);
                }
                rememberCamera();
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (ev.button.button != SDL_BUTTON_LEFT && ev.button.button != SDL_BUTTON_RIGHT)
            {
                if (!io.WantTextInput) onKeyPressed(static_cast<u16>(kMouseKeys + ev.button.button), keyMods(SDL_GetModState()));
                break;
            }
            // Presses in the world (not on a window) start looking. While looking ImGui gets no
            // mouse, so a second button always reaches us.
            if (m_bench.active || (!m_mouseLook && io.WantCaptureMouse)) break;
            if (ev.button.button == SDL_BUTTON_RIGHT && !m_game.armedItem.empty())
            { // right click cancels placing
                m_game.armedItem.clear();
                break;
            }
            if (!m_mouseLook)
            {
                m_lookCursorX = ev.button.x;
                m_lookCursorY = ev.button.y;
            } // the cursor returns here
            if (ev.button.button == SDL_BUTTON_RIGHT)
            {
                if (!m_lmbLook) m_lookTravel = 0.0f;
                m_rmbLook = true;
                m_yaw = cameraYaw(); // the character turns to face where the camera looks
                m_camYawOffset = 0.0f;
                setMouseLook(true);
            }
            else if (ev.button.button == SDL_BUTTON_LEFT)
            {
                m_lmbLook = true;
                m_lookTravel = 0.0f;
                setMouseLook(true);
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
        {
            // A press that barely moved is a click: left selects (or places the armed prop), right
            // attacks an enemy or talks to townsfolk (WoW-style).
            if (ev.button.button != SDL_BUTTON_LEFT && ev.button.button != SDL_BUTTON_RIGHT)
            {
                onGameplayKeyUp(static_cast<u16>(kMouseKeys + ev.button.button));
                break;
            }
            const bool click = ev.button.button == SDL_BUTTON_LEFT && m_lmbLook && !m_rmbLook && m_lookTravel < 6.0f;
            const bool rclick = ev.button.button == SDL_BUTTON_RIGHT && m_rmbLook && !m_lmbLook && m_lookTravel < 6.0f;
            if (ev.button.button == SDL_BUTTON_RIGHT) m_rmbLook = false;
            if (ev.button.button == SDL_BUTTON_LEFT) m_lmbLook = false;
            if (m_mouseLook && !m_lmbLook && !m_rmbLook) setMouseLook(false);
            if (click) onGameplayMouse(SDL_BUTTON_LEFT);
            if (rclick) onGameplayMouse(SDL_BUTTON_RIGHT);
            break;
        }
        case SDL_EVENT_KEY_UP:
            onGameplayKeyUp(static_cast<u16>(ev.key.scancode));
            break;
        case SDL_EVENT_KEY_DOWN:
            if (ev.key.repeat) break;
            if (ev.key.key == SDLK_ESCAPE && closeMenuWindow()) {}
            else if (ev.key.key == SDLK_ESCAPE && !m_game.armedItem.empty()) m_game.armedItem.clear();
            else if (ev.key.key == SDLK_ESCAPE && m_game.loot)
            {
                m_game.loot.reset();
                sendAction(net::ActionKind::LootClose);
            }
            else if (ev.key.key == SDLK_ESCAPE && m_game.dialogue) m_game.dialogue.reset();
            else if (ev.key.key == SDLK_ESCAPE && m_game.questOffer) m_game.questOffer.reset();
            else if (ev.key.key == SDLK_ESCAPE && m_worldMap.shown) m_worldMap.shown = false;
            else if (ev.key.key == SDLK_ESCAPE && m_game.bank) closeBankWindow();
            else if (ev.key.key == SDLK_ESCAPE && m_game.vault) closeVaultWindow();
            else if (ev.key.key == SDLK_ESCAPE && m_game.commission) m_game.commission.reset();
            else if (ev.key.key == SDLK_ESCAPE && m_game.showSocial) m_game.showSocial = false;
            else if (ev.key.key == SDLK_ESCAPE && m_game.showCompany) m_game.showCompany = false;
            else if (ev.key.key == SDLK_ESCAPE && m_game.showMail) closeMailWindow();
            else if (ev.key.key == SDLK_ESCAPE && m_game.market) closeBrokerWindow();
            else if (ev.key.key == SDLK_ESCAPE && m_game.bazaar) closeBazaarWindow();
            else if (ev.key.key == SDLK_ESCAPE && m_game.consign) closeConsignWindow();
            else if (ev.key.key == SDLK_ESCAPE && m_game.company.clerk && m_game.company.clerk != m_game.hallHidden)
                m_game.hallHidden = m_game.company.clerk;
            else if (ev.key.key == SDLK_ESCAPE && m_game.company.registrar && m_game.company.registrar != m_game.charterHidden && m_game.company.id == 0)
                m_game.charterHidden = m_game.company.registrar;
            else if (ev.key.key == SDLK_ESCAPE && m_game.caravan)
            {
                sendAction(net::ActionKind::CaravanClose);
                m_game.caravan.reset();
            }
            else if (ev.key.key == SDLK_ESCAPE && m_online && m_ui.visible("class_picker")) m_game.classPickerDismissed = true;
            else if (ev.key.key == SDLK_ESCAPE && m_game.vendor) m_game.vendor.reset();
            else if (ev.key.key == SDLK_ESCAPE && m_game.showQuests) m_game.showQuests = false;
            else if (ev.key.key == SDLK_ESCAPE && m_game.showActions) m_game.showActions = false;
            else if (ev.key.key == SDLK_ESCAPE && m_game.showCharacter) m_game.showCharacter = false;
            else if (ev.key.key == SDLK_ESCAPE && m_game.showCrafting) m_game.showCrafting = false;
            else if (ev.key.key == SDLK_ESCAPE && m_game.showInventory) m_game.showInventory = false;
            else if (ev.key.key == SDLK_ESCAPE && m_mouseLook) setMouseLook(false);
            else if (ev.key.key == SDLK_ESCAPE && hasCombatTarget()) m_game.currentTarget = 0;
            else if (ev.key.key == SDLK_ESCAPE && !m_bench.active) openGameMenu(); // nothing left to close
            else if (ev.key.key == SDLK_ESCAPE || io.WantTextInput) {}
            else if (m_game.dialogue && ev.key.scancode >= SDL_SCANCODE_1 && ev.key.scancode <= SDL_SCANCODE_9)
            { // Stage 11: in a conversation, 1-9 pick an answer (not the action bar)
                const auto n = static_cast<size_t>(ev.key.scancode - SDL_SCANCODE_1);
                if (n < m_game.dialogue->choices.size())
                    sendAction(net::ActionKind::DialogueChoose, {static_cast<i32>(m_game.dialogue->entity), static_cast<i32>(m_game.dialogue->choices[n].index)});
            }
            else if (onKeyPressed(static_cast<u16>(ev.key.scancode), keyMods(ev.key.mod))) {}
            else if (m_devTools) // the developer keys, where the player's own leave them free
            {
                if (ev.key.key == SDLK_F3) m_showDebug = !m_showDebug;
                else if (ev.key.key == SDLK_F2) setOption(Opt::Vsync, m_renderer.vsync() ? 0.0f : 1.0f); // uncapped FPS for testing
                else if (ev.key.key == SDLK_P && !m_online) teleportToPoi(1);
                else if (ev.key.key == SDLK_O && !m_online) teleportToPoi(-1);
            }
            break;
        default: break;
    }
}

void ClientApp::toggleFly()
{
    if (m_online) m_wantFly = !m_wantFly; // the server decides (allowFly)
    else if (m_devTools)
    {
        m_player.flying = !m_player.flying;
        m_player.velocity = glm::vec3(0.0f);
    }
}

void ClientApp::toggleCamera()
{
    m_thirdPerson = !m_thirdPerson; // eases out from the head (m_camZoom)
    rememberCamera();
}

// The camera moved by its own keys: the settings follow, without rounding what is on the screen.
void ClientApp::rememberCamera()
{
    m_settings.set(Opt::FirstPerson, m_thirdPerson ? 0.0f : 1.0f);
    m_settings.set(Opt::CameraDistance, m_camDistance);
    m_saveSettingsAt = m_frameTime + 1.0;
}

glm::vec3 ClientApp::viewForward() const
{
    const float yaw = cameraYaw();
    return {std::sin(yaw) * std::cos(m_pitch), std::sin(m_pitch), -std::cos(yaw) * std::cos(m_pitch)};
}

glm::vec2 ClientApp::targetScreenPoint() const
{
    int w = 1, h = 1;
    SDL_GetWindowSize(m_window, &w, &h);
    if (!m_thirdPerson || m_cameraOverride || m_aimCentre) return {static_cast<float>(w) * 0.5f, static_cast<float>(h) * 0.5f};
    if (m_mouseLook) return {m_lookCursorX, m_lookCursorY};
    float x = 0.0f, y = 0.0f;
    SDL_GetMouseState(&x, &y);
    return {x, y};
}

glm::vec3 ClientApp::rawFeet() const
{
    if (m_online) return m_predictor.renderPosition();
    const float alpha = std::clamp(m_physicsAccum / kPhysicsStep, 0.0f, 1.0f);
    return m_playerPrev.position + (m_player.position - m_playerPrev.position) * alpha;
}

glm::vec3 ClientApp::eyePosition() const
{
    return rawFeet() + glm::vec3(0.0f, m_params.eyeHeight + m_stepOffset, 0.0f);
}

glm::vec3 ClientApp::cameraPosition() const
{
    if (m_cameraOverride) return *m_cameraOverride;
    return m_thirdPerson ? m_cameraPos : eyePosition();
}

// Auto-step and ground snap move the character up or down a partial block (0.25-0.5 m) in a
// single physics step. Physics must stay identical to the server's, so the view hides it instead:
// the jump is taken into a render offset that eases back to zero.
void ClientApp::noteStep(const CharacterState& before, const CharacterState& after)
{
    // Sidestepping around a corner while climbing: rotate m_yaw with the wall and absorb the turn
    // into m_camYawOffset so the camera swings behind smoothly instead of snapping.
    if (before.climbing && after.climbing && before.climbDir != after.climbDir && !m_rmbLook)
    {
        const float dYaw = std::remainder(climbDirYaw(after.climbDir) - climbDirYaw(before.climbDir), 2.0f * kPi);
        m_yaw = std::remainder(m_yaw + dYaw, 2.0f * kPi);
        if (m_thirdPerson) m_camYawOffset = std::remainder(m_camYawOffset - dYaw, 2.0f * kPi);
    }
    if (!before.onGround || !after.onGround || after.flying) return; // jumps and falls stay as they are
    const float dy = after.position.y - before.position.y;
    // Walking down a ramp moves at most ~0.13 m per 60 Hz step; anything bigger is a step.
    if (std::abs(dy) > 0.2f && std::abs(dy) < 1.1f) m_stepOffset = std::clamp(m_stepOffset - dy, -1.2f, 1.2f);
}

glm::vec3 ClientApp::aimDirection() const
{
    // Ray through targetScreenPoint (same projection as buildFrameView).
    int w = 1, h = 1;
    SDL_GetWindowSize(m_window, &w, &h);
    h = std::max(h, 1);
    const glm::vec2 sp = targetScreenPoint();
    const float t = std::tan(glm::radians(m_fov) * 0.5f), aspect = static_cast<float>(w) / static_cast<float>(h);
    const float nx = sp.x / static_cast<float>(w) * 2.0f - 1.0f, ny = 1.0f - sp.y / static_cast<float>(h) * 2.0f;
    const glm::vec3 fwd = viewForward();
    const glm::vec3 right = glm::normalize(glm::cross(fwd, glm::vec3(0.0f, 1.0f, 0.0f)));
    return glm::normalize(fwd + right * (nx * t * aspect) + glm::cross(right, fwd) * (ny * t));
}

std::optional<RayHit> ClientApp::targetRay(float reach) const
{
    VoxelCollision collision(*m_world, &m_content.blockRegistry);
    const glm::vec3 cam = cameraPosition(), head = eyePosition();
    const glm::vec3 dir = aimDirection();
    auto hit = collision.raycast(cam, dir, reach + glm::length(cam - head));
    if (hit && glm::length(glm::vec3(hit->cell) + 0.5f - head) > reach + 0.87f) return std::nullopt; // the server's reach rule
    return hit;
}

void ClientApp::updateCamera(float dt)
{
    if (isStartupMenu(m_flow))
    {
        // Gentle scenic orbit over the local world backdrop while on startup menus.
        m_camYawOffset = std::remainder(m_camYawOffset + dt * 0.08f, 2.0f * kPi);
        m_pitch = -0.18f;
    }
    constexpr float kStepSmoothSeconds = 0.075f;
    m_stepOffset *= std::exp(-dt / kStepSmoothSeconds);
    if (std::abs(m_stepOffset) < 0.001f) m_stepOffset = 0.0f;

    const glm::vec3 head = eyePosition();
    if (!m_thirdPerson || m_bench.active)
    {
        m_cameraPos = head;
        m_camZoom = m_camCurrent = 0.3f; // the next switch to third person eases out from the head
        return;
    }
    // Straight back from the head along the view (left-drag orbits it), zoom eased, pulled in when
    // terrain is in the way and eased back out. Only blocks with collision pull it in: flowers,
    // grass and other walk-through blocks ("solid": false) don't.
    constexpr float kMargin = 0.3f;
    m_camZoom += (m_camDistance - m_camZoom) * (1.0f - std::exp(-dt / 0.12f));
    const float wanted = m_camZoom;
    const glm::vec3 dir = -viewForward();
    float allowed = wanted;
    VoxelCollision collision(*m_world, &m_content.blockRegistry);
    if (auto hit = collision.raycast(head, dir, wanted + kMargin, true)) allowed = std::max(0.2f, hit->distance - kMargin);
    if (allowed < m_camCurrent) m_camCurrent = allowed;
    else m_camCurrent += (allowed - m_camCurrent) * (1.0f - std::exp(-dt / 0.2f));
    m_cameraPos = head + dir * m_camCurrent;
}

void ClientApp::updatePlayer(float dt)
{
    VoxelCollision collision(*m_world, &m_content.blockRegistry);
    if (!m_spawned)
    {
        if (!m_world->columnReadyAt(m_player.position)) return;
        // Make sure we don't start inside terrain or a POI building.
        for (int i = 0; i < 64 && collision.overlapsSolid(characterBox(m_player.position, m_params)); ++i) m_player.position.y += 1.0f;
        m_playerPrev = m_player;
        m_spawned = true;
    }
    // Don't simulate into chunks that haven't arrived yet.
    if (!m_world->columnReadyAt(m_player.position)) return;

    const MoveKeys k = readMoveKeys(dt);
    CharacterInput in;
    in.yaw = m_yaw;
    in.move = {k.side, k.fwd};
    in.jump = in.flyUp = k.jump;
    in.flyDown = k.flyDown;
    in.sprint = k.sprint;
    in.canClimb = true; // offline: no stamina
    m_physicsAccum += std::min(dt, 0.1f);
    int steps = 0;
    while (m_physicsAccum >= kPhysicsStep && steps < 6)
    {
        m_playerPrev = m_player;
        stepCharacter(m_player, in, kPhysicsStep, collision, m_params);
        noteStep(m_playerPrev, m_player);
        m_physicsAccum -= kPhysicsStep;
        ++steps;
    }
    if (m_player.position.y < static_cast<float>(kWorldMinY) - 16.0f) spawnAt(m_player.position.x, m_player.position.z); // fell out
}

// ---- rendering --------------------------------------------------------------------------------

std::vector<GpuPointLight> ClientApp::gatherLights(const glm::vec3& eye, float time) const
{
    struct Cand { float d2; MeshLight light; };
    std::vector<Cand> cands;
    constexpr float kRange = 96.0f;
    for (const auto& [coord, lights] : m_world->lights())
    {
        const glm::vec3 centre(static_cast<float>(coord.x * kChunkSize + 16), static_cast<float>(coord.y * kChunkSize + 16),
            static_cast<float>(coord.z * kChunkSize + 16));
        if (glm::length(centre - eye) > kRange + 28.0f) continue;
        for (const auto& l : lights)
        {
            const glm::vec3 d = l.position - eye;
            const float d2 = glm::dot(d, d);
            if (d2 < kRange * kRange) cands.push_back({d2, l});
        }
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b)
    {
        return a.d2 < b.d2;
    });
    std::vector<GpuPointLight> out;
    for (const auto& c : cands)
    {
        if (out.size() >= kMaxPointLights) break;
        const auto& def = m_content.blockRegistry.def(c.light.material);
        if (!def.light) continue;
        const auto& L = *def.light;
        // Deterministic per-light flicker phase from its position.
        const float phase = c.light.position.x * 12.9898f + c.light.position.z * 78.233f;
        const float wobble = 0.5f + 0.5f * std::sin(time * 11.0f + phase) * std::sin(time * 6.7f + phase * 0.37f);
        const float intensity = L.intensity * (1.0f - L.flicker * 0.45f * (calm() ? 0.5f : wobble));
        GpuPointLight g{};
        g.posRadius[0] = c.light.position.x;
        g.posRadius[1] = c.light.position.y;
        g.posRadius[2] = c.light.position.z;
        g.posRadius[3] = L.radius;
        g.colorIntensity[0] = L.color[0];
        g.colorIntensity[1] = L.color[1];
        g.colorIntensity[2] = L.color[2];
        g.colorIntensity[3] = intensity;
        out.push_back(g);
    }
    return out;
}

FrameView ClientApp::buildFrameView(float time)
{
    FrameView v;
    const float aspect = m_renderer.height() ? static_cast<float>(m_renderer.width()) / static_cast<float>(m_renderer.height()) : 16.0f / 9.0f;
    const float farPlane = static_cast<float>(m_world->viewRadius() * kChunkSize + 96);
    // Reversed Z: near maps to 1, far to 0 (swap the planes).
    const glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(m_fov), aspect, farPlane, 0.08f);
    const glm::vec3 eye = cameraPosition();
    const glm::vec3 fwd = viewForward();
    const glm::vec3 up{0.0f, 1.0f, 0.0f};
    v.viewProj = proj * glm::lookAtRH(eye, eye + fwd, up);
    v.skyInvViewProj = glm::inverse(proj * glm::lookAtRH(glm::vec3(0.0f), fwd, up));
    v.cameraPos = eye;

    float el = m_sunElevation, az = m_sunAzimuth;
    if (!m_sunFixed)
    { // the clock moves the sun (below -0.3 rad the sky is as dark as it gets)
        const double hour = hourOfDay();
        el = std::max(sunElevationAt(hour), -0.3f);
        az = sunAzimuthAt(hour);
    }
    v.sunDir = glm::normalize(glm::vec3(std::cos(el) * std::sin(az), std::sin(el), -std::cos(el) * std::cos(az)));
    // Warmer, dimmer light near the horizon; moonlight-ish at night.
    const float day = std::clamp(std::sin(el) * 3.0f + 0.15f, 0.0f, 1.0f);
    const float low = std::clamp(1.0f - std::sin(el) * 2.5f, 0.0f, 1.0f);
    v.sunIntensity = 1.12f * day; // full daylight (was 2.0, 1.6, 1.28; lowered after play testing: it washed out textures)
    v.sunColor = glm::mix(glm::vec3(1.0f, 0.95f, 0.85f), glm::vec3(1.0f, 0.62f, 0.35f), low);
    v.skyAmbient = glm::mix(glm::vec3(0.05f, 0.06f, 0.10f), glm::vec3(0.36f, 0.44f, 0.58f), day);
    v.groundAmbient = glm::mix(glm::vec3(0.02f, 0.02f, 0.03f), glm::vec3(0.20f, 0.17f, 0.14f), day);
    v.zenith = glm::mix(glm::vec3(0.01f, 0.015f, 0.04f), glm::vec3(0.18f, 0.36f, 0.75f), day);
    v.horizon = glm::mix(glm::vec3(0.03f, 0.04f, 0.08f), glm::mix(glm::vec3(0.62f, 0.74f, 0.88f), glm::vec3(0.95f, 0.65f, 0.45f), low * 0.6f), day);
    v.fogEnd = farPlane - 112.0f;
    v.plantFade = m_thirdPerson ? 1.0f : 0.0f; // the camera passes through plants: fade the ones at the lens
    v.fogStart = v.fogEnd * 0.55f;
    v.time = time;
    v.wireframe = m_wireframe;
    // Under water: short blue fog, and the sky is the same blue (the surface is drawn from below).
    {
        const glm::ivec3 c{static_cast<i32>(std::floor(eye.x)), static_cast<i32>(std::floor(eye.y)), static_cast<i32>(std::floor(eye.z))};
        const Voxel w = m_world->voxelAt(c.x, c.y, c.z);
        if (m_content.blockRegistry.liquid(w))
        {
            const bool waterAbove = m_content.blockRegistry.liquid(m_world->voxelAt(c.x, c.y + 1, c.z));
            if (eye.y - static_cast<float>(c.y) < water::surfaceMetres(w, waterAbove, eye.x - static_cast<float>(c.x), eye.z - static_cast<float>(c.z)))
            {
                v.underwater = true;
                const BlockDef& ldef = m_content.blockRegistry.def(w.material());
                if (ldef.light)
                {
                    v.horizon = v.zenith = glm::vec3(ldef.light->color[0], ldef.light->color[1] * 0.45f, ldef.light->color[2] * 0.25f);
                    v.fogStart = -8.0f;
                    v.fogEnd = 4.5f;
                }
                else
                {
                    const glm::vec3 deep = glm::vec3(0.05f, 0.18f, 0.28f) * (0.25f + 0.75f * day);
                    v.horizon = v.zenith = deep;
                    v.fogStart = -18.0f; // the fog is quadratic: starting behind the eye tints even the nearest things
                    v.fogEnd = 12.0f;
                }
            }
        }
    }
    v.lights = gatherLights(eye, time);
    addPlayerLights(v.lights, eye);
    return v;
}

void ClientApp::drawOverlay(float frameMs)
{
    // Crosshair in first person (the online HUD draws its own).
    if (!m_online && !m_thirdPerson)
    {
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        const ImVec2 c{ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f};
        dl->AddLine({c.x - 7, c.y}, {c.x + 7, c.y}, IM_COL32(255, 255, 255, 200), 2.0f);
        dl->AddLine({c.x, c.y - 7}, {c.x, c.y + 7}, IM_COL32(255, 255, 255, 200), 2.0f);
    }
    drawDebugWindow(frameMs);
    if (!m_settings.on(Opt::StatsStrip)) return;

    // F1: a small stats strip in the corner. Everything else is in the F3 Debug window.
    ImGui::SetNextWindowPos({8, 8}, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.55f);
    constexpr ImGuiWindowFlags kStrip = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    if (ImGui::Begin("##stats", nullptr, kStrip))
    {
        const glm::vec3 p = m_player.position;
        const int biome = m_world->generator().biomeAt(floorToInt(p.x), floorToInt(p.z));
        ImGui::Text("%s | %.0f FPS (%.1f ms)", buildFlavor(), m_fps, frameMs);
        ImGui::Text("%.1f, %.1f, %.1f  %s", p.x, p.y, p.z, m_content.worldgen.biomes[static_cast<size_t>(biome)].name.c_str());
        if (m_online) ImGui::Text("RTT %u ms | %zu entities", m_net.roundTripMs(), m_remotes.entities().size());
        ImGui::TextDisabled("%s", keyText(m_devTools ? "F3 debug  {key:stats_strip} hide" : "{key:stats_strip} hide").c_str());
    }
    ImGui::End();
}

void ClientApp::drawDebugWindow(float frameMs)
{
    if (!m_showDebug) return;
    ImGui::SetNextWindowPos({12, 96}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({460, 560}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(0.88f);
    if (!ImGui::Begin("Debug (F3)", &m_showDebug))
    {
        ImGui::End();
        return;
    }

    // Performance.
    ImGui::Text("%s | %s | %.0f FPS (%.2f ms)", buildFlavor(), m_renderer.driverName().c_str(), m_fps, frameMs);
    float maxMs = 0.0f;
    for (float f : m_frameMs) maxMs = std::max(maxMs, f);
    ImGui::PlotLines("##frametimes", m_frameMs.data(), static_cast<int>(m_frameMs.size()), static_cast<int>(m_frameIndex), nullptr,
        0.0f, std::max(20.0f, maxMs), ImVec2(260, 40));
    ImGui::SameLine();
    ImGui::Text("max %.1f ms\n16.7 = 60 FPS", maxMs);
    bool uncapped = !m_renderer.vsync();
    if (ImGui::Checkbox("Uncapped FPS (F2)", &uncapped)) setOption(Opt::Vsync, uncapped ? 0.0f : 1.0f);
    ImGui::SameLine();
    ImGui::TextDisabled("present: %s", m_renderer.presentMode());

    if (ImGui::CollapsingHeader("GPU memory", ImGuiTreeNodeFlags_DefaultOpen))
    {
        const u64 nowMs = SDL_GetTicks();
        if (m_vramAtMs == 0 || nowMs - m_vramAtMs >= 500)
        {
            m_vram = queryVideoMemory(m_renderer.deviceName());
            m_vramAtMs = nowMs;
        }
        constexpr double kMb = 1024.0 * 1024.0;
        const auto mb = [](u64 bytes)
        { return static_cast<double>(bytes) / (1024.0 * 1024.0); };
        if (m_vram.ok)
        {
            ImGui::TextUnformatted(m_vram.adapter.c_str());
            if (m_vram.dedicated > 0)
            {
                ImGui::SameLine();
                ImGui::TextDisabled("(%.1f GB VRAM)", static_cast<double>(m_vram.dedicated) / (kMb * 1024.0));
            }
            const float used = m_vram.localBudget > 0 ? static_cast<float>(static_cast<double>(m_vram.localUsed) / static_cast<double>(m_vram.localBudget)) : 0.0f;
            const std::string label = std::format("{:.0f} / {:.0f} MB", mb(m_vram.localUsed), mb(m_vram.localBudget));
            if (used > 0.9f) ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.9f, 0.3f, 0.2f, 1.0f));
            ImGui::ProgressBar(std::min(used, 1.0f), ImVec2(260, 0), label.c_str());
            if (used > 0.9f) ImGui::PopStyleColor();
            ImGui::SameLine();
            ImGui::TextUnformatted("VRAM used / budget");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("What this process holds in the GPU's own memory, against how much the OS lets it keep\n"
                                  "before it starts moving memory out to system RAM. The budget shrinks when other apps use the GPU.");
            ImGui::Text("Shared (system RAM the GPU reads): %.0f MB", mb(m_vram.sharedUsed));
        }
        else
        {
            ImGui::TextDisabled("VRAM use: not reported on this system");
        }
        const auto& rs = m_renderer.stats();
        ImGui::Text("Chunk meshes: %.1f MB in %u pages (%.0f MB reserved)", mb(rs.gpuBytes), rs.arenaPages,
            static_cast<double>(rs.arenaPages) * 32.0);
        ImGui::Text("Scene triangles: %.2f M", static_cast<double>(rs.sceneTriangles) / 1e6);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("The rest: textures, render targets, the swapchain and the driver's own.");
        ImGui::PopStyleColor();
    }

    drawAudioDebug();
    drawVfxDebug();
    const glm::vec3 p = m_player.position;
    if (ImGui::CollapsingHeader("Player", ImGuiTreeNodeFlags_DefaultOpen))
    {
        const ChunkCoord cc = chunkOf(floorToInt(p.x), floorToInt(p.y), floorToInt(p.z));
        const int biome = m_world->generator().biomeAt(floorToInt(p.x), floorToInt(p.z));
        ImGui::Text("Pos %.1f, %.1f, %.1f  chunk (%d, %d, %d)", p.x, p.y, p.z, cc.x, cc.y, cc.z);
        ImGui::Text("Biome: %s   %s%s", m_content.worldgen.biomes[static_cast<size_t>(biome)].name.c_str(),
            m_player.flying ? "FLYING" : (m_player.onGround ? "on ground" : "airborne"), m_spawned ? "" : " (waiting for terrain)");
        if (auto hit = targetRay(12.0f))
        {
            const auto& def = m_content.blockRegistry.def(hit->voxel.material());
            std::string shape = shapeName(hit->voxel.shape());
            if (hit->voxel.shape() == VoxelShape::Partial)
                shape += std::format(" {}%", 25 * (static_cast<int>(hit->voxel.height()) + 1));
            else if (hit->voxel.shape() >= VoxelShape::Ramp)
                shape += std::format(" {}", orientName(hit->voxel.orientation()));
            ImGui::TextWrapped("Looking at: %s (%s) at %d,%d,%d  %.1f m", def.name.c_str(), shape.c_str(), hit->cell.x, hit->cell.y,
                hit->cell.z, hit->distance);
        }
        else
        {
            ImGui::TextDisabled("Looking at: nothing within 12 m");
        }
        ImGui::Checkbox(keyText("Fly ({key:fly})").c_str(), &m_player.flying);
    }

    // Dev commands (servers started with --dev-commands).
    if (m_online && m_game.character && (m_game.character->flags & net::kCharDevCommands) &&
        ImGui::CollapsingHeader("Dev commands", ImGuiTreeNodeFlags_DefaultOpen))
    {
        const auto& ch = *m_game.character;
        if (ImGui::Button("+1 level")) sendAction(net::ActionKind::SetLevel, {ch.level + 1});
        ImGui::SameLine();
        if (ImGui::Button("Level 10")) sendAction(net::ActionKind::SetLevel, {10});
        ImGui::SameLine();
        if (ImGui::Button("Level 20")) sendAction(net::ActionKind::SetLevel, {20});
        ImGui::SameLine();
        if (ImGui::Button("Level 30")) sendAction(net::ActionKind::SetLevel, {30}); // Stage 14: the cap
        ImGui::SameLine();
        if (ImGui::Button("+1000 gold")) sendAction(net::ActionKind::DevGold, {1000}); // Stage 12: charters, halls, postage
        if (ImGui::Button("Skills 1")) sendAction(net::ActionKind::SetSkill, {1}, {""}); // Stage 10 (docs/SKILLS.md)
        ImGui::SameLine();
        if (ImGui::Button("Skills 10")) sendAction(net::ActionKind::SetSkill, {10}, {""});
        ImGui::SameLine();
        if (ImGui::Button("Skills 50")) sendAction(net::ActionKind::SetSkill, {50}, {""});
        // Stage 11 (docs/FACTIONS.md#reputation): every faction's standing at a tier's start.
        for (const auto& t : m_content.factions.tiers())
        {
            if (&t != &m_content.factions.tiers().front()) ImGui::SameLine();
            if (ImGui::Button(("Rep " + t.name).c_str())) sendAction(net::ActionKind::SetReputation, {t.id == "neutral" ? 0 : t.from}, {""});
        }
        if (ImGui::Button("Return to spawn")) sendAction(net::ActionKind::ReturnToSpawn);
        ImGui::SameLine();
        if (ImGui::Button("Reset class"))
        {
            sendAction(net::ActionKind::ResetClass);
            m_game.classPickerDismissed = false;
        }
        bool noAggro = (ch.flags & net::kCharNoAggro) != 0;
        if (ImGui::Checkbox("Mobs ignore players (--no-aggro)", &noAggro))
            sendAction(net::ActionKind::SetNoAggro, {noAggro ? 1 : 0});
        ImGui::TextUnformatted("Spawn in front of you:");
        float x = 0.0f;
        const float right = ImGui::GetContentRegionAvail().x;
        for (const auto& c : m_content.combat.creatures())
        {
            const float w = ImGui::CalcTextSize(c.name.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f;
            if (x > 0.0f && x + w <= right)
                ImGui::SameLine();
            else
                x = 0.0f;
            if (ImGui::SmallButton(c.name.c_str())) sendAction(net::ActionKind::SpawnCreature, {}, {c.id});
            x += w + ImGui::GetStyle().ItemSpacing.x;
        }
    }

    if (ImGui::CollapsingHeader("World"))
    {
        const auto ws = m_world->stats();
        const auto& rs = m_renderer.stats();
        ImGui::Text("Seed %llu | %u columns loaded", static_cast<unsigned long long>(m_world->seed()), ws.columnsLoaded);
        ImGui::Text("%u generating, %u meshing, %u to upload", ws.columnsPending, ws.meshesPending, ws.meshesQueued);
        ImGui::Text("Chunks: %u meshes, %u drawn, %u culled | %.2f M tris", rs.meshes, rs.drawn, rs.culled,
            static_cast<double>(rs.triangles) / 1e6);
        ImGui::Text("Memory: voxels %.1f MB, GPU meshes %.1f MB", static_cast<double>(ws.voxelBytes) / (1024.0 * 1024.0),
            static_cast<double>(rs.gpuBytes) / (1024.0 * 1024.0));
        ImGui::Text("Last job: gen %.1f ms, mesh %.1f ms", ws.lastGenMs, ws.lastMeshMs);
        ImGui::Text("Textures: %u tiles, %u hot reloads | models: %u reloads", m_atlasTiles > 0 ? m_atlasTiles - 1 : 0, m_atlasReloads,
            m_modelReloads);
        const auto cs = m_compositeCache.stats();
        ImGui::Text("Composite cache: %d/%d slots (hits %llu, misses %llu, evict %llu)", cs.usedSlots, cs.capacity,
            static_cast<unsigned long long>(cs.hits), static_cast<unsigned long long>(cs.misses),
            static_cast<unsigned long long>(cs.evictions));
        ImGui::Text("Point lights: %u nearby of %u loaded", static_cast<u32>(gatherLights(cameraPosition(), 0.0f).size()), ws.lights);
    }

    if (m_online && ImGui::CollapsingHeader("Network")) drawNetworkPanel();

    if (ImGui::CollapsingHeader("Points of interest"))
    {
        ImGui::Text("%zu POIs within 1 km of spawn", m_pois.size());
        const PlacedStamp* nearest = nullptr;
        float nearestD = 1e9f;
        for (const auto& poi : m_pois)
        {
            const float dx = static_cast<float>(poi.minX + poi.sizeX / 2) - p.x, dz = static_cast<float>(poi.minZ + poi.sizeZ / 2) - p.z;
            const float d = std::sqrt(dx * dx + dz * dz);
            if (d < nearestD)
            {
                nearestD = d;
                nearest = &poi;
            }
        }
        if (nearest)
        {
            ImGui::TextWrapped("Nearest: %s (%s) %.0f m away, rotated %d deg", nearest->stamp->meta.id.c_str(),
                nearest->stamp->meta.type.c_str(), nearestD, nearest->rotation * 90);
            if (ImGui::TreeNode("Markers"))
            {
                for (const auto& m : nearest->markers())
                    ImGui::BulletText("%s '%s' at %d, %d, %d", markerName(m.type), m.tag.c_str(), m.pos.x, m.pos.y, m.pos.z);
                ImGui::TreePop();
            }
            if (!nearest->stamp->meta.zones.empty() && ImGui::TreeNode("Zones"))
            {
                for (const auto& z : nearest->zones())
                    ImGui::BulletText("%.*s '%s' [%d,%d,%d]..[%d,%d,%d]", static_cast<int>(stampZoneTypeName(z.type).size()),
                        stampZoneTypeName(z.type).data(), z.tag.c_str(), z.min.x, z.min.y, z.min.z, z.max.x, z.max.y, z.max.z);
                ImGui::TreePop();
            }
        }
        if (ImGui::Button("< Prev POI")) teleportToPoi(-1);
        ImGui::SameLine();
        if (ImGui::Button("Next POI >")) teleportToPoi(1);
        ImGui::SameLine();
        if (ImGui::Button("Spawn")) spawnAt(0.5f, 0.5f);
        ImGui::TextDisabled("Offline, P goes to the next POI and O to the previous one");
    }

    if (ImGui::CollapsingHeader("View"))
    {
        int radius = m_world->viewRadius();
        if (ImGui::SliderInt("View radius", &radius, 4, 20))
        {
            m_settings.hold(Opt::ViewDistance, static_cast<float>(radius)); // further than the settings go, so not saved
            applyOption(Opt::ViewDistance);
            m_saveSettingsAt = m_frameTime + 1.0;
        }
        float hour = static_cast<float>(hourOfDay());
        if (ImGui::SliderFloat("Time of day", &hour, 0.0f, 23.99f, "%.2f h"))
        {
            m_dayHour = hour;
            m_dayAt = m_frameTime;
            m_sunFixed = false;
        }
        if (m_online)
        {
            ImGui::SameLine();
            if (ImGui::SmallButton("Set on server"))
            {
                const int minutes = static_cast<int>(hour * 60.0f);
                sendAction(net::ActionKind::SetTimeOfDay, {minutes / 60, minutes % 60}); // Dev servers (--dev-commands)
            }
        }
        ImGui::Checkbox("Hold the sun still", &m_sunFixed);
        ImGui::BeginDisabled(!m_sunFixed);
        ImGui::SliderFloat("Sun elevation", &m_sunElevation, -0.3f, 1.55f);
        ImGui::SliderFloat("Sun azimuth", &m_sunAzimuth, -kPi, kPi);
        ImGui::EndDisabled();
        if (float fov = m_fov; ImGui::SliderFloat("FOV", &fov, 50.0f, 100.0f, "%.0f")) setOption(Opt::Fov, fov);
        ImGui::Checkbox("Wireframe", &m_wireframe);
        if (bool strip = m_settings.on(Opt::StatsStrip); ImGui::Checkbox(keyText("Stats strip ({key:stats_strip})").c_str(), &strip)) setOption(Opt::StatsStrip, strip ? 1.0f : 0.0f);
        ImGui::Checkbox("Station and light labels", &m_debugLabels);
        ImGui::Checkbox("Creature nav paths (server --debug-paths)", &m_debugNavPaths);
    }

    if (ImGui::CollapsingHeader("Connection and assets"))
    {
        const auto state = m_net.state();
        ImGui::Text("Server: %s:%u   Player: %s", m_host.c_str(), m_port, m_playerName.c_str());
        ImGui::TextColored(stateColor(state), "State: %s", net::nameOf(state));
        if (state == net::ConnectionState::Connected && m_net.welcome())
        {
            const auto& w = *m_net.welcome();
            ImGui::TextWrapped("clientId %u on '%s' | %u Hz | seed %llu | RTT %u ms", w.clientId, w.serverName.c_str(), w.tickRate,
                static_cast<unsigned long long>(w.worldSeed), m_net.roundTripMs());
            if (ImGui::Button("Disconnect")) m_net.disconnect(net::DisconnectReason::ClientQuit);
        }
        else
        {
            if (state == net::ConnectionState::Rejected && m_net.rejection())
                ImGui::TextWrapped("Rejected: %s - %s", net::nameOf(m_net.rejection()->reason), m_net.rejection()->message.c_str());
            const bool busy = state == net::ConnectionState::Connecting || state == net::ConnectionState::Handshaking || state == net::ConnectionState::Lobby;
            ImGui::BeginDisabled(busy);
            if (ImGui::Button("Connect")) connect();
            ImGui::EndDisabled();
        }
        ImGui::TextWrapped("assets: %s (%s)", m_assets.paths.assetsRoot.generic_string().c_str(), m_assets.paths.assetsSource.c_str());
        ImGui::TextWrapped("cache: %s (%s)", m_assets.paths.cacheRoot.generic_string().c_str(), m_assets.paths.cacheSource.c_str());
        ImGui::Text("Content hash %016llx", static_cast<unsigned long long>(m_content.contentHash));
        ImGui::Text("Shaders from %s", m_renderer.shaderSource().c_str());
    }

    ImGui::Separator();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", keyText("Keys: {key:stats_strip} stats, F2 uncapped FPS, F3 this window, {key:camera} camera, {key:fly} fly").c_str());
    ImGui::PopStyleColor();
    ImGui::End();
}

// ---- benchmark ------------------------------------------------------------------------------

void ClientApp::updateBench(float dt)
{
    m_bench.elapsed += dt;
    if (m_bench.observe)
    {
        // Orbit the hub (world spawn) where the hub bots crowd, everyone in view.
        if (!m_bench.recording)
        {
            m_bench.warmup += dt;
            const bool ready = m_online && m_world->settled() && m_remotes.entities().size() >= m_bench.minPlayers;
            if (ready || m_bench.warmup > 60.0f)
            {
                m_bench.recording = true;
                m_bench.elapsed = 0.0f;
                BQ_LOG_INFO("bench", "observer ready after {:.1f} s ({} players in view); recording {} s", m_bench.warmup,
                    m_remotes.entities().size(), m_bench.duration);
            }
        }
        else
        {
            m_bench.samples.push_back(dt * 1000.0f);
            m_bench.avatarSum += static_cast<double>(m_playersDrawn);
        }
        m_bench.orbit += dt * 0.2f;
        const glm::vec3 centre{0.5f, m_world->generator().surfaceHeight(0, 0) + 1.0f, 0.5f};
        const glm::vec3 cam = centre + glm::vec3(std::cos(m_bench.orbit) * 34.0f, 16.0f, std::sin(m_bench.orbit) * 34.0f);
        m_cameraOverride = cam;
        const glm::vec3 d = centre - cam;
        m_yaw = std::atan2(d.x, -d.z);
        m_pitch = std::atan2(d.y, std::sqrt(d.x * d.x + d.z * d.z));
        if (m_bench.recording && m_bench.elapsed >= m_bench.duration) finishBench();
        return;
    }
    if (!m_bench.recording)
    {
        m_bench.warmup += dt;
        if (m_world->settled() || m_bench.warmup > 45.0f)
        {
            // Route: hop between the nearest POIs, 14 m above their ground.
            glm::vec3 at = m_player.position;
            std::vector<const PlacedStamp*> left;
            for (const auto& p : m_pois) left.push_back(&p);
            for (int i = 0; i < 10 && !left.empty(); ++i)
            {
                auto best = std::min_element(left.begin(), left.end(), [&](const PlacedStamp* a, const PlacedStamp* b)
                {
                    auto d = [&](const PlacedStamp* s)
                    {
                        const float dx = static_cast<float>(s->minX) - at.x, dz = static_cast<float>(s->minZ) - at.z;
                        return dx * dx + dz * dz;
                    };
                    return d(a) < d(b);
                });
                const PlacedStamp* s = *best;
                left.erase(best);
                at = {static_cast<float>(s->minX + s->sizeX / 2), static_cast<float>(s->groundY) + 14.0f, static_cast<float>(s->minZ + s->sizeZ / 2)};
                m_bench.route.push_back(at);
            }
            m_bench.recording = true;
            m_bench.elapsed = 0.0f;
            BQ_LOG_INFO("bench", "world settled after {:.1f} s; recording {} s over {} waypoints", m_bench.warmup, m_bench.duration,
                m_bench.route.size());
        }
        return;
    }
    m_bench.samples.push_back(dt * 1000.0f);
    if (!m_bench.route.empty())
    {
        const glm::vec3 target = m_bench.route[m_bench.leg % m_bench.route.size()];
        glm::vec3 d = target - m_player.position;
        const float dist = glm::length(d);
        if (dist < 4.0f)
        {
            ++m_bench.leg;
        }
        else
        {
            constexpr float speed = 22.0f; // ~80 km/h: fast enough to stream new terrain all the time
            m_playerPrev = m_player;
            m_player.position += d / dist * std::min(dist, speed * dt);
            const float targetYaw = std::atan2(d.x, -d.z);
            m_yaw += std::remainder(targetYaw - m_yaw, 2.0f * kPi) * std::min(1.0f, dt * 2.0f);
            m_pitch = -0.32f;
        }
    }
    if (m_bench.elapsed >= m_bench.duration) finishBench();
}

void ClientApp::finishBench()
{
    auto s = m_bench.samples;
    if (s.empty())
    {
        m_quitRequested = true;
        return;
    }
    std::sort(s.begin(), s.end());
    double sum = 0.0;
    for (float v : s) sum += v;
    const double avg = sum / static_cast<double>(s.size());
    auto pct = [&](double q)
    { return s[std::min(s.size() - 1, static_cast<size_t>(q * static_cast<double>(s.size())))]; };
    const auto slow = std::count_if(s.begin(), s.end(), [](float v)
    {
        return v > 1000.0f / 60.0f;
    });
    const auto ws = m_world->stats();
    const auto& rs = m_renderer.stats();
    const std::string title = m_bench.observe ? std::format("BlockQuest Stage 2 observer benchmark (orbiting the hub, avg {:.1f} players drawn, {} in view at end)",
                                                    m_bench.avatarSum / static_cast<double>(s.size()), m_remotes.entities().size()) :
                                                std::string("BlockQuest Stage 1 benchmark");
    const std::string report = title + "\n" + std::format("build {} | driver {} | {}x{} | view radius {} columns | seed {}\n"
                                                          "frames {} over {:.1f} s (route: {} POIs, 22 m/s)\n"
                                                          "avg {:.2f} ms ({:.0f} FPS) | p50 {:.2f} ms | p95 {:.2f} ms | p99 {:.2f} ms | max {:.2f} ms | {} frames over 16.7 ms\n"
                                                          "end state: {} columns, {} meshes, {} drawn, {:.2f} M tris, GPU meshes {:.1f} MB, voxels {:.1f} MB, {} lights\n",
                                                  buildFlavor(), m_renderer.driverName(), m_renderer.width(), m_renderer.height(), m_world->viewRadius(), m_world->seed(), s.size(), m_bench.duration, m_bench.route.size(), avg, 1000.0 / avg, pct(0.5), pct(0.95), pct(0.99), s.back(), slow, ws.columnsLoaded, rs.meshes, rs.drawn, static_cast<double>(rs.triangles) / 1e6, static_cast<double>(rs.gpuBytes) / (1024.0 * 1024.0), static_cast<double>(ws.voxelBytes) / (1024.0 * 1024.0), ws.lights);
    BQ_LOG_INFO("bench", "\n{}", report);
    if (auto out = m_cli.get("bench-summary")) std::ofstream(*out) << report; // overwrite: one result for scripts
    const auto path = m_assets.paths.cacheRoot / "logs" / m_cli.getOr("bench-out", "bench_stage1.txt");
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream(path, std::ios::app) << report << '\n';
    BQ_LOG_INFO("bench", "appended to {}", path.string());
    m_quitRequested = true;
}

// ---- main loop ------------------------------------------------------------------------------

int ClientApp::run()
{
    if (!init())
    {
#if defined(BQ_SHIPPING)
        // A player who double-clicked the game sees no log. Runs by scripts must not wait for a click.
        if (!m_cli.has("hidden") && !m_cli.has("quit-after") && !m_cli.has("ui-screenshot"))
        {
            std::string why = crash::lastError(); // "[    0.013] ERROR [vfs] what happened"
            if (const auto tag = why.find("] ", why.find("ERROR [")); tag != std::string::npos) why.erase(0, tag + 2);
            std::string text = "BlockQuest couldn't start.\n\n" + why;
            if (const auto file = log::filePath(); !file.empty()) text += "\n\nThe log is " + file.string();
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "BlockQuest", text.c_str(), nullptr);
        }
#endif
        shutdown();
        return 1;
    }
    if (auto dir = m_cli.get("ui-screenshot"))
    {
        const int rc = runUiScreenshots(dir->empty() ? (m_assets.paths.cacheRoot / "debug" / "ui").generic_string() : *dir);
        shutdown();
        return rc;
    }
    const double quitAfter = m_cli.getIntOr("quit-after", 0); // used by run/smoke scripts
    // --screenshot FILE.png: one frame to a PNG, a second before --quit-after (or at 5 s), or at
    // --screenshot-at SECONDS (fractions allowed: catching a moment of an effect).
    std::optional<std::string> screenshot = m_cli.get("screenshot");
    const double screenshotAt = m_cli.has("screenshot-at") ? std::stod(m_cli.getOr("screenshot-at", "5")) : quitAfter > 1 ? quitAfter - 1 :
                                                                                                                            5;
    const auto start = Clock::now();
    auto last = start;
    double fpsTimer = 0.0;
    int fpsFrames = 0;

    // Per-section CPU timings of the previous frame, logged when a frame runs long (hitch hunting).
    double prevSections[6] = {};
    const char* sectionNames[6] = {"events", "sim", "world", "upload", "ui", "render"};
    bool running = true;
    // Stage 17: a freeze names what it was in, also while it lasts.
    FrameWatch watch({.tag = "perf", .what = "frame", .slowMs = kFreezeMs, .stuckSeconds = 1.0});
    while (running && !m_quitRequested)
    {
        watch.beginFrame();
        FrameWatch::step("events");
        double sections[6] = {};
        auto mark = Clock::now();
        auto lap = [&](int i)
        {
            const auto n = Clock::now();
            sections[i] = Seconds(n - mark).count() * 1000.0;
            mark = n;
            if (i < 5) FrameWatch::step(sectionNames[i + 1]);
        };
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) handleEvent(ev, running);
        const auto now = Clock::now();
        const float dt = static_cast<float>(Seconds(now - last).count());
        last = now;
        const double t = secondsSince(start);
        if (quitAfter > 0 && t >= quitAfter) running = false;
        if (screenshot && t >= screenshotAt)
        {
            m_renderer.captureNextFrame(*screenshot);
            screenshot.reset();
        }
        const double frameCap = m_settings.choiceValue(Opt::FrameLimit); // 0: none
        const bool slow = dt > std::max(0.025, frameCap > 0.0 ? 1.5 / frameCap : 0.0) && t > 2.0;
        if (slow)
            BQ_LOG_DEBUG("perf", "slow frame {:.1f} ms: {} {:.1f} | {} {:.1f} | {} {:.1f} | {} {:.1f} | {} {:.1f} | {} {:.1f}", dt * 1000.0f,
                sectionNames[0], prevSections[0], sectionNames[1], prevSections[1], sectionNames[2], prevSections[2],
                sectionNames[3], prevSections[3], sectionNames[4], prevSections[4], sectionNames[5], prevSections[5]);
        if (slow)
            BQ_LOG_DEBUG("perf", "  render phases: upload {:.1f} ms ({} meshes), acquire {:.1f} ms, submit {:.1f} ms",
                m_renderer.stats().uploadMs, m_renderer.stats().uploadsLastFrame, m_renderer.stats().acquireMs,
                m_renderer.stats().submitMs);
        lap(0);

        {
            BQ_FRAME_SECTION("network");
            m_net.service(0);
        }
        const bool connected = m_net.state() == net::ConnectionState::Connected && m_net.welcome();
        if (connected && !m_online)
        {
            BQ_FRAME_SECTION("joining");
            beginOnlineSession();
        }
        else if (!connected && m_online)
        {
            BQ_FRAME_SECTION("leaving");
            endOnlineSession();
        }
        else if (m_flow == AppFlow::Connecting)
        {
            const auto st = m_net.state();
            if (st == net::ConnectionState::Rejected || st == net::ConnectionState::Failed)
            {
                if (const auto& rej = m_net.rejection())
                    m_startup.charStatus = std::format("Connection rejected: {} ({})", rej->message, net::nameOf(rej->reason));
                else
                    m_startup.charStatus = "Could not connect to server.";
                m_startup.charError = true;
                m_flow = m_startup.enabled ? AppFlow::CharacterSelect : AppFlow::OfflinePreview;
            }
        }
        m_frameTime = t;
        updateSettings(t);
        if (m_startup.lobby && !m_online) pumpLobby(); // Stage 16: the character lobby's answers
        if (m_online)
        {
            BQ_FRAME_SECTION("messages");
            handleNetMessages(t);
        }
        pressTestKeys(t);
        if (m_online) sendTestChat(t);
        if (m_textureWatch && t >= m_nextTexturePoll)
        {
            m_nextTexturePoll = t + 0.5;
            bool atlas = false, grade = false;
            for (const auto& path : m_textureWatch->poll())
                (path.starts_with("assets:/render/") ? grade : atlas) = true;
            if (grade) m_renderer.loadColorGrade(m_assets.vfs);
            if (atlas) rebuildAtlas(false);
        }
        {
            BQ_FRAME_SECTION("models");
            pollModels(t);
        }

        if (m_online) updateOnlinePlayer(dt, t);
        if (m_bench.active) updateBench(dt);
        else if (!m_online && !isStartupMenu(m_flow)) updatePlayer(dt);
        updateCamera(dt);
        {
            BQ_FRAME_SECTION("audio");
            updateAudio(t);
        }
        lap(1);

        m_world->update(m_player.position, viewForward());
        lap(2);
        for (const auto& c : m_world->takeUnloaded()) m_renderer.removeColumn(c);
        for (auto& m : m_world->takeMeshes(static_cast<size_t>(m_cli.getIntOr("upload-budget", 24)))) m_renderer.uploadMesh(m.coord, m.mesh);
        lap(3);

        m_frameMs[m_frameIndex] = dt * 1000.0f;
        m_frameIndex = (m_frameIndex + 1) % m_frameMs.size();
        ++fpsFrames;
        fpsTimer += dt;
        if (fpsTimer >= 0.5)
        {
            m_fps = static_cast<float>(fpsFrames / fpsTimer);
            fpsFrames = 0;
            fpsTimer = 0.0;
        }

        FrameView view = buildFrameView(static_cast<float>(t));
        {
            BQ_FRAME_SECTION("avatars");
            buildAvatars(view, t);
        }
        setNodeJiggle(view, t);
        addNodeModels(view);
        updateVfx(view, t, dt);

        imguiNewFrame();
        m_marks.begin();
        view.marks = &m_marks;
        updateTownSigns(view); // signpost faces, drawn with the world (needs ImGui's font: after NewFrame)
        updateBazaarStalls(view); // milestone 8: stall signs and goods (after the signposts: it adds to their faces)
        drawNameTags(view);
        drawOverlay(dt * 1000.0f);
        drawGameplayHud(view);
        // Hover highlight: a loot block or the creature under the cursor glows, gently pulsing
        // (creatures were flagged in buildAvatars, from the last frame's hover).
        if (m_game.hoverLoot)
        {
            view.highlightBlock = true;
            view.highlightCell = *m_game.hoverLoot;
        }
        view.highlightColor = glm::vec3(0.6f, 0.46f, 0.15f) * (calm() ? 0.75f : 0.75f + 0.25f * static_cast<float>(std::sin(t * 4.0)));
        if (m_uiReady) m_renderer.drawUiAfterImguiBackground(); // world markers stay under the game UI
        ImGui::Render();
        {
            BQ_FRAME_SECTION("game ui");
            updateGameUi(view, t);
        }
        FrameWatch::step("discord");
        m_discord.update(buildDiscordActivity(), t);
        lap(4);

        if (m_compositeCache.hasDirtyUploads()) m_renderer.uploadCompositeSlots(m_compositeCache.takeDirtyUploads());
        const bool drawUi = m_uiReady && !m_hideUi;
        if (!m_renderer.renderFrame(view, ImGui::GetDrawData(), drawUi ? &m_uiDraw : nullptr, drawUi ? &m_ui.atlas() : nullptr) &&
            (SDL_GetWindowFlags(m_window) & SDL_WINDOW_MINIMIZED))
            SDL_Delay(16);
        lap(5);
        std::copy(std::begin(sections), std::end(sections), std::begin(prevSections));
        watch.endFrame();
        // The player's frame limit: what is left of this frame's share is slept away.
        if (frameCap > 0.0)
            if (const double left = 1.0 / frameCap - Seconds(Clock::now() - now).count(); left > 0.0) SDL_DelayPrecise(static_cast<Uint64>(left * 1e9));
    }

    BQ_LOG_INFO("client", "window closed, shutting down");
    shutdown();
    return 0;
}

void ClientApp::shutdown()
{
    m_discord.shutdown();
    shutdownVfx();
    shutdownAudio();
    saveUiLayout();
    saveSettings();
    const auto s = m_net.state();
    if (s == net::ConnectionState::Connected || s == net::ConnectionState::Handshaking || s == net::ConnectionState::Lobby)
        m_net.disconnect(net::DisconnectReason::ClientQuit);
    m_worldMap.painted->stale = true;
    m_world.reset(); // waits for its jobs
    m_jobs.reset();
    m_marks.release(); // before ImGui's context goes: the list is registered with it
    imguiShutdown(m_renderer);
    m_imguiReady = false;
    m_renderer.shutdown();
    if (m_window)
    {
        SDL_DestroyWindow(m_window);
        m_window = nullptr;
    }
    if (m_sdlReady)
    {
        SDL_Quit();
        m_sdlReady = false;
    }
}

} // namespace bq::client
