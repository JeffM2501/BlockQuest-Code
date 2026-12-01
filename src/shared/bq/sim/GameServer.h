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
#include "bq/net/CombatMessages.h"
#include "bq/sim/ChunkStreamer.h"
#include "bq/sim/CombatState.h"
#include "bq/sim/EventBus.h"
#include "bq/sim/PlayerSim.h"
#include "bq/sim/Replication.h"
#include "bq/sim/ServerWorld.h"
#include "bq/worldgen/WorldGenerator.h"

#include <entt/entt.hpp>

#include <filesystem>
#include <optional>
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
    // Characters (class, level, XP, action bar) are saved here as <name>.json (ADR-0015,
    // ADR-0018). Empty: kept in memory for the server's lifetime only (tests).
    std::filesystem::path characterDir;
    // Stage 3 saved only action bars, here; read once to migrate them into character files.
    std::filesystem::path legacyActionBarDir;
    // Stage 4 combat.
    bool combatArena = false;   // Dev: training dummies and brute spawners near world spawn
    int arenaCreatures = 0;     // load tests: this many more dummy / brute spawners in a ring around spawn
    bool devCommands = false;   // Dev: SpawnCreature / SetLevel / SetClass actions
    int startLevel = 1;         // Dev: new characters start at this level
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
    // Combat test access (Stage 4).
    const Combatant* combatantOf(net::NetId id) const;
    Combatant* combatantOf(net::NetId id);
    net::NetId spawnCreature(const std::string& creatureId, const glm::vec3& position, float yaw = 0.0f);
    std::vector<net::NetId> creatures() const;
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
        // Stage 4.
        entt::entity combat = entt::null;
        u32 dodgesCharged = 0;        // PlayerSim::dodgesStarted() already paid for
        std::string cls, spec;        // class ids ("" = not chosen yet)
        int level = 1;
        u32 xp = 0;
        std::vector<const AbilityDef*> known;
        std::unordered_map<const AbilityDef*, double> cooldownUntil;
        double gcdUntil = 0.0;
        bool characterSent = false;   // CharacterState goes out on the first sync and after changes
        struct Cast {
            const AbilityDef* ability = nullptr;
            net::CastRequest req;
            glm::vec3 from{0.0f};     // where the cast started (moving away interrupts)
            double end = 0.0;         // cast finishes / channel stops
            double nextTick = 0.0;    // channels
            bool channel = false;
        } cast;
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
    // Characters (GameServerCharacter.cpp; docs/CLASSES_AND_ABILITIES.md).
    void loadCharacter(Player& p);
    void saveCharacter(const Player& p);
    std::filesystem::path characterPath(const std::filesystem::path& dir, const std::string& name) const;
    void recomputeKnown(Player& p);
    StatMap baseStatsFor(const Player& p) const; // game.json base + class / specialization at level
    void grantXp(Player& p, u32 xp);
    void setLevel(Player& p, int level);
    void sendCharacterState(Player& p);
    net::ActionResult runCharacterAction(Player& p, const net::PlayerAction& a);
    // Abilities (GameServerAbilities.cpp; docs/COMBAT.md).
    void handleCast(Player& p, const net::CastRequest& req);
    std::string castBlocker(Player& p, const AbilityDef& a) const; // why it can't be cast now ("" = it can)
    void beginAbility(Player& p, const AbilityDef& a, const net::CastRequest& req);
    void executeAbility(Player& p, const AbilityDef& a, const net::CastRequest& req, bool channelTick);
    void interruptCast(Player& p, const std::string& why);
    void sendCastEvent(const Player& caster, const net::CastEvent& ev);
    void tickAbilities(double now);
    void bindCombatApi();
    // Where the aim ray meets the world (or a combatant) within `range` of the caster's head.
    glm::vec3 aimPoint(const Player& p, const net::CastRequest& req, float range, net::NetId* hitEntity) const;
    // The soft-lock target, if the hint is a valid one for this ability (rewound to the view tick).
    net::NetId softLock(const Player& p, const AbilityDef& a, const net::CastRequest& req) const;
    bool lineOfSight(const glm::vec3& a, const glm::vec3& b) const;
    void hitWith(const Player& p, const AbilityDef& a, net::NetId target);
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
    std::string rollLootInto(Player& p, const LootTable& table);

    // Combat (GameServerCombat.cpp; docs/COMBAT.md).
    struct HitSpec {
        double power = 0.0, coeff = 0.0;
        DamageType type = DamageType::Physical;
        bool heal = false;
        u32 what = 0;           // ability / status hash for CombatEvents (0 = creature swing)
        bool canBlock = true;
        double threat = 1.0;
        bool fromStatus = false;
    };
    entt::entity addCombatant(net::NetId id, bool isPlayer);
    entt::entity entityOf(net::NetId id) const;
    void removeCombatant(net::NetId id);
    net::NetId spawnCreatureAt(const CreatureDef& def, const glm::vec3& position, float yaw, int spawner);
    // Damage or heal `dst` from `src` (0 = environment). Returns what happened, or nullopt if not allowed.
    std::optional<HitResult> applyHit(net::NetId src, net::NetId dst, const HitSpec& spec);
    bool applyStatus(net::NetId dst, const StatusDef& def, net::NetId caster);
    void killCombatant(net::NetId victim, net::NetId killer);
    void respawnPlayer(Player& p);
    void refreshCombatStats(Combatant& c, Player* p);
    void tickCombat(double now, u32 tick);
    void tickCreature(Combatant& c, Creature& cr, double now, const VoxelCollision& collision);
    void placeCombatArena();
    void sendCombatTraffic();
    bool hostile(const Combatant& a, const Combatant& b) const { return a.isPlayer != b.isPlayer; }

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
    struct CharacterRecord { std::string cls, spec; int level = 1; u32 xp = 0; ActionBar bar; };
    std::unordered_map<std::string, CharacterRecord> m_characters; // by name: survives reconnects
    struct Projectile {
        u32 id = 0;
        net::NetId owner = 0;
        const AbilityDef* ability = nullptr;
        glm::vec3 position{0.0f}, velocity{0.0f};
        float gravity = 0.0f, travelled = 0.0f, maxDistance = 0.0f;
    };
    std::vector<Projectile> m_projectiles;
    u32 m_nextProjectile = 1;
    struct PendingAoe { const AbilityDef* ability = nullptr; net::NetId caster = 0; glm::vec3 centre{0.0f}; double at = 0.0; };
    std::vector<PendingAoe> m_aoes;
    // Combat.
    entt::registry m_reg;
    std::unordered_map<net::NetId, entt::entity> m_combatIds;
    std::vector<net::CombatEvent> m_combatEvents; // this tick's, sent to everyone near either side
    std::vector<CreatureSpawner> m_spawners;
    std::vector<net::NetId> m_removedEntities;   // despawned this tick (creatures)
    bool m_arenaPlaced = false;
    u32 m_tick = 0;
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
