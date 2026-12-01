#pragma once
// The authoritative game session: ServerHost (network) + ServerWorld (voxels) + PlayerSim per
// player + AOI replication + chunk streaming + metrics. Lives in Shared so the dedicated server,
// the loopback integration tests and tools all run the same code.
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/items/ActionBar.h"
#include "bq/items/Inventory.h"
#include "bq/net/ItemMessages.h"
#include "bq/net/ServerHost.h"
#include "bq/sim/ChunkStreamer.h"
#include "bq/sim/EventBus.h"
#include "bq/sim/PlayerSim.h"
#include "bq/sim/Replication.h"
#include "bq/sim/ServerWorld.h"
#include "bq/worldgen/WorldGenerator.h"

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace bq::vfs { class Vfs; }
namespace bq::script { class ScriptHost; }

namespace bq::sim {

// The colour a player's avatar gets from their name (the server sends it to everyone else).
u32 playerColorFor(std::string_view name);

struct GameServerConfig {
    net::ServerHostConfig host;
    bool allowFly = false;
    bool allowDebugSpawn = false; // honour ClientHello debug spawn positions (bots, tests)
    bool streamFull = false;
    bool testEdits = false;       // build a marker pillar at spawn (exercises the ChunkData path)
    // Stage 3 gameplay.
    const vfs::Vfs* vfs = nullptr;  // enables Lua gameplay scripts (assets:/scripts)
    bool scriptHotReload = false;   // Dev: reload changed scripts while running
    std::vector<ItemStack> starterKit; // given to every joining player (testing / demos)
    double timerScale = 1.0;           // scales regrow / chest refill times (tests use small values)
    bool demoGear = false;             // Dev: every joining player wears a full gear set (visual QA)
    bool spawnStations = false;        // Dev play tests: put a workbench, forge and runeforge in front of each joining player
    // Action bars are saved here as <character name>.json (ADR-0015). Empty: kept in memory for
    // the server's lifetime only (tests).
    std::filesystem::path actionBarDir;
};

// Materials, stations and runes for trying the crafting loop without gathering (--starter-kit).
std::vector<ItemStack> demoStarterKit();

// One second of server metrics.
struct ServerSecond {
    double time = 0.0;
    double duration = 0.0; // length of this window (just over 1 s)
    u32 ticks = 0;
    double tickAvgMs = 0.0, tickP99Ms = 0.0, tickMaxMs = 0.0;
    double simMs = 0.0, replicationMs = 0.0, streamMs = 0.0; // averages per tick
    u32 players = 0;
    u64 wireSent = 0, wireReceived = 0;   // bytes this second (ENet: payload + protocol headers)
    u64 datagramsSent = 0, datagramsReceived = 0;
    u64 snapshotBytes = 0, streamBytes = 0;
    u32 columnsLoaded = 0, generating = 0;
    double avgEntitiesKnown = 0.0;
    double maxOldestUpdate = 0.0;
    std::vector<double> tickSamples; // every tick's duration this second (ms)
};

class GameServer {
public:
    GameServer(const GameContent& content, u64 seed, JobSystem& jobs, GameServerConfig cfg);
    ~GameServer();

    bool start();
    // Pump the network (call every loop iteration, not just on ticks).
    void service(double now, u64 tick);
    // One fixed simulation step: inputs -> physics -> replication -> streaming.
    void tick(u64 tickIndex, double now);
    void shutdown();

    size_t playerCount() const { return m_players.size(); }
    const net::ServerHost& host() const { return m_host; }
    ServerWorld& world() { return *m_world; }
    const WorldGenerator& generator() const { return *m_generator; }
    const ChunkStreamer& streamer() const { return *m_streamer; }

    // Metrics: completed seconds since the last call.
    std::vector<ServerSecond> takeSeconds();

