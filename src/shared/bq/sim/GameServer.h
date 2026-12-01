#pragma once
// The authoritative game session: ServerHost (network) + ServerWorld (voxels) + PlayerSim per
// player + AOI replication + chunk streaming + metrics. Lives in Shared so the dedicated server,
// the loopback integration tests and tools all run the same code.
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/net/ServerHost.h"
#include "bq/sim/ChunkStreamer.h"
#include "bq/sim/PlayerSim.h"
#include "bq/sim/Replication.h"
#include "bq/sim/ServerWorld.h"
#include "bq/worldgen/WorldGenerator.h"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace bq::sim {

struct GameServerConfig {
    net::ServerHostConfig host;
    bool allowFly = false;
    bool allowDebugSpawn = false; // honour ClientHello debug spawn positions (bots, tests)
    bool streamFull = false;
    bool testEdits = false;       // build a marker pillar at spawn (exercises the ChunkData path)
};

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

private:
    struct Player {
        u32 clientId = 0;
        net::NetId id = 0;
        std::string name;
        u32 color = 0xFFFFFFFF;
        PlayerSim sim;
        bool settled = false; // pushed out of terrain after its column loaded
        std::unique_ptr<ClientView> view;
    };

    void onJoin(const net::ConnectedClient& c, net::ServerWelcome& w);
    void onJoined(const net::ConnectedClient& c);
    void onLeft(const net::ConnectedClient& c);
    void handleMessages(double now);
    glm::vec3 spawnPoint(const net::ConnectedClient& c);
    void applyTestEdits();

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