    // Test/debug access.
    struct PlayerInfo { u32 clientId; net::NetId id; glm::vec3 position; u32 lastInput; };
    std::vector<PlayerInfo> players() const;
    // Gameplay test access (by entity id). Null if no such player.
    const Inventory* inventoryOf(net::NetId id) const;
    Inventory* inventoryOf(net::NetId id);
    const StatMap* statsOf(net::NetId id) const;
    const ActionBar* actionBarOf(net::NetId id) const;
    EventBus& events() { return m_events; }
    script::ScriptHost* scripts() { return m_scripts.get(); }

private:
    struct Player {
        u32 clientId = 0;
        net::NetId id = 0;
        std::string name;
        u32 color = 0xFFFFFFFF;
        PlayerSim sim;
        bool settled = false; // pushed out of terrain after its column loaded
        std::unique_ptr<ClientView> view;
        // Stage 3: items and stats.
        Inventory inv;
        StatMap stats;
        CharacterParams params;     // movement params scaled by move_speed / jump_power
        bool statsDirty = true;     // recompute (and send PlayerStats) at the end of the tick
        bool inventorySent = false; // the full InventoryState goes out on the first sync
        net::Packet appearance;     // encoded EntityAppearance (cached for new observers)
        net::EntityAppearance appearanceData;
        std::vector<std::string> pendingMessages; // ServerMessage text queued by scripts / systems
        struct Gather {
            bool active = false;
            glm::ivec3 cell{0};
            Voxel node;
            glm::vec3 from{0.0f};
            double start = 0.0, duration = 0.0;
        } gather;
        u32 props = 0; // placed props still in the world
        bool stationsPending = false; // spawnStations: place them once the player has settled on loaded ground
        ActionBar bar;
        bool barSent = false;         // ActionBarState goes out on the first sync and after edits
    };

    void onJoin(const net::ConnectedClient& c, net::ServerWelcome& w);
    void onJoined(const net::ConnectedClient& c);
    void onLeft(const net::ConnectedClient& c);
    void handleMessages(double now);
    glm::vec3 spawnPoint(const net::ConnectedClient& c);
    void applyTestEdits();
    // Stage 3 gameplay (GameServerItems.cpp).
    void initGameplay();
    void bindScriptApi();
    void initPlayerItems(Player& p);
    void loadActionBar(Player& p);
    void saveActionBar(const Player& p);
    std::filesystem::path actionBarPath(const std::string& name) const;
    void handleAction(Player& p, const net::PlayerAction& a);
    net::ActionResult runAction(Player& p, const net::PlayerAction& a);
    net::ActionResult runWorldAction(Player& p, const net::PlayerAction& a); // gather, chests, props (GameServerWorld.cpp)
    void syncPlayerItems(Player& p);
    bool nearStation(const Player& p, const std::string& block) const;
    Player* playerByEntity(net::NetId id);
    // World interaction (GameServerWorld.cpp).
    bool editVoxel(const glm::ivec3& cell, Voxel v); // setVoxel + BlockUpdate to clients with the column
    // Natural partial-height / ramp terrain a prop may stand in (on the full block beneath it).
    bool sinkableTerrain(const glm::ivec3& cell) const;
    void placeStarterStations(Player& p);
    bool inReach(const Player& p, const glm::ivec3& cell) const;
    void tickWorldGameplay(double now);
    void finishGather(Player& p);
    void cancelGather(Player& p, const std::string& why);
    u32 rollCount(u32 min, u32 max);
    void message(Player& p, std::string text);

    const GameContent& m_content;
    GameServerConfig m_cfg;
    std::unique_ptr<WorldGenerator> m_generator;
    std::unique_ptr<ServerWorld> m_world;
    std::unique_ptr<ChunkStreamer> m_streamer;
    net::ServerHost m_host;
    ReplicationConfig m_repl;
    PlayerSimConfig m_simCfg;
    std::unordered_map<u32, Player> m_players; // by clientId
    std::unordered_map<net::NetId, u32> m_byEntity;
    net::NetId m_nextEntity = 1;
    u32 m_joinCount = 0;
    bool m_editsApplied = false;
    double m_now = 0.0;
    std::unique_ptr<script::ScriptHost> m_scripts;
    EventBus m_events;
    u64 m_nextGearUid = 1;
    struct Timer { glm::ivec3 cell; Voxel from, to; double at; }; // regrow nodes / refill chests
    std::vector<Timer> m_timers;
    struct Prop { std::string owner; std::string item; Voxel replaced; }; // replaced: restored on pickup
    std::unordered_map<u64, Prop> m_props; // by packed cell
    u64 m_rngState = 0;
    std::unordered_map<std::string, ActionBar> m_bars; // by character name: survives reconnects
public:
    static constexpr float kReach = 5.0f;
    static constexpr u32 kMaxProps = 8;
    size_t pendingTimers() const { return m_timers.size(); }
private:

    // Metrics.
    std::vector<double> m_tickMs;
    double m_simAcc = 0, m_replAcc = 0, m_streamAcc = 0;
    u64 m_snapshotBytes = 0, m_streamBytesAtSecond = 0;
    double m_secondStart = -1.0;
    net::HostTraffic m_trafficAtSecond;
    double m_knownAcc = 0, m_oldestMax = 0;
    u32 m_knownSamples = 0;
    std::vector<ServerSecond> m_seconds;
};

} // namespace bq::sim
