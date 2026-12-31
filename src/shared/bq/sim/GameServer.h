#pragma once
// The authoritative game session: ServerHost (network) + ServerWorld (voxels) + PlayerSim per
// player + AOI replication + chunk streaming + metrics. Lives in Shared so the dedicated server,
// the loopback integration tests and tools all run the same code.
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/items/ActionBar.h"
#include "bq/items/Bank.h"
#include "bq/items/Inventory.h"
#include "bq/net/ItemMessages.h"
#include "bq/net/ServerHost.h"
#include "bq/net/CombatMessages.h"
#include "bq/net/QuestMessages.h"
#include "bq/net/SkillMessages.h"
#include "bq/net/SocialMessages.h"
#include "bq/persist/AuditStore.h"
#include "bq/persist/CharacterStore.h"
#include "bq/persist/ModerationStore.h"
#include "bq/sim/ChunkStreamer.h"
#include "bq/sim/CombatState.h"
#include "bq/sim/EventBus.h"
#include "bq/sim/GoldLedger.h"
#include "bq/sim/PlayerSim.h"
#include "bq/sim/Replication.h"
#include "bq/sim/ServerWorld.h"
#include "bq/sim/WaterFlow.h"
#include "bq/world/Exploration.h"
#include "bq/worldgen/TownLife.h"
#include "bq/worldgen/TownStart.h"
#include "bq/worldgen/WorldGenerator.h"

#include <array>
#include <deque>
#include <entt/entt.hpp>

#include <filesystem>
#include <optional>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace bq::net
{
class MasterClient;
}
namespace bq::vfs
{
class Vfs;
}
namespace bq::script
{
class ScriptHost;
}
namespace bq::persist
{
class IoThread;
}

namespace bq::sim
{

// The colour a player's avatar gets from their name (the server sends it to everyone else).
u32 playerColorFor(std::string_view name);

// Stage 16 milestone 2: how a player is known (docs/stages/STAGE_16.md).
enum class AuthMode : u8
{
    Key,    // a name belongs to the first key file that used it (ADR-0023): LAN, Dev, tests
    Master, // a Master Server session token; the Master Server's player owns the characters
};

struct GameServerConfig
{
    net::ServerHostConfig host;
    bool allowFly = false;
    bool allowDebugSpawn = false; // honour ClientHello debug spawn positions (bots, tests)
    i32 debugSpawnRadius = 0;     // plan the land this far around spawn at the start, for load tests (0 = as they come)
    bool streamFull = false;
    bool testEdits = false;       // build a marker pillar at spawn (exercises the ChunkData path)
    // Stage 3 gameplay.
    const vfs::Vfs* vfs = nullptr;  // enables Lua gameplay scripts (assets:/scripts)
    bool scriptHotReload = false;   // Dev: reload changed scripts while running
    std::vector<ItemStack> starterKit; // given to every joining player (testing / demos)
    double timerScale = 1.0;           // scales regrow / chest refill times (tests use small values)
    bool skillGates = true;            // Stage 10: nodes and recipes need their skill level (--no-skill-gates turns it off)
    std::optional<double> perkRoll;    // tests: every perk roll (0..1) comes out this; unset = random
    bool demoGear = false;             // Dev: every joining player wears a full gear set (visual QA)
    bool spawnStations = false;        // Dev play tests: put a workbench, forge and runeforge in front of each joining player
    // Stage 6 persistence (docs/PERSISTENCE.md): game.db (accounts, characters, inventories) and
    // regions/ (world edits) live here. Empty: everything is kept in memory for the server's
    // lifetime only (tests).
    std::filesystem::path dataDir;
    // Stage 4 character files (ADR-0018) imported into the database once.
    std::filesystem::path legacyCharacterDir;
    double saveInterval = 5.0;      // seconds between character flushes
    double positionSaveInterval = 30.0; // every online character is saved at least this often
    // Stage 4 combat.
    bool combatArena = false;   // Dev: training dummies and brute spawners near world spawn
    int arenaCreatures = 0;     // load tests: this many more dummy / brute spawners in a ring around spawn
    bool devCommands = false;   // Dev: SpawnCreature / SetLevel / SetClass / SetNoAggro actions
    bool noAggro = false;       // Dev: hostile mobs ignore players (no aggro or attacks)
    int startLevel = 1;         // Dev: new characters start at this level
    // Stage 5.
    bool poiCreatures = false;  // mob_spawn markers in overworld POIs spawn creatures (on in the real server)
    bool wanderingMobs = false; // biome mobs spawn near players and roam (on in the real server; docs/AI_AND_NAVIGATION.md)
    // Stage 15 rare creatures (docs/COMBAT.md#rare-creatures), with the wandering mobs.
    double rareChance = 0.15;       // per wandering-mob spawn at a spot where a ready rare may appear
    double rareTimerScale = 1.0;    // scales rare respawn timers (tests use small values)
    double rareUniqueChance = -1.0; // >= 0: overrides every rare's unique chance (tests)
    bool worldBosses = false;          // Stage 15: world bosses rise on their schedules (on in the real server; docs/COMBAT.md#world-bosses)
    double worldBossTimerScale = 1.0;  // scales their timers and warnings (tests use small values)
    double groupLootSeconds = 60.0; // Stage 15: how long a group loot box takes votes (docs/SOCIAL.md#the-group-loot-box)
    std::string dungeonPortal;  // Dev / play tests: waiting rooms near world spawn: a dungeon id, a list ("a,b") or "all" (Stage 15)
    double portalWindow = 10.0; // seconds others have to step into the same waiting room and share the instance
    double exitWindow = 5.0;    // seconds a player stands in a dungeon exit zone to leave (stepping out cancels)
    int maxInstances = 32;
    double leaveSeconds = kLeaveFightSeconds; // Stage 17: a character that leaves in a fight stays in the world this long
    double instanceLinger = 60.0; // an empty instance is torn down after this long
    bool debugPaths = false;    // Dev: send creature nav paths to nearby clients (overlay)
    // Stage 6A.
    bool devVendors = false;    // Dev / play tests: a trader, a shrine keeper and a banker a few metres from world spawn
    bool devBroker = false;     // Dev / play tests (Stage 13): a Broker past them, so the market needs no walk to a town
    bool devStables = false;    // Dev / play tests (Stage 15): a Stablemaster past the Broker, so mounts need no walk to a town
    // Stage 12 milestone 13 load test (--community-load): players join one company as they log in,
    // up to its size, and letters go from anywhere (docs/LOAD_TESTING.md).
    bool communityLoad = false;
    // Stage 13 milestone 13 load test (--market-load): market actions with Broker 0 work from
    // anywhere, players are topped up to 5 000 gold as they log in, and the server starts with
    // marketSeed listings from "Load Sellers" (docs/LOAD_TESTING.md#market).
    bool marketLoad = false;
    int marketSeed = 0;
    // Stage 15 milestone 13 load test (--world-boss-load): the first world boss rises 25 m from
    // spawn 30 s after the start, with a tenth of its health, and 60 s after each kill; the others
    // stay down. No arena creatures
    // (docs/LOAD_TESTING.md#world-boss).
    bool worldBossLoad = false;
    // Towns (docs/TOWNS.md).
    bool townFolk = true;       // pedestrians and farm workers walk the towns players come near
    // Stage 17: new characters start in the inn of the nearest walled town (game.json start.place; the
    // server app reads it). Off, or with no town in reach: at world spawn.
    bool startInTown = false;
    double startHour = -1.0;    // the clock's hour when the server starts (< 0: game.json day.start_hour)
    // Master server / multi-character config (Milestone 2/3).
    u32 maxCharacters = 4;      // character slots per player on this server
    // Stage 16 milestone 2: logins. With Master, every hello's token is checked by `master`
    // (not owned; it outlives the server) before the player is let in.
    AuthMode auth = AuthMode::Key;
    net::MasterClient* master = nullptr;
    double loginTimeoutSeconds = 10.0;
    // Stage 16 milestone 8: bans by address cover 127.0.0.1 too (tests; every local client shares it).
    bool banLoopback = false;
    // Milestone 11 (docs/MODERATION.md#limits): 0 = no limit.
    u32 actionsPerSecond = 30;
    u32 badLogins = 5;                 // refused sign-ins from an address within loginBlockSeconds...
    double loginBlockSeconds = 300.0;  // ...that shut it out for as long
    int auditDays = 90; // milestone 9: how long the audit log is kept
};

// Materials, stations and runes for trying the crafting loop without gathering (--starter-kit).
std::vector<ItemStack> demoStarterKit();

// The simulation step's parts, timed every tick (the load test's "sim split").
enum class SimPart : u8
{
    Messages,
    World,
    Movement,
    WorldGameplay,
    Water,
    Combat,
    Abilities,
    SocialEconomy,
    Shifts,
    Progress,
    Quests,
    Scripts,
    ItemSync,
    CombatSpawning,
    CombatPlayers,
    CombatCreatures,
    CombatStatuses, // inside Combat (counted there too)
    Count
};
inline constexpr size_t kSimPartCount = static_cast<size_t>(SimPart::Count);
inline constexpr const char* kSimPartNames[kSimPartCount] = {"messages", "world", "movement", "world_gameplay", "water", "combat",
    "abilities", "social_economy", "shifts", "progress", "quests", "scripts", "item_sync", "combat:spawning", "combat:players",
    "combat:creatures", "combat:statuses"};

// One second of server metrics.
struct ServerSecond
{
    double time = 0.0;
    double duration = 0.0; // length of this window (just over 1 s)
    u32 ticks = 0;
    double tickAvgMs = 0.0, tickP99Ms = 0.0, tickMaxMs = 0.0;
    double simMs = 0.0, replicationMs = 0.0, streamMs = 0.0; // averages per tick
    u32 players = 0;
    u64 sealedSent = 0, sealedReceived = 0; // encrypted packets this second (Stage 16)
    u64 wireSent = 0, wireReceived = 0;   // bytes this second (ENet: payload + protocol headers)
    u64 datagramsSent = 0, datagramsReceived = 0;
    u64 snapshotBytes = 0, streamBytes = 0;
    u64 socialBytes = 0; // milestone 13: friend lists, company rosters, mailboxes and /who answers
    u64 goldMade = 0, goldSunk = 0; // Stage 13 milestone 11: gold made and sunk this second
    // Stage 13 milestone 13: market searches answered this second, the time they took (ms, in all
    // and the slowest), and the MarketState bytes sent.
    u32 marketSearches = 0;
    double marketSearchMs = 0.0, marketSearchMaxMs = 0.0;
    u64 marketBytes = 0;
    u32 hiddenPlayers = 0; // Stage 14 milestone 12: players hidden at the end of the second
    // Stage 15 milestone 13: world bosses up at the end of the second, their fighters (counted for
    // scaling), and rises and kills this second.
    u32 worldBossesUp = 0, worldBossFighters = 0, worldBossRises = 0, worldBossKills = 0;
    u32 columnsLoaded = 0, generating = 0;
    double avgEntitiesKnown = 0.0;
    double maxOldestUpdate = 0.0;
    double ioMaxMs = 0.0; // the I/O thread's slowest job this second (Stage 6B)
    std::vector<double> tickSamples; // every tick's duration this second (ms)
    std::array<double, kSimPartCount> simParts{}; // each part's average per tick (ms)
    double creatures = 0.0;                         // creatures thinking, average per tick
    double pathSearches = 0.0;                      // A* searches, average per tick
};

class GameServer
{
public:
    // Stage 16 milestone 8 (GameServerModeration.cpp, docs/MODERATION.md). Server is the server
    // itself: its console and command line.
    enum class Role : u8 { Player, Mod, Admin, Server };
    struct ModReply
    {
        bool ok = false;
        std::string message;
        std::vector<std::string> lines; // longer answers (inspect)
        bool logged = false;            // the log already says what it did
    };
    // A moderator's command run by the server itself, as typed without the '/'.
    ModReply runServerCommand(std::string_view line);
    // Milestone 10 (GameServerConsole.cpp): a `shutdown` has counted down; the program should stop.
    bool shutdownDue() const { return m_stopAt >= 0.0 && m_now >= m_stopAt; }
    // Milestone 9 (GameServerAudit.cpp): the audit log now, waiting for the I/O thread (tests).
    std::vector<persist::AuditRow> auditRows(persist::AuditQuery q);
    std::string auditText(const persist::AuditRow& r) const; // a row as moderators read it
    static const std::vector<std::string>& auditKinds();
    GameServer(const GameContent& content, u64 seed, JobSystem& jobs, GameServerConfig cfg);
    ~GameServer();

    bool start();
    // Pump the network (call every loop iteration, not just on ticks).
    void service(double now, u64 tick);
    // One fixed simulation step: inputs -> physics -> replication -> streaming.
    void tick(u64 tickIndex, double now);
    void shutdown();
    // Writes every online character and world edit and waits for the disk (shutdown, tests).
    void flushPersistence();
    bool persistent() const { return m_io != nullptr; }
    // Stage 12 mail (tests): every letter is this much older; then the expiry sweep runs.
    void ageMail(i64 seconds);
    // Stage 13 the market (tests): every listing by id; every listing this much older, then the
    // expiry sweep; the newest sales of a market key (marketKey), oldest first.
    const std::map<i64, persist::ListingRecord>& listings() const { return m_listings; }
    void ageMarket(i64 seconds);
    std::vector<persist::SaleRecord> recentSales(const std::string& key) const;
    // Milestone 10, the NPC market (docs/SOCIAL.md#the-npc-market). One run of the Merchant
    // Guild (the server runs one every market.npc.interval seconds; Dev `/market tick` at once).
    struct NpcMarketRun
    {
        int posted = 0, bought = 0; // lots
        u64 gold = 0;               // spent buying
    };
    NpcMarketRun runNpcMarket();
    double referencePrice(const std::string& key) const; // gold per unit (0: not in the basket)
    static constexpr const char* kNpcSeller = "#merchant_guild"; // its listings' seller account
    // Milestone 12: listings by NPCs (the Guild, bq.market.post) have a seller account starting
    // with '#', which no player's can: their takings sink and they vanish unsold.
    static bool npcSeller(const std::string& account) { return !account.empty() && account[0] == '#'; }
    // Milestone 11, gold in and out (docs/SOCIAL.md#gold-in-and-out): the server logs each hour's
    // tally; Dev `/economy` shows it.
    const GoldLedger& goldLedger() const { return m_gold; }
    void endGoldHour(); // logs the hour and starts the next (the server does it every hour)
    std::vector<std::string> economySummary() const; // the /economy lines
    // Stage 13 milestone 7, Bazaar stalls (docs/SOCIAL.md#bazaar-stalls): rented stalls by place;
    // the merchant standing at one (0 = none); a stall post outside any town, for tests; and
    // moving every stall's paid rent back (tests of lapsing).
    const std::map<std::string, persist::StallRecord>& stalls() const { return m_stalls; }
    net::NetId stallMerchant(const std::string& place) const;
    std::string debugAddStall(const std::string& town, glm::vec2 xz); // its place; its merchant comes back if it's rented
    void ageStalls(i64 seconds);
    // Stage 12 companies (tests): a player's company name ("" = none).
    std::string companyNameOf(net::NetId player) const;

    size_t playerCount() const { return m_players.size(); }
    const net::ServerHost& host() const { return m_host; }
    // The overworld (realm 0). Dungeon instances are further realms (ADR-0019).
    ServerWorld& world() { return *m_realms.at(kOverworld)->world; }
    const WorldGenerator& generator() const { return *m_generator; }
    const ChunkStreamer& streamer() const { return *m_realms.at(kOverworld)->streamer; }
    static constexpr u32 kOverworld = 0;
    // The realm an entity is in (kOverworld if unknown).
    u32 realmOfEntity(net::NetId id) const;

    // Metrics: completed seconds since the last call.
    std::vector<ServerSecond> takeSeconds();
    // Milestone 13: the answer when a player's invites and letters are spent for now.
    static constexpr const char* kSlowDown = "You're sending those too fast: wait a moment";

    // Test/debug access.
    struct PlayerInfo { u32 clientId; net::NetId id; glm::vec3 position; u32 lastInput; };
    std::vector<PlayerInfo> players() const;
    // Gameplay test access (by entity id). Null if no such player.
    const Inventory* inventoryOf(net::NetId id) const;
    Inventory* inventoryOf(net::NetId id);
    const Bank* bankOf(net::NetId id) const; // Stage 9: a player's bank (tests)
    const StatMap* statsOf(net::NetId id) const;
    const ActionBar* actionBarOf(net::NetId id) const;
    double threatOn(net::NetId creature, net::NetId attacker) const; // Stage 14: 0 if none (balance tests)
    // Combat test access (Stage 4).
    const Combatant* combatantOf(net::NetId id) const;
    Combatant* combatantOf(net::NetId id);
    net::NetId spawnCreature(const std::string& creatureId, const glm::vec3& position, float yaw = 0.0f, u32 realmId = kOverworld, int group = -1);
    // Dungeon test access (Stage 5).
    size_t realmCount() const { return m_realms.size(); }
    const DungeonLayout* layoutOf(u32 realmId) const;
    void debugTeleport(net::NetId player, const glm::vec3& pos); // within the player's realm
    void debugKill(net::NetId victim, net::NetId killer);
    bool debugSetVoxel(u32 realmId, const glm::ivec3& cell, Voxel v); // an edit, as if a player made it (water tests)
    void debugAddTriggerZone(u32 realmId, const WorldZone& zone, const std::string& stampId = {});
    void debugAddNoAggroZone(u32 realmId, const WorldZone& zone, const std::string& stampId = {});
    struct NoAggroFlags
    {
        bool noAggro = false;
        bool nonAttackable = false;
        bool immobile = false;
    };
    NoAggroFlags noAggroFlagsAt(u32 realmId, const glm::vec3& pos) const;
    size_t setNoAggroZoneEnabled(u32 realmId, const std::string& tag, bool enabled);
    std::optional<bool> isNoAggroZoneEnabled(u32 realmId, const std::string& tag) const;
    // Stage 6A test access.
    void debugGiveGold(net::NetId player, u64 amount);
    // Stage 15 tests: fill every free bag slot with `item`; the items mailed to a player (by name).
    void debugFillBag(net::NetId player, const std::string& item);
    std::vector<SlotContent> debugMailedItems(std::string_view name) const;
    // Stage 13 tests: a merchant standing on the ground at (x, z) in the overworld; 0 if the id is unknown.
    net::NetId debugSpawnVendor(const std::string& vendorId, glm::vec2 xz);
    // Milestone 13: n listings from "Load Sellers" (an NPC seller): stacks of every item and a few
    // pieces of gear, at 0.8 to 2 times their value, for 3 days. Returns how many were posted.
    size_t debugSeedMarket(int n, u32 seed = 1);
    static constexpr net::NetId kAnyBroker = 0xFFFF; // --market-load: the market window opened from anywhere
    const std::map<i64, persist::CompanyRecord>& companies() const { return m_companies; } // tests (Stage 12)
    // Stage 12 milestone 9: company hall rent falls due (unix seconds; tests pass a later time). A
    // company whose purse can't pay loses its hall. The server runs it every minute.
    void sweepHallRent(i64 now);
    // Stage 11 bounty boards: the current rotation, and moving to later ones (tests).
    u64 bountyRotation() const;
    void debugNextBountyRotation(u64 n = 1) { m_bountyShift += n; }
    bool noAggro() const { return m_noAggro; }
    void setNoAggro(bool on);
    // Stage 9 consumables: seconds left on a cooldown group (0 = ready), and a cast in progress.
    double itemCooldownLeft(net::NetId player, const std::string& group) const;
    bool usingItem(net::NetId player) const;
    u64 goldOf(net::NetId player) const;
    std::vector<net::NetId> vendors() const;
    std::vector<net::NetId> creatures() const;
    EventBus& events() { return m_events; }
    // Day and night (docs/TOWNS.md): the hour, 0..24. Setting it tells every client.
    double hourOfDay() const;
    void setHourOfDay(double hour);
    // Townsfolk (tests, Dev): who walks where.
    struct FolkInfo
    {
        net::NetId id = 0;
        std::string town;
        bool farmWorker = false;
        bool guard = false;    // Stage 11: a patrolling guard
        bool working = false;  // farm workers: in their fields (day) rather than in town (night)
        glm::vec3 position{0.0f};
        glm::vec3 heading{0.0f}; // the point it is walking to (its own position when standing)
        bool staff = false;      // Stage 11: one of a service post's two staff
        std::string routine;     // Stage 11: "wander", "tavern", "home" or "post"
        glm::vec3 home{0.0f};    // Stage 11: its home graph point
    };
    std::vector<FolkInfo> townFolk() const;
    // Stage 11 service posts (tests, Dev; docs/TOWNS.md#shifts-and-routines).
    struct PostInfo
    {
        std::string town, creature, vendor;
        glm::vec3 position{0.0f};
        net::NetId day = 0, night = 0;
        net::NetId onDuty = 0;
        net::NetId incoming = 0; // walking in for a handover
    };
    std::vector<PostInfo> servicePosts() const;
    // Stage 11 rumors (docs/DIALOGUE.md#rumors): the places (RumorPlace mask) a player at `pos` in
    // `realm` could overhear something, and who would say it ("a villager").
    u8 rumorPlacesAt(u32 realm, glm::vec3 pos, std::string* who = nullptr) const;
    // Wandering mobs (tests, docs/AI_AND_NAVIGATION.md).
    struct WandererInfo
    {
        net::NetId id = 0;
        std::string creature;
        glm::vec3 position{0.0f};
        int group = -1;
        net::NetId leader = 0; // 0: it leads (or wanders alone)
    };
    std::vector<WandererInfo> wanderers() const;
    // Stage 15 rares (tests): the one out (0: none) and seconds until it may appear (< 0 if it hasn't been rolled).
    struct RareInfo
    {
        net::NetId alive = 0;
        double readyIn = -1.0;
    };
    RareInfo rareInfo(const std::string& creature) const;
    // Stage 15 world bosses (tests): where it is or will be, who's credited, its scaled health.
    struct WorldBossInfo
    {
        net::NetId alive = 0;
        double riseIn = -1.0; // seconds (< 0: not scheduled, or up)
        glm::vec3 place{0.0f};
        size_t places = 0, credit = 0, fighters = 0;
        double maxHealth = 0.0, baseHealth = 0.0;
    };
    WorldBossInfo worldBossInfo(const std::string& creature) const;
    const StatusDef* mountOf(net::NetId player) const; // Stage 15: the riding status, or null on foot
    net::FishPhase fishingPhaseOf(net::NetId player) const; // Stage 15: None when not fishing
    // Stage 15 milestone 11 (docs/ACHIEVEMENTS.md): a player's progress on an achievement and when
    // it was done (0 = not yet), and the title they wear. {0, 0} / "" for unknown players.
    std::pair<u32, i64> achievementOf(net::NetId player, std::string_view id) const;
    std::string titleOf(net::NetId player) const;
    void debugRiseWorldBoss(const std::string& creature, double inSeconds); // schedules its rise (tests, Dev)
    // Dev (the Dev panel's spawn buttons): it rises at `at` in 2 s, its only place until a restart.
    // False when it's already up.
    bool debugRiseWorldBossAt(const std::string& creature, const glm::vec3& at);
    void debugHit(net::NetId src, net::NetId dst, double power, bool heal = false); // a plain blow or heal (tests)
    const TownLife* townLife(i32 townRegionX, i32 townRegionZ) const;
    script::ScriptHost* scripts() { return m_scripts.get(); }

private:
    struct Realm;
    // Stage 15: a player's fishing line (GameServerFishing.cpp).
    struct Fishing
    {
        net::FishPhase phase = net::FishPhase::None;
        const FishTable* table = nullptr;
        const FishCatch* catchOn = nullptr; // rolled when hooked
        glm::vec3 bobber{0.0f}, from{0.0f};
        double health = 0.0;
        double at = 0.0;       // Waiting: the bite; Bite: the hook window's end; Reeling: the timeout
        double tension = 0.0, progress = 0.0;
        bool pulling = false;
        double lastTick = 0.0;
    };
    struct Player
    {
        u32 clientId = 0;
        net::NetId id = 0;
        u32 realm = kOverworld;
        glm::vec3 returnPos{0.0f};    // overworld spot to go back to when leaving a dungeon
        double exitAt = -1.0;         // when the dungeon exit-zone countdown finishes (< 0: not in an exit zone)
        double exitNextUpdate = 0.0;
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
        std::optional<model::CharacterLook> look; // layered face/hair/accessory look (persisted & replicated)
        std::vector<std::string> pendingMessages; // ServerMessage text queued by scripts / systems
        struct Gather
        {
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
        double drownTimer = 0.0;       // time at 0 breath since the last drowning hit
        double nextWander = 0.0;       // next wandering-mob spawn attempt near this player
        std::string cls, spec;        // class ids ("" = not chosen yet)
        int level = 1;
        u32 xp = 0;
        std::vector<const AbilityDef*> known;
        // Talents (Stage 14 milestone 2): learned ranks, what they do to abilities, resets in the
        // current window (its start, unix seconds), and the Guildmaster offering resets (0: none).
        TalentRanks talents;
        std::unordered_map<const AbilityDef*, AbilityTalentMod> talentMods;
        std::vector<std::pair<const TalentDef*, int>> keystones; // milestone 11: learned talents with a script, and their ranks
        int respecs = 0;
        i64 respecSince = 0;
        net::NetId respecNpc = 0;
        std::unordered_map<const AbilityDef*, double> cooldownUntil;
        double gcdUntil = 0.0;
        bool characterSent = false;   // CharacterState goes out on the first sync and after changes
        ActiveCast cast;
        // Stage 9 consumables (GameServerConsumables.cpp): cooldown group -> ready again at, and
        // the one being used (cast time).
        struct ItemCooldown { double until = 0.0, total = 0.0; };
        std::unordered_map<std::string, ItemCooldown> itemCooldownUntil;
        struct ItemUse
        {
            bool active = false;
            std::string item;
            std::string variant; // Stage 10: an add-in variant ("" plain)
            int slot = -1;
            double end = 0.0;
            glm::vec3 from{0.0f}; // moving away interrupts
            double health = 0.0;  // losing health interrupts
        } use;
        // Stage 6A persistence.
        std::string account;          // folded name: the accounts / characters key
        u64 gold = 0;
        bool saveDirty = false;       // character row changed since the last flush
        std::map<std::string, i64> heroicDays; // Stage 15: dungeon -> the day (unix days) its Heroic rewards were taken (heroic_lockouts)
        bool inventorySaveDirty = false;
        bool inventorySaved = false;  // the saved record has inventory rows (else the starter kit stands)
        // Stage 6A social (GameServerSocial.cpp) and economy (GameServerEconomy.cpp).
        u32 party = 0;
        std::string partyInviteFrom;  // account of the newest pending invite
        std::string raidInviteFrom;   // Stage 15: account of the newest raid invite (to this party leader)
        double raidInviteAt = 0.0;
        std::string raidSent, markersSent; // what the client last got (resent when it differs)
        net::NetId worldBossShown = 0;     // Stage 15: the world boss whose frame this client has
        Fishing fishing;                   // Stage 15 milestone 10
        net::FishingState fishingSent;
        double fishingSentAt = 0.0;
        // Stage 15 milestone 11 (GameServerAchievements.cpp): progress by achievement id
        // (character_achievements), what changed since the last AchievementState, and the title worn.
        struct AchievementProgress
        {
            u32 progress = 0;
            i64 completed = 0; // unix seconds, 0 = not yet
        };
        std::map<std::string, AchievementProgress, std::less<>> achievements;
        std::vector<std::string> achievementsChanged;
        bool achievementsSent = false, titleChanged = false;
        double achievementStatsAt = 0.0;
        std::string title;
        bool readyCheckOpen = false;
        double partyInviteAt = -1.0;
        u32 partySent = ~0u;          // party version last sent
        std::string lastWhisperFrom;  // for /r
        // Stage 12: friends and ignore lists (folded account names, in the order added; docs/SOCIAL.md#friends-and-ignore).
        std::vector<std::string> friends, ignores;
        bool friendsDirty = true;     // FriendsState to send (at join, after a change, a friend logging in or out)
        double whoAt = -1e9;          // the last WhoQuery answered (one a second)
        bool mailDirty = true;        // Stage 12: MailState to send (at join, when a letter arrives or changes)
        bool companyDirty = true;     // Stage 12: CompanyState to send
        // Milestone 13: a friend or company member came or went. Their lists go out at most every
        // kPresenceInterval, so a login burst in a big company sends each roster once, not once per login.
        bool friendsStale = false, companyStale = false;
        double presenceAt = -1e9;     // when a stale list last went out
        double socialTokens = -1.0;   // milestone 13: invites and letters left to send now (< 0: a full allowance)
        double socialAt = 0.0;        // when they were last counted
        double marketSearchTokens = -1.0, marketListTokens = -1.0; // Stage 13 milestone 13: likewise, for the market
        double marketSearchAt = 0.0, marketListAt = 0.0;
        net::NetId registrar = 0;     // the registrar whose charter form is open (0: none)
        net::NetId hallClerk = 0;     // milestone 9: the Hall Clerk whose ledger is open (0: none)
        std::string hallKey;          // and the hall it is for (the clerk's post, "x,y,z")
        i64 vaultCompany = 0;         // milestone 10: the company whose vault is open (0: none)
        glm::ivec3 vaultAt{0};        // its block
        bool vaultDirty = false;      // CompanyVault to send
        i64 companyInvite = 0;        // the company of the newest pending invite
        std::string companyInviteFrom; // and who sent it (account)
        double companyInviteAt = -1.0;
        std::vector<double> chatTimes; // recent messages (rate limit)
        double mutedUntil = 0.0;       // the spam limit; a moderator's mute is activeMute()
        bool gm = false;               // Stage 16: a moderator with /gm on
        double joinedAt = 0.0;         // Stage 16: for the audit log
        // Stage 17 (docs/COMBAT.md#leaving-during-a-fight): its client has gone, and it stays to be hit until then.
        double leaveAt = -1.0;
        bool leaving() const { return leaveAt >= 0.0; }
        bool expelled = false;         // a moderator sent it away: it doesn't stay
        bool cameBack = false;         // it was picked up again before it had left...
        u32 backRealm = kOverworld;    // ...in this realm, here
        glm::vec3 backPos{0.0f};
        std::string address;
        struct Trade
        {
            u32 partner = 0;          // clientId (0 = none)
            bool incoming = false;    // they asked us (we answer with TradeRespond)
            bool open = false;
            double requestedAt = 0.0;
            u64 gold = 0;
            std::vector<int> slots;   // bag slots offered
            std::vector<u32> counts;  // of each (0 = the whole stack)
            bool accepted = false;
            bool dirty = false;       // send TradeState at the end of the tick
            std::string closedWhy;
        } trade;
        struct Duel
        {
            u32 opponent = 0;         // clientId
            net::DuelPhase phase = net::DuelPhase::None;
            double requestedAt = 0.0, startsAt = 0.0, endsAt = 0.0;
            glm::vec3 centre{0.0f};
            bool dirty = false;
        } duel;
        net::NetId vendorOpen = 0;    // the vendor whose window is open
        // Stage 13 (GameServerMarket.cpp): the Broker whose market window is open, and what it shows.
        net::NetId marketOpen = 0;
        net::NetId bazaarOpen = 0; // Stage 13 milestone 7: the Steward or stall merchant whose window is open
        u64 stallShowHash = 0;     // milestone 8: the last StallShow sent (0 = none yet)
        net::NetId consignOpen = 0; // milestone 9: the Consigner whose window is open
        u16 consignPage = 0;
        u8 marketView = 0; // net::MarketState::view
        std::string marketQuery;
        u16 marketPage = 0;
        struct MarketFilter // milestone 6: the search's filters (net::ActionKind::MarketSearch)
        {
            std::string category, kind;
            int slot = -1, tierMin = 0, tierMax = 0;
            u64 priceMin = 0, priceMax = 0;
            u8 sort = 0;
        } marketFilter;
        SlotContent marketPrices; // what MarketPrices last asked about (monostate = nothing)
        Bank bank;                    // Stage 9 (GameServerBank.cpp): saved with the inventory rows
        net::NetId bankOpen = 0;      // the banker whose bank window is open
        net::NetId caravanOpen = 0;   // Stage 10: the Caravan Master whose travel window is open
        struct OpenLoot
        {
            net::LootSource source = net::LootSource::None;
            net::NetId entity = 0;
            glm::ivec3 cell{0};
            bool empty() const { return source == net::LootSource::None; }
        } openLoot;
        double lootPoseUntil = 0.0; // crouched over a corpse at least until then (taking it all at once shows too)
        struct SkillProgress
        {
            SkillSet set;             // Stage 10 (GameServerSkills.cpp): saved in character_skills
            bool sent = false;        // the full SkillState went out
            std::vector<std::string> changed; // skills to send
        } skills;
        struct RecipeBook
        {
            std::set<std::string> learned;  // Stage 10: recipes learned from scrolls (character_recipes)
            bool sent = false;              // the full RecipeState went out
            std::vector<std::string> added; // to send
        } recipes;
        struct Reputation
        {
            std::map<std::string, i32> standing; // Stage 11: faction -> standing (0 is left out); character_reputation
            bool sent = false;                   // the full RepState went out
            std::vector<std::string> changed;    // factions to send
        } reputation;
        struct BindPoint
        {
            bool set = false;         // false: respawn at the world spawn
            glm::vec3 pos{0.0f};
            std::string name;         // the town (or the npc, outside towns)
        } bind;                       // Stage 10 (GameServerCharacter.cpp): saved with the character
        double priestReadyAt = 0.0;   // Stage 11: when a priest may heal this player again (not saved)
        struct MapProgress
        {
            Exploration explored;     // fog-of-war cells and visited towns, saved with the character
            double revealAt = 0.0;
            bool sent = false;        // the full map went to the client
            bool bindDirty = false;   // the bind point changed since the last MapState
            std::vector<MapCell> newCells;
            std::vector<TownKey> newTowns;
        } map;                        // Stage 10 (GameServerMap.cpp)
        struct Buyback { SlotContent item; u32 price = 0; u64 resale = 0; }; // resale: the pawn shop's resale entry for it (Stage 13)
        std::vector<Buyback> buyback; // newest last, at most kMaxBuyback
        bool goldDirty = false;
        // Quests (GameServerQuests.cpp; docs/QUESTS.md).
        struct Quests
        {
            QuestLog log;
            bool dirty = true;         // send QuestLogState at the end of the tick
            double bagWarnAt = 0.0;    // next "make room" message for a quest that completes by itself
            double visitAt = 0.0;      // next check of where the player is, for visit objectives
            double clockAt = 0.0;      // Stage 11: next tick of timed quests' clocks (each second)
            // The dialog the client was last sent: accepting and handing in only work from it.
            struct Offer
            {
                QuestSourceKind source = QuestSourceKind::Npc;
                net::NetId entity = 0;
                glm::ivec3 cell{0};
                int slot = -1;
                std::string id;        // the npc's / block's / item's / creature's id
                std::string org;       // Stage 11: the npc's organization (its quests too)
                double at = 0.0;
                bool open = false;
            } offer;
        } quests;
        // Stage 11: the npc dialogue the player is in (GameServerDialogue.cpp; docs/DIALOGUE.md).
        struct Dialogue
        {
            bool open = false;
            net::NetId npc = 0;
            std::string dialogue, node; // ids
        } dialogue;
        double rumorCheckAt = 0.0; // Stage 11: next look for something to overhear
        double rumorReadyAt = 0.0; // and the earliest the next rumor may be heard
    };

    void onJoin(const net::ConnectedClient& c, net::ServerWelcome& w);
    void onJoined(const net::ConnectedClient& c);
    void onLeft(const net::ConnectedClient& c);
    // Stage 17: leaving during a fight. The character stays (startLeaving) until tickLeaving takes it
    // out of the world (finishLeaving), or its player comes back and onJoin picks it up.
    bool isPlaying(const std::string& account) const; // in the world, with a client
    void startLeaving(Player& p);
    void finishLeaving(u32 clientId);
    void tickLeaving(double now);
    void saveLeaving(Player& p);                      // its newest state, kept and written now
    void expel(Player& p, net::DisconnectReason reason, const std::string& text); // kicks and bans
    void endTradeAndDuel(Player& p);
    bool m_closing = false;                           // shutting down: nobody stays
    void handleMessages(double now);
    glm::vec3 spawnPoint(const net::ConnectedClient& c);
    void findStart(); // once, before anyone joins
    void placeNew(Player& p, const net::ConnectedClient& c); // before its save is loaded, which moves it to its own place
    void applyTestEdits();
    // Stage 3 gameplay (GameServerItems.cpp).
    void initGameplay();
    void bindScriptApi();
    void initPlayerItems(Player& p);
    // Characters (GameServerCharacter.cpp; docs/CLASSES_AND_ABILITIES.md).
    void loadCharacter(Player& p);
    // Marks the character for the next flush (and, with `now`, flushes right away: level ups,
    // trades, boss rewards).
    void saveCharacter(Player& p, bool now = false);
    persist::CharacterRecord recordOf(const Player& p) const;
    void flushCharacters(bool all);            // dirty players (all: every online player) -> I/O thread
    std::optional<net::ServerHost::Refusal> validateHello(const net::ConnectedClient& c);
    // Stage 16 milestone 2 (GameServerLogin.cpp): Master Server logins.
    bool holdForLogin(const net::ConnectedClient& c);
    void pumpLogins(u64 tick);
    std::optional<net::ServerHost::Refusal> validateMasterLogin(const net::ConnectedClient& c, const std::string& key);
    struct PendingLogin
    {
        u64 request = 0; // MasterClient request id; 0 = refused before asking (no token, no service)
        double since = 0.0;
        bool blocked = false; // milestone 11: its address failed too often
    };
    struct LoginIdentity
    {
        std::string playerId, displayName;
    };
    std::unordered_map<u32, PendingLogin> m_pendingLogins; // by client id
    std::unordered_map<u32, LoginIdentity> m_logins;       // checked logins, by client id
    // Stage 16 milestone 3: the character lobby (signed in, choosing a character).
    std::unordered_map<u32, double> m_lobby; // client id -> when it entered
    u64 m_serviceTick = 0;
    void sendCharacterList(u32 clientId);
    void handleLobbyMessage(u32 clientId, net::MessageType type, std::span<const u8> data);
    std::optional<std::string> deleteBlocker(const std::string& key) const;
    std::pair<std::string, int> classAndLevelOf(const std::string& key) const;
    std::vector<u8> lobbyAppearance(const std::string& key) const;
    // Milestone 4: the class and look chosen on the create screen, given on the first entry.
    // Kept in the meta table ("start_choices") so a restart in between keeps them.
    struct StartChoice
    {
        std::string cls;
        std::optional<model::CharacterLook> look;
    };
    std::unordered_map<std::string, StartChoice> m_startChoices; // by character key
    void saveStartChoices();
    void applyStartChoice(Player& p);
    void giveClass(Player& p, const ClassDef& c);
    void openDatabase();
    // Stage 16 milestone 8 (GameServerModeration.cpp; docs/MODERATION.md). Roles, mutes and bans
    // belong to a holder: the Master Server player, or "c:" + the character in key mode.
    std::unordered_map<std::string, Role> m_roles; // players aren't in it
    std::unordered_map<std::string, persist::PunishmentRecord> m_mutes, m_bans;
    std::unordered_map<std::string, std::string> m_lastAddress; // by holder
    struct ModActor
    {
        std::string name;
        Role role = Role::Player;
        Player* player = nullptr; // null: the server itself
    };
    void loadModeration();
    std::string holderOf(const std::string& account) const;
    Role roleOf(const std::string& holder) const;
    const persist::PunishmentRecord* activeMute(const std::string& account) const;
    std::string mutedText(const Player& p) const; // "" = not muted by a moderator
    void rememberAddress(const std::string& holder, const std::string& address);
    std::optional<net::ServerHost::Refusal> banRefusal(const std::string& holder, const std::string& address) const;
    void moveModeration(const std::string& account, const std::string& playerId);
    std::optional<std::pair<std::string, std::string>> namedCharacter(std::string_view text) const;
    void handleModCommand(Player& p, const net::ModCommand& m);
    ModReply runModCommand(const ModActor& by, std::string_view line);
    static bool longBan(const persist::PunishmentRecord& ban); // more than a mod may give or lift
    void moveTo(Player& who, const Player& where);
    std::vector<std::string> inspectLines(const std::string& account);
    std::pair<size_t, size_t> loadScripts(); // (loaded, failed)
    // Milestone 11 (GameServerLimits.cpp).
    struct ActionBudget
    {
        double tokens = -1.0, at = 0.0; // < 0: full
        double loggedAt = -1.0;
        u32 dropped = 0; // since loggedAt
    };
    std::unordered_map<u32, ActionBudget> m_actionBudgets; // by client id
    net::RateWindow m_badLogins;
    std::unordered_map<std::string, double> m_loginBlocks; // address -> until
    NameRules m_names; // the content's, and this server's own list
    bool actionAllowance(u32 clientId, net::MessageType type, std::span<const u8> data); // false: dropped and answered
    bool loginBlocked(const std::string& address);
    void loginFailed(const std::string& address);
    void loadNameRules();
    std::optional<std::string> newNameProblem(const std::string& name) const; // a name nobody has yet
    // Milestone 10 (GameServerConsole.cpp): the server's console, and shutdowns.
    double m_stopAt = -1.0;  // m_now to stop at; < 0: none planned
    double m_stopTold = 0.0; // the seconds left the players last heard
    void announceAll(const std::string& text); // a banner and a chat line for everyone in the world
    static std::vector<std::string> consoleHelp();
    std::vector<std::string> playerLines() const;
    ModReply saveNow();
    ModReply planShutdown(std::string_view arg);
    void tickShutdown();
    void tellShutdown(Player& p); // on joining, if one is planned
    // Milestone 9 (GameServerAudit.cpp; docs/MODERATION.md#the-audit-log).
    struct AuditAnswer
    {
        u32 clientId = 0; // 0: the server's own log
        std::string title;
        std::vector<persist::AuditRow> rows;
    };
    struct AuditAnswers // shared with the I/O thread's jobs
    {
        std::mutex mutex;
        std::vector<AuditAnswer> ready;
    };
    std::vector<persist::AuditRow> m_auditOps; // written with the next flush
    std::shared_ptr<AuditAnswers> m_auditAnswers = std::make_shared<AuditAnswers>();
    double m_auditPruneAt = 0.0;
    void audit(std::string_view kind, std::string actor, std::string target, std::string detail); // detail: auditDetail(...)
    void auditLogout(const Player& p);
    void askAudit(u32 clientId, std::string title, persist::AuditQuery q);
    void tickAudit();
    void pruneAudit();
    // Stage 6A social (GameServerSocial.cpp; docs/SOCIAL.md).
    struct Party
    {
        u32 id = 0;
        std::vector<std::string> members;               // accounts, in join order
        std::unordered_map<std::string, std::string> names; // account -> display name
        std::unordered_map<std::string, double> offlineSince;
        std::string leader;
        u32 raid = 0;                                  // Stage 15: the raid it's in (0 = none)
        net::LootMode lootMode = net::LootMode::Group; // Stage 15 (docs/SOCIAL.md#loot-modes); not saved: a restart restores Group
        std::string looter;                            // account of the designated looter ("" or gone = the leader)
        u32 version = 1;
        bool restored = false; // loaded after a restart: kept with nobody online until kRestoredPartyKeep
    };
    void handleChat(Player& p, const net::ChatSend& m);
    void sendChat(Player& to, net::ChatChannel ch, const std::string& from, const std::string& text, net::NetId fromEntity = 0, const std::string& whisperTo = {});
    void systemChat(Player& to, const std::string& text) { sendChat(to, net::ChatChannel::System, {}, text); }
    net::ActionResult runSocialAction(Player& p, const net::PlayerAction& a);
    Player* playerByName(std::string_view name);
    // Milestone 13: invites and letters draw on an allowance that refills; false when it's spent.
    bool socialAllowance(Player& p);
    void placeDevVendors(); // --dev-vendors, once
    void loadTestJoin(Player& p); // --community-load: into the load test's company, if there's room
    // Stage 12: does `who` ignore this account? (docs/SOCIAL.md#friends-and-ignore)
    static bool ignoring(const Player& who, std::string_view account);
    std::string displayNameOf(std::string_view account) const; // an account's name as first typed
    net::ActionResult runFriendAction(Player& p, const net::PlayerAction& a);
    void sendFriendsState(Player& p);
    net::ActionResult runWhoQuery(Player& p, const net::PlayerAction& a);
    std::string whereIs(const Player& p) const; // a dungeon's name, the town they're in, or the biome
    // Stage 12 mail (GameServerMail.cpp; docs/SOCIAL.md#mail).
    void handleMailSend(Player& p, const net::MailSend& m);
    net::ActionResult runMailSend(Player& p, const net::MailSend& m);
    net::ActionResult runMailAction(Player& p, const net::PlayerAction& a);
    void sendMailState(Player& p);
    void putMail(persist::MailRecord m); // stores it, queues the write, marks the mailbox
    void eraseMail(i64 id);
    void returnMail(persist::MailRecord& m, i64 now); // back to its sender, unread
    size_t inboxSize(std::string_view account) const;
    bool ignoresAccount(const std::string& account, const std::string& other); // online or not
    void sweepMail(); // unclaimed letters go back after 30 days; returned ones are deleted
    // Stage 13 the market (GameServerMarket.cpp; docs/SOCIAL.md#the-market).
    net::ActionResult runMarketAction(Player& p, const net::PlayerAction& a);
    void sendMarketState(Player& p);
    void closeMarket(Player& p); // its window, if open
    void sweepMarket();          // listings past their time go back to their sellers by mail
    void tickMarket(double now); // the sweep, and windows left behind
    // Milestone 13: searches and listings each draw on an allowance (game.json market.search_*,
    // list_*); false when it's spent. Spend one with takeMarketAllowance once the action is done.
    bool marketAllowance(Player& p, bool listing);
    void takeMarketAllowance(Player& p, bool listing);
    // Milestone 13: what a search needs of a listing, worked out once when it's listed (its item
    // never changes): its name in lower case, trade kinds, tier, gear slot, units and market key.
    struct MarketEntry
    {
        std::string name, key;
        std::vector<std::string> kinds;
        i32 tier = 0;
        int slot = 0; // EquipSlot, 0 = not gear
        u32 units = 1;
    };
    // Every listing is added and removed through these, which keep the search rows (one flat
    // array, the fields a search reads side by side) and each seller's Broker listing count.
    void putListing(persist::ListingRecord l);
    void dropListing(i64 id);
    const MarketEntry& marketEntry(const persist::ListingRecord& l) const; // a listing's (it must be listed)
    int brokerListings(const std::string& account) const;
    // A system letter from "The Broker" or `from` (gold split over letters at the mail's limit).
    void marketLetter(const std::string& to, const std::string& subject, const std::string& body, u64 gold, std::vector<SlotContent> items,
        const std::string& from = {});
    // Milestone 7, Bazaar stalls. A town's Bazaar: its name and its stalls' places and posts, in
    // the town's order (a stall's number is its place in it, from 1).
    struct TownBazaar
    {
        std::string town;
        std::vector<std::pair<std::string, glm::vec3>> stalls;
    };
    TownBazaar bazaarAt(const glm::vec3& pos) const;
    net::ActionResult runBazaarAction(Player& p, const net::PlayerAction& a);
    void sendBazaarState(Player& p);
    void closeBazaar(Player& p);
    void spawnStallMerchant(const std::string& place, const glm::vec3& at);
    void despawnStallMerchant(const std::string& place);
    // The stall's goods go back to its renter by mail, and the stall is free.
    void closeStall(const std::string& place, const std::string& why);
    void sweepStalls(); // rent run out
    // Milestone 8: every second, each player in the overworld is sent the rented stalls near them
    // (StallShow) when that differs from what they were last sent.
    void sendStallShows();
    // Milestone 9, consignment: goods left with a town's Consigner are market listings on channel
    // 2 with the place "consign@<town>"; they last consign_days and sell there for consign_cut.
    net::ActionResult runConsignAction(Player& p, const net::PlayerAction& a);
    void sendConsignState(Player& p);
    void closeConsign(Player& p);
    // Stage 12 companies (GameServerCompany.cpp; docs/SOCIAL.md#companies).
    net::ActionResult runCompanyAction(Player& p, const net::PlayerAction& a);
    persist::CompanyRecord* companyOf(std::string_view account);
    void saveCompany(const persist::CompanyRecord& c); // queues the write; every member's state is resent
    void removeFromCompany(persist::CompanyRecord& c, const std::string& account, const std::string& why); // leave or kick: succession, disbanding
    // heir: the last leader's account, who gets the purse and the vault by mail (milestone 14).
    void disbandCompany(i64 id, const std::string& why, const std::string& by = {}, const std::string& heir = {});
    void sendCompanyState(Player& p);
    std::string openCharter(Player& p, net::NetId registrar); // the dialogue's "charter" answer ("" = the form opens, else why not)
    bool registrarNear(const Player& p) const;                 // the registrar of the open charter form is still in reach
    // Milestone 9: company halls (docs/SOCIAL.md#company-halls).
    std::string openHall(Player& p, net::NetId clerk); // the dialogue's "hall" answer ("" = the ledger opens, else why not)
    bool hallClerkNear(const Player& p) const;
    std::string hallKeyOf(net::NetId npc) const;         // a clerk's hall: its post ("x,y,z"), where both shifts stand
    std::string hallName(const std::string& key) const;  // "Company hall, <town>"
    // Milestone 10: the company vault (GameServerVault.cpp; docs/SOCIAL.md#the-company-vault).
    net::ActionResult runVaultAction(Player& p, const net::PlayerAction& a);
    void sendCompanyVault(Player& p);
    void closeVault(Player& p);
    void tickVaults();                                                 // walking away closes it
    void logCompany(persist::CompanyRecord& c, std::string text);     // a line in its log (the newest kCompanyLogKept)
    // Stage 12 milestone 12: OnCompanyChanged (`change`: chartered, joined, left, removed, disbanded,
    // promoted, demoted, leader, motd, hall_leased, hall_released, hall_lapsed).
    void companyChanged(const persist::CompanyRecord& c, const char* change, const std::string& member, const std::string& by = {});
    void mailArrived(const persist::MailRecord& m); // OnMailReceived for a letter just put in a mailbox
    void vaultChanged(const persist::CompanyRecord& c);               // everyone with it open sees it
    Party* partyOf(const Player& p);
    void leaveParty(Player& p, const char* why);
    void tickSocial(double now);
    void sendPartyStates();
    net::PartyState partyStateOf(const Party& party);
    // Stage 15 raids, ready checks and target markers (GameServerRaid.cpp; docs/SOCIAL.md#raids).
    struct Raid
    {
        u32 id = 0;
        std::vector<u32> parties; // the forming party first
        std::string leader;       // account
        std::set<std::string> assistants;
        // Stage 16: loaded after a restart, its leader is waited for until then (< 0: from the first member back).
        double leaderUntil = 0.0;
    };
    struct ReadyCheck
    {
        u32 party = 0, raid = 0; // whose: a raid's (raid != 0) or a party's
        std::string from;        // display name
        double endsAt = 0.0;
        double doneAt = -1.0;    // when it ended (< 0: still running)
        std::vector<std::pair<std::string, net::ReadyAnswer>> answers; // accounts, in group order
    };
    Raid* raidOf(const Player& p);
    std::vector<Player*> raidMembers(const Raid& r);
    std::string raidLeader(Raid& r); // fixes it up if the leader has gone
    bool raidOfficer(const Player& p, Raid& r); // the raid leader or an assistant
    void removePartyFromRaid(u32 partyId);
    net::ActionResult runRaidAction(Player& p, const net::PlayerAction& a);
    void tickRaids(double now);
    u64 groupKey(const Player& p) const; // the raid's (1 << 32 | id) if in one, else the party's; 0 = none
    std::unordered_map<u32, Raid> m_raids;
    u32 m_nextRaid = 1;
    bool m_raidsDirty = false;
    double m_raidSendAt = 0.0;
    std::unordered_map<u64, ReadyCheck> m_readyChecks; // by groupKey
    // Markers by owner: (1 << 32 | raid) for a raid's, a party id for a party's. Index = TargetMarker.
    std::unordered_map<u64, std::array<net::NetId, net::kTargetMarkerCount + 1>> m_markers;
    void onSocialJoin(Player& p);
    void onSocialLeave(Player& p);
    std::vector<Player*> partyMembersNear(const Player& p, float radius);
    // Duels.
    bool dueling(net::NetId a, net::NetId b) const;
    void endDuel(Player& p, const std::string& winner, const std::string& why);
    // Stage 6A economy (GameServerEconomy.cpp).
    net::ActionResult runEconomyAction(Player& p, const net::PlayerAction& a);
    // `source` / `sink` (milestone 11): where the gold came from or went, for the gold ledger;
    // "" for gold moving between players, which isn't counted.
    void giveGold(Player& p, u64 amount, std::string_view source = {});
    bool takeGold(Player& p, u64 amount, std::string_view sink = {});
    void closeTrade(Player& p, const std::string& why);
    void sendTradeState(Player& p);
    void sendVendorStock(Player& p, net::NetId vendor);
    void wearOnDeath(Player& p); // Stage 9 durability (GameServerEconomy.cpp)
    // Stage 9 bank (GameServerBank.cpp).
    net::ActionResult runBankAction(Player& p, const net::PlayerAction& a);
    void sendBankState(Player& p);
    void closeBank(Player& p);
    void tickBank();
    void tickExploration(double now);  // Stage 10 (GameServerMap.cpp): reveal cells, visit towns, send MapState
    void sendFullMap(Player& p);
    void tickEconomy(double now);
    net::NetId spawnVendor(Realm& r, const std::string& vendorId, const glm::vec3& at, float yaw);
    // Quests (GameServerQuests.cpp; docs/QUESTS.md).
    net::ActionResult runQuestAction(Player& p, const net::PlayerAction& a);
    // UseBlock on a block quests care about: the dialog / use objective. Nullopt: not a quest block.
    std::optional<net::ActionResult> useQuestBlock(Player& p, const net::PlayerAction& a);
    // Progress for the player, and for party members within kQuestPartyRange whose objective is
    // shared (`party`). Kills share their own way (questKill). True if the player's own moved.
    bool questProgress(Player& p, ObjectiveKind kind, const std::string& target, u32 n);
    bool questProgressOne(Player& p, ObjectiveKind kind, const std::string& target, u32 n, bool viaParty);
    // The player stands in a place (`target` stamp or town type, `place` its placement key): counts
    // for them and for party members nearby whose visit objective is shared.
    void questVisit(Player& p, const std::string& target, u64 place);
    // `fought`: the killer and whoever fought it; `party`: members near them who didn't.
    void questKill(const std::vector<Player*>& fought, const std::vector<Player*>& party, Player* killer, const CreatureDef& def);
    // Sends the dialog for the open offer (or closes it). False when it has nothing to show.
    bool sendQuestOffer(Player& p, const std::string& speaker, bool shop, bool bind = false, bool caravan = false, bool heals = false, bool artificer = false);
    bool questOfferInRange(const Player& p) const;
    bool matchesTurnIn(const Player& p, const QuestDef& q, const ActiveQuest& active) const;
    // Hands the quest in: takes collect items (unless a script completes it), gives the rewards.
    // "" or why it can't (bag full).
    // `choice`: the choose_one reward picked (Stage 11; ignored when there is none).
    std::string completeQuest(Player& p, const QuestDef& q, bool takeItems = true, size_t choice = 0);
    // Visit objectives: the places (stamps, town types) the player stands in now.
    void questVisits(Player& p);
    // Accepts a quest for the player (dialog or script) and tells scripts.
    void acceptQuest(Player& p, const QuestDef& q);
    net::ActionResult runBind(Player& p, const net::PlayerAction& a); // Stage 10: bind at an innkeeper or priest
    net::ActionResult runPriestHeal(Player& p, const net::PlayerAction& a); // Stage 11: a priest heals and cures
    net::ActionResult runCommission(Player& p, const net::PlayerAction& a); // Stage 11: an Artificer's rolled gear for a voucher
    std::string townNameAt(const glm::vec3& pos) const;               // "" outside every town square
    // Caravans (GameServerTravel.cpp; docs/WORLD_MAP_AND_TRAVEL.md#caravans).
    net::ActionResult runCaravanAction(Player& p, const net::PlayerAction& a);
    void sendCaravanState(Player& p);
    void closeCaravan(Player& p);
    void activateCaravans(const glm::vec3& near); // a Caravan Master at each town's arrival point
    void tickCaravans();                          // walking away closes the window
    u32 caravanFee(float metres) const;
    // Skills (GameServerSkills.cpp; docs/SKILLS.md).
    // XP after the falloff above `minLevel` (docs/SKILLS.md).
    void awardSkill(Player& p, const std::string& skill, u32 xp, int minLevel = 1);
    // "" when the player's skill reaches minLevel, else "Needs Mining 10".
    std::string skillGate(const Player& p, const std::string& skill, int minLevel) const;
    // Known recipes (docs/SKILLS.md#known-recipes): basic ones, or learned from a scroll.
    bool knowsRecipe(const Player& p, const RecipeDef& r) const { return r.basic || p.recipes.learned.contains(r.id); }
    bool learnRecipe(Player& p, const std::string& recipe); // false: unknown, basic or already known
    std::optional<net::ActionResult> useRecipeScroll(Player& p, const net::PlayerAction& a); // nullopt: not a scroll
    // Levels over the requirement (perks; 0 when at or below it, or no such skill).
    int skillAbove(const Player& p, const std::string& skill, int minLevel) const;
    bool rollPerk(double chance);
    void tickSkills();
    // Reputation (GameServerReputation.cpp; Stage 11, docs/FACTIONS.md#reputation).
    i32 standing(const Player& p, std::string_view faction) const;
    // Clamped; says so on a new tier (and, with `say`, on any change).
    void changeStanding(Player& p, const std::string& faction, i32 delta, bool say);
    void reputationForKill(const std::vector<Player*>& sharers, const CreatureDef& def);
    // What reputation unlocks (milestone 3). "" when the npc serves this player, else why not.
    std::string serviceRefusal(const Player& p, net::NetId npc) const;
    // Stage 11 dialogue trees (GameServerDialogue.cpp; docs/DIALOGUE.md).
    DialogueContext dialogueContext(const Player& p) const;
    bool openDialogue(Player& p, net::NetId npc, const CreatureDef& def); // false: no dialogue (or no start holds)
    void sendDialogue(Player& p);
    void closeDialogue(Player& p); // tells the client
    bool dialogueInRange(const Player& p) const;
    net::ActionResult runDialogueChoose(Player& p, const net::PlayerAction& a);
    void tickRumors(Player& p, double now); // overhearing (docs/DIALOGUE.md#rumors)
    // Talking to an npc without its dialogue: its quests and services (GameServerQuests.cpp).
    net::ActionResult talkServices(Player& p, const net::PlayerAction& a, net::NetId npc);
    double discountFor(const Player& p, const std::string& faction) const; // 0 .. 0.5
    // "" when the player's standing with `faction` reaches `tier`, else "Requires Honored with Townsfolk".
    std::string standingBlocker(const Player& p, const std::string& faction, const std::string& tier) const;
    // A vendor entry's price for this player, after the faction discount.
    u32 vendorPrice(const Player& p, const VendorDef& vendor, const VendorEntry& e) const;
    void tickReputation();
    void bindQuestApi(); // bq.quests.* (docs/QUESTS.md#scripting)
    void bindAchievementApi(); // bq.achievement.* (Stage 15; docs/ACHIEVEMENTS.md#scripting)
    // Stage 11 bounty boards (GameServerBounties.cpp): the contracts the board `block` at `cell`
    // posts this rotation, and why a player can't take a contract now ("" = they can).
    std::vector<const QuestDef*> postedContracts(const std::string& block, const glm::ivec3& cell) const;
    std::string contractBlocker(const Player& p, const QuestDef& q) const;
    u64 m_bountyShift = 0;
    bool m_noAggro = false;
    // A quest already out of the log failed: the message, OnQuestFailed, saved (Stage 11).
    void questFailed(Player& p, const std::string& id, const std::string& why);
    // Stage 11 (docs/QUESTS.md#escort-and-defend): bq.moveTo, bq.attack, bq.despawn, bq.groundY,
    // bq.places, in GameServerQuestEvents.cpp.
    void bindQuestEventApi();
    void bindCommunityApi(); // Stage 12 milestone 12: bq.mail.send, bq.company.* (GameServerCommunityApi.cpp)
    void bindMarketApi();    // Stage 13 milestone 12: bq.market.* (GameServerMarketApi.cpp)
    // Milestone 12: OnMarketSale and OnListingExpired. `buyer` null: an NPC bought it.
    void marketSaleEvent(const persist::ListingRecord& l, u64 cut, const Player* buyer, const std::string& buyerName);
    void listingExpiredEvent(const persist::ListingRecord& l);
    // Creatures leaving at the end of the tick: bq.despawn, and overworld script spawns whose
    // summoner is gone (out of combat).
    void despawnScripted(std::vector<net::NetId>& out);
    std::vector<net::NetId> m_scriptDespawns;
    void tickQuests(double now);
    // Consumables (GameServerConsumables.cpp; Stage 9). Nullopt: the slot holds no consumable.
    std::optional<net::ActionResult> useConsumable(Player& p, const net::PlayerAction& a);
    std::string consumeBlocker(Player& p, const StackItemDef& d) const; // "" = it can be used now
    std::string finishConsumable(Player& p);                            // takes one, applies it; "" or why not
    void tickConsumables(double now);
    void flushWorld();
    void loadWorld();                          // region files, timers and props from the last run                         // dirty region columns, timers and props -> I/O thread
    void recomputeKnown(Player& p);
    void dropUnknownBarAbilities(Player& p); // Stage 14: bar abilities the character no longer has
    std::string tier2Of(const Player& p) const; // the chosen tier 2 class ("" none)
    bool respecNear(const Player& p) const;     // the Guildmaster offering resets is still close
    int respecsInWindow(const Player& p) const;
    AbilityTalentMod talentModOf(net::NetId caster, const AbilityDef& a) const; // 1s for creatures
    StatMap baseStatsFor(const Player& p) const; // game.json base + class / specialization at level
    void grantXp(Player& p, u32 xp);
    void setLevel(Player& p, int level);
    void sendCharacterState(Player& p);
    net::ActionResult runCharacterAction(Player& p, const net::PlayerAction& a);
    // Abilities (GameServerAbilities.cpp; docs/COMBAT.md).
    void handleCast(Player& p, const net::CastRequest& req);
    std::string castBlocker(Player& p, const AbilityDef& a) const; // why it can't be cast now ("" = it can)
    // Who is using an ability: a player (aiming with the camera, cooldowns sent to the client) or a
    // creature (aiming where its brain points). Both go through the same pipeline (Stage 5).
    struct Caster
    {
        net::NetId id = 0;
        Combatant* me = nullptr;
        Player* player = nullptr;
        Creature* creature = nullptr;
        glm::vec3 eye{0.0f};
        float yaw = 0.0f;
        ActiveCast& cast() const { return player ? player->cast : creature->cast; }
        std::unordered_map<const AbilityDef*, double>& cooldowns() const { return player ? player->cooldownUntil : creature->cooldownUntil; }
        double& gcd() const { return player ? player->gcdUntil : creature->gcdUntil; }
    };
    Caster casterFor(Player& p);
    Caster casterFor(Combatant& c, Creature& cr) const;
    void beginAbility(Caster& c, const AbilityDef& a, const net::CastRequest& req);
    void executeAbility(Caster& c, const AbilityDef& a, const net::CastRequest& req, bool channelTick);
    void interruptCast(Caster& c, const std::string& why);
    void tickCast(Caster& c, double now);
    void sendCastEvent(net::NetId caster, const net::CastEvent& ev);
    // A creature uses an ability on `target` (or toward `aimAt`). False if it can't right now.
    bool creatureCast(Combatant& c, Creature& cr, const AbilityDef& a, net::NetId target, const glm::vec3& aimAt);
    std::string creatureCastBlocker(const Combatant& c, const Creature& cr, const AbilityDef& a) const;
    void tickAbilities(double now);
    void tickRealmEffects(Realm& realm, double now, double dt); // projectiles and pending ground AoEs
    void bindCombatApi();
    // Where the aim ray meets the world (or a combatant) within `range` of the caster's head.
    glm::vec3 aimPoint(const Caster& c, const net::CastRequest& req, float range, net::NetId* hitEntity) const;
    // The soft-lock target, if the hint is a valid one for this ability (rewound to the view tick).
    net::NetId softLock(const Caster& c, const AbilityDef& a, const net::CastRequest& req) const;
    bool lineOfSight(const Realm& r, const glm::vec3& a, const glm::vec3& b) const;
    void hitWith(net::NetId caster, const AbilityDef& a, net::NetId target);
    void handleAction(Player& p, const net::PlayerAction& a);
    net::ActionResult runAction(Player& p, const net::PlayerAction& a);
    net::ActionResult runWorldAction(Player& p, const net::PlayerAction& a); // gather, chests, props (GameServerWorld.cpp)
    void syncPlayerItems(Player& p);
    bool nearStation(const Player& p, const std::string& block, i32 reach = 0) const; // reach 0: a crafting station's
    Player* playerByEntity(net::NetId id);
    // World interaction (GameServerWorld.cpp).
    bool editVoxel(Realm& r, const glm::ivec3& cell, Voxel v); // setVoxel + BlockUpdate to clients with the column
    // Natural partial-height / ramp terrain a prop may stand in (on the full block beneath it).
    bool sinkableTerrain(const Realm& r, const glm::ivec3& cell) const;
    void placeStarterStations(Player& p);
    bool inReach(const Player& p, const glm::ivec3& cell) const;
    // Anyone (player or creature) standing in `cell`: a gate doesn't close on them.
    bool cellOccupied(u32 realm, const glm::ivec3& cell) const;
    void tickWorldGameplay(double now);
    void tickWater(u64 tickIndex); // WaterFlow, 4 times a second (docs/WATER.md)
    void finishGather(Player& p);
    void cancelGather(Player& p, const std::string& why);
    u32 rollCount(u32 min, u32 max);
    void message(Player& p, std::string text);
    std::string rollLootInto(Player& p, const LootTable& table);
    LootPool rollLootPool(const LootTable& table);
    net::ActionResult runLootAction(Player& p, const net::PlayerAction& a);
    void sendLootState(Player& p);
    void refreshLootWatchers(u32 realmId, net::LootSource source, net::NetId entity, const glm::ivec3& cell);
    void finishLootBlock(Realm& realm, const glm::ivec3& cell);
    bool takeLootFromPool(Player& p, LootPool& pool, u32 itemId, std::string& gotOut, std::string& errOut);
    void takeAllFromPool(Player& p, LootPool& pool, std::string& gotOut, bool& anyFull);
    std::string canLootCorpse(const Player& p, const Combatant& c, const Creature& cr);
    // Stage 15 party loot (GameServerGroupLoot.cpp; docs/SOCIAL.md#loot-modes).
    LootPool* corpsePool(const Player& p, Creature& cr); // what p loots from it (their own pool in Personal mode); null if nothing for them
    // After a kill credited to a party member: Personal pools, or Group's gold split and loot box.
    void partyLoot(Creature& cr, const LootTable* table, net::NetId credit, u32 realmId, const glm::vec3& at);
    bool groupLootWorthy(const SlotContent& c) const; // goes to the box: gear, runes, recipe scrolls, items worth 25 gold or more
    std::string partyLooter(const Party& party) const; // the designated looter if still a member, else the leader
    net::ActionResult runPartyLootAction(Player& p, const net::PlayerAction& a);
    void tickGroupLoot(double now);
    void resolveGroupLoot(u32 boxId);
    void sendGroupLoot(const std::string& account);
    void partyNotice(u32 partyId, const std::string& text); // a line in party chat from "Loot"
    std::string lootName(const SlotContent& c) const;       // "3 x Ruby", "Iron Sword"
    // In their bag if they're online and it fits, else by mail.
    void giveOrMail(const std::string& account, SlotContent item, const std::string& subject);
    struct LootBox
    {
        u32 id = 0;
        u32 party = 0;
        std::string title;
        double closesAt = 0.0;
        std::vector<std::string> voters; // accounts near the kill
        std::string looter;              // gets what everyone passes on
        struct Entry
        {
            net::LootItem item;
            std::unordered_map<std::string, net::LootVote> votes;
        };
        std::vector<Entry> items;
    };
    std::map<u32, LootBox> m_lootBoxes;
    u32 m_nextLootBox = 1;

    // Combat (GameServerCombat.cpp; docs/COMBAT.md).
    struct HitSpec
    {
        double power = 0.0, coeff = 0.0;
        DamageType type = DamageType::Physical;
        bool heal = false;
        u32 what = 0;           // ability / status hash for CombatEvents (0 = creature swing)
        bool canBlock = true;
        double threat = 1.0;
        bool fromStatus = false;
        bool exact = false;        // `power` is the damage as is: no armour, crits or blocks (drowning)
        const char* cause = "";    // why a player died, for the message and OnPlayerDied ("drowned")
    };
    entt::entity addCombatant(net::NetId id, bool isPlayer, u32 realmId);
    entt::entity entityOf(net::NetId id) const;
    void removeCombatant(net::NetId id);
    net::NetId spawnCreatureAt(Realm& r, const CreatureDef& def, const glm::vec3& position, float yaw, int spawner);
    std::optional<glm::vec3> findClearSpawnSpot(const Realm& r, const glm::vec3& desired, const glm::vec3& anchor, const CharacterParams& params) const;
    // Damage or heal `dst` from `src` (0 = environment). Returns what happened, or nullopt if not allowed.
    std::optional<HitResult> applyHit(net::NetId src, net::NetId dst, const HitSpec& spec);
    bool applyStatus(net::NetId dst, const StatusDef& def, net::NetId caster);
    // Status scripts (docs/ENGINEERING_GUIDE.md#44-hook-modules). `bearer` has the status; ctx gets
    // bearer, caster, status and stacks, plus `extra`. `values` (optional) is read back.
    void statusHook(net::NetId bearer, const ActiveStatus& a, const char* hook, const script::ScriptTable& extra = {},
        std::map<std::string, double>* values = nullptr);
    // Statuses that ended: their onExpire runs at the next safe point (flushEndedStatuses), not
    // from inside a registry loop. reason: expired, broken, removed, died.
    void statusesEnded(net::NetId bearer, const std::vector<ActiveStatus>& gone, const char* reason);
    // Stage 14: ends every hidden status on it (attacking, being hit, casting, interacting).
    void breakHidden(net::NetId id);
    net::Packet statusPacket(const Combatant& c) const; // its StatusUpdate
    size_t purgeStatuses(Combatant& c, bool harmful, const char* reason);
    void flushEndedStatuses();
    // onDamageDealt / onDamageTaken of the attacker's and defender's statuses; returns the amount.
    double statusDamageHooks(net::NetId src, net::NetId dst, double amount, DamageType type, bool overTime);
    // Stage 14 milestone 11: keystone talents' modifyStats on a player's final stats.
    void keystoneStats(Player& p, StatMap& stats);
    void killCombatant(net::NetId victim, net::NetId killer, const char* cause = "");
    void tickBreath(Player& p, Combatant& c, double dt);
    void tickContactDamage(double now);
    void tickMoveStamina(Player& p, Combatant& c, double dt);
    void respawnPlayer(Player& p);
    void refreshCombatStats(Combatant& c, Player* p);
    void tickCombat(double now, u32 tick);
    // AI (GameServerAI.cpp; docs/AI_AND_NAVIGATION.md).
    void tickCreature(Combatant& c, Creature& cr, double now, const VoxelCollision& collision);
    void creatureAggro(Combatant& c, Creature& cr, net::NetId target);
    bool creatureUseAbility(Combatant& c, Creature& cr, const Combatant* target);
    // Steer toward `goal` along a nav path (stops within `stopAt`). Fills `in`; false if there's nowhere to go.
    bool steerCreature(Combatant& c, Creature& cr, const glm::vec3& goal, float stopAt, CharacterInput& in, double now);
    void creatureHook(const Combatant& c, const Creature& cr, const char* hook, const std::map<std::string, double>& args = {});
    int m_pathBudget = 0;            // A* searches left this tick
    static constexpr int kPathsPerTick = 24;
    int m_pathWork = 0;              // spent on them this tick, in A* nodes
    static constexpr int kPathWorkPerTick = 10000; // about 6 ms
    static constexpr u64 kColumnNodes = 1300;      // building a nav column takes as long as this many nodes
    void placeCombatArena();
    // mob_spawn markers of overworld POIs near players become spawners, and their dungeon_entry
    // zones become waiting rooms (once per POI).
    void activatePoiSpawners();
    // Townsfolk (GameServerTowns.cpp).
    void activateTowns(const glm::vec3& near);
    bool tickFolk(Combatant& c, Creature& cr, CharacterInput& in, double now);
    FolkWalker* spawnFolk(u64 town, const std::string& creature, const glm::vec3& at, int farm, net::NetId* spawned = nullptr);
    // Stage 11: patrolling guards, one slot each; a fallen one is replaced at a road point (docs/FACTIONS.md#guards).
    struct GuardPatrol
    {
        u64 town = 0;
        std::string creature;
        net::NetId current = 0;
        double respawnAt = 0.0;
    };
    std::vector<GuardPatrol> m_patrols;
    void tickPatrols(double now);
    // Stage 11: service posts in towns: a day and a night member of staff, swapping at the shift
    // hours; the vendor stock and the Caravan Master's role follow whoever is on duty.
    struct ServicePost
    {
        u64 town = 0;
        const CreatureDef* def = nullptr;
        std::string vendor;          // its VendorDef, if it trades
        bool caravan = false;        // a Caravan Master (m_caravanMasters / m_caravanTowns)
        glm::vec3 pos{0.0f};
        float yaw = 0.0f;
        net::NetId staff[2]{};       // day, night
        int onDuty = 0;
        int incoming = -1;           // walking in for a handover
        double handoverSince = 0.0;
    };
    std::vector<ServicePost> m_posts;
    std::unordered_map<net::NetId, int> m_staffPost; // staff entity -> post
    int shiftAt(double hour) const;                  // 0 day, 1 night
    // A post in a town that has its TownLife: both staff, the one on shift at the post. Returns who
    // is on duty (0 when the town has no life: the caller spawns one NPC as before).
    net::NetId addServicePost(const glm::vec3& pos, float yaw, const CreatureDef& def, const std::string& vendor, bool caravan);
    void tickShifts(double now);
    // Wandering mobs (GameServerWander.cpp): biome mobs spawn near players, roam, and leave when
    // nobody is near.
    void tickWanderers(double now);
    bool spawnWanderersNear(const Player& p, const BiomeMob* forced = nullptr, u32 forcedNeed = 0);
    const BiomeMob* missingQuestMob(const Player& p, const BiomeDef& biome, bool inCave, float distance, float depth, u32* outNeed = nullptr) const;
    // Stage 15 rares: one that is ready and may appear at this spot (rolls rareChance), or null.
    const CreatureDef* readyRareAt(const std::string& biome, float distance, bool cave, float depth);
    void onRareKilled(const CreatureDef& def, Creature& cr, net::NetId credit);
    struct RareState
    {
        net::NetId alive = 0;  // the one that is out (0: none)
        double readyAt = -1.0; // when it may appear again (< 0: not rolled yet)
    };
    std::unordered_map<std::string, RareState> m_rares;
    // Stage 15 world bosses (GameServerWorldBoss.cpp; docs/COMBAT.md#world-bosses).
    struct WorldBossState
    {
        std::vector<glm::vec3> places;
        bool placesFound = false;
        int place = 0;          // where it rises next (or is)
        double riseAt = -1.0;   // < 0: not scheduled yet (or up)
        bool warned = false;
        net::NetId alive = 0;
        double baseHealth = 0.0; // its max_health before scaling
        double engagedAt = -1.0, emptySince = -1.0;
        std::set<net::NetId> fighters; // hit it in its first minute of fighting
        std::set<net::NetId> credit;   // hit it, healed one of them, or were hit by it
    };
    std::map<std::string, WorldBossState> m_worldBosses;
    u32 m_worldBossRises = 0, m_worldBossKills = 0; // this second (ServerSecond)
    double m_worldBossTickAt = 0.0;
    void tickWorldBosses(double now);
    void findAllWorldBossPlaces();
    void planDebugSpawns();
    void findWorldBossPlaces(const CreatureDef& def, WorldBossState& st);
    void onWorldBossKilled(const CreatureDef& def, Creature& cr, const glm::vec3& at, u32 realmId);
    void worldBossContact(net::NetId src, net::NetId dst, bool heal);
    // Stage 16 milestone 12: rares' and world bosses' timers outlive a restart, on unix time.
    std::vector<persist::SavedCreatureTimer> m_loadedTimers; // until the first tick
    std::string m_creatureTimersSaved;                       // what the file has
    double m_unixAtNow = 0.0;                                // the wall clock when m_now was set
    void restoreCreatureTimers();
    void saveCreatureTimers();
    void announce(const std::string& text); // a system line to everyone online
    // Stage 15 mounts (GameServerMount.cpp; docs/ITEMS_AND_CRAFTING.md#mounts).
    std::string mountBlocker(const Player& p, const StackItemDef& d) const;
    std::optional<net::ActionResult> useMount(Player& p, const net::PlayerAction& a);
    std::string finishMount(Player& p, const StackItemDef& d);
    void dismount(Player& p, const char* why);
    void dismountEntity(net::NetId id, const char* why);
    void tickMounts();
    // Stage 15 fishing (GameServerFishing.cpp; docs/SKILLS.md#fishing).
    std::string fishBlocker(const Player& p) const;
    net::ActionResult runFishingAction(Player& p, const net::PlayerAction& a);
    void tickFishing(double now);
    void endFishing(Player& p, const std::string& why);
    void sendFishing(Player& p, bool now);
    void landFish(Player& p);
    void readBottle(Player& p);
    // Stage 15 achievements (GameServerAchievements.cpp; docs/ACHIEVEMENTS.md).
    void achieve(Player& p, std::string_view kind, std::string_view subject, const std::vector<std::string>& tags = {}, u32 n = 1);
    void achieveAll(const std::vector<Player*>& players, std::string_view kind, std::string_view subject, const std::vector<std::string>& tags = {});
    void checkStatAchievements(Player& p);
    void completeAchievement(Player& p, const AchievementDef& d);
    net::ActionResult setTitle(Player& p, const net::PlayerAction& a);
    void tickAchievements(double now);
    bool nearTown(float x, float z, float margin) const;
    void pickWanderTarget(const Combatant& c, Creature& cr, double now);
    void sendWorldTime(u32 clientId);
    // Dungeons (GameServerDungeons.cpp; docs/DUNGEONS.md).
    struct Portal
    {
        WorldZone zone;
        std::string dungeonId;
        glm::vec3 returnPos{0.0f};
        std::vector<std::string> themeTags;
        bool singleUse = false;
        bool consumed = false;
    };
    struct PortalGroup
    {
        size_t portal = 0;
        std::vector<u32> members; // clientIds
        double launchAt = 0.0;
        double nextUpdate = 0.0;
        std::vector<u32> pulled;  // party members brought along by their leader (may stand farther off)
        bool heroic = false;      // Stage 15: chosen in the waiting room (docs/DUNGEONS.md#heroic)
    };
    std::vector<Portal> m_portals;
    std::vector<PortalGroup> m_portalGroups;
    bool m_devPortalPlaced = false;
    // Stage 15 Heroic (docs/DUNGEONS.md#heroic).
    static constexpr int kHeroicLevel = 30;
    static constexpr double kHeroicHealth = 1.5; // on top of the level's scaling
    PortalGroup* portalGroupOf(u32 clientId);
    bool heroicReady(const PortalGroup& g); // every member is level kHeroicLevel
    bool mayChoosePortalMode(const Player& p, const PortalGroup& g);
    bool choosePortalMode(Player& p, bool heroic, std::string* why);
    static i32 devPortalX(size_t i) { return -8 - 8 * static_cast<i32>(i); } // --dungeon-portal rooms, west of spawn
    void tickDungeons(double now);
    void tickPortals(double now);
    void tickTriggers();
    void placeDevPortal();
    void placeDevWaitingRoom(const DungeonDef& dungeon, i32 x, i32 z); // an open-front stone room facing south
    // A new instance of `def` (Heroic: creatures at level 30 with more health); 0 if it couldn't be made.
    u32 createInstance(const DungeonDef& def, bool heroic = false, const std::vector<std::string>& themeTags = {},
        std::optional<size_t> sourcePortal = std::nullopt);
    void populateInstance(Realm& r);
    void destroyRealm(u32 id);
    void movePlayerToRealm(Player& p, u32 realmId, const glm::vec3& pos);
    void leaveInstance(Player& p);
    void tickEncounter(Realm& r, double now);
    void sealBossRoom(Realm& r, bool seal);
    void resetEncounter(Realm& r);
    void onDungeonCreatureKilled(Realm& r, net::NetId victim, const Creature& cr);
    void dungeonHook(const Realm& r, const char* hook, const std::map<std::string, double>& args = {});
    std::vector<net::NetId> playersInRealm(u32 realmId) const;
    void sendToRealm(u32 realmId, const net::Packet& pk);
    void bindDungeonApi();
    // Spawners for one marker: `count` creatures from the spawn table around `pos`.
    void addMarkerSpawners(Realm& r, const SpawnTableDef& table, const glm::vec3& pos, int group, const std::string& room);
    std::unordered_set<u64> m_activePois; // placement regions whose spawners exist
    std::unordered_map<u64, std::unique_ptr<TownLife>> m_townLife; // towns whose folk exist, by town region
    std::unordered_map<u64, net::NetId> m_caravanTowns;            // town region -> its Caravan Master
    std::unordered_map<net::NetId, TownKey> m_caravanMasters;      // ... and back
    double m_clockHour = 8.0, m_clockAt = -1.0; // the hour at server time m_clockAt (< 0: not started)
    double m_nextTimeSync = 0.0;
    int m_nextGroup = 1;
    void sendCombatTraffic();
    // Who may hurt whom (docs/SOCIAL.md): creatures and players, and players in a duel with each
    // other. NPCs are nobody's enemy.
    bool hostile(const Combatant& a, const Combatant& b) const;

    const GameContent& m_content;
    GameServerConfig m_cfg;
    std::unique_ptr<WorldGenerator> m_generator;
    JobSystem& m_jobs;
    net::ServerHost m_host;
    ReplicationConfig m_repl;
    EntityTable m_replicated; // rebuilt each tick
    struct PlayerSpot { glm::vec3 position; u32 realm; net::NetId id; };
    std::vector<PlayerSpot> m_playerSpots; // for creatures looking round, rebuilt each tick
    PlayerSimConfig m_simCfg;
    std::unordered_map<u32, Player> m_players; // by clientId
    std::unordered_map<net::NetId, u32> m_byEntity;
    std::unordered_map<std::string, u32> m_byAccount; // milestone 13: online players by folded account
    net::NetId m_nextEntity = 1;
    u32 m_joinCount = 0;
    std::optional<TownStart> m_start; // Stage 17: the inn new characters start in (nullopt: world spawn)
    bool m_editsApplied = false;
    double m_now = 0.0;
    std::unique_ptr<script::ScriptHost> m_scripts;
    EventBus m_events;
    u64 m_nextGearUid = 1;
    // Stage 12 mail: every letter by id, and changes waiting for the next character flush (which
    // writes both in one transaction).
    std::map<i64, persist::MailRecord> m_mail;
    std::vector<persist::MailOp> m_mailOps;
    i64 m_nextMailId = 1;
    // Stage 12 companies (GameServerCompany.cpp): by id, and each member account's company.
    std::map<i64, persist::CompanyRecord> m_companies;
    std::unordered_map<std::string, i64> m_companyOf;
    std::vector<persist::CompanyOp> m_companyOps;
    i64 m_nextCompanyId = 1;
    double m_mailSweepAt = 0.0;
    double m_rentSweepAt = 0.0;
    // Stage 13 the market: every listing by id, the newest sales per market key, and the changes
    // waiting for the next character flush (written with it in one transaction).
    std::map<i64, persist::ListingRecord> m_listings;
    std::unordered_map<std::string, std::deque<persist::SaleRecord>> m_sales;
    persist::MarketChanges m_marketOps;
    i64 m_nextListingId = 1;
    double m_marketSweepAt = 0.0;
    // Milestone 13: the search rows, in no order (a removed row's place takes the last one), where
    // each listing's row is, and Broker listings by seller account.
    struct SearchRow
    {
        const persist::ListingRecord* l = nullptr; // in m_listings (a map: it stays put until removed)
        i64 id = 0, listed = 0, expires = 0;
        u64 price = 0;
        u8 channel = 0;
        MarketEntry e;
    };
    std::vector<SearchRow> m_searchRows;
    std::unordered_map<i64, size_t> m_searchAt;
    std::unordered_map<std::string, int> m_brokerCount;
    // Milestone 7: rented stalls by place, the merchants standing at them, the stall posts seen in
    // town parts as they wake (place -> post), and stall posts added outside towns (tests).
    std::map<std::string, persist::StallRecord> m_stalls;
    std::unordered_map<std::string, net::NetId> m_stallMerchants;
    std::unordered_map<std::string, glm::vec3> m_stallPosts;
    struct DebugStall
    {
        std::string town, place;
        glm::vec3 at{0.0f};
    };
    std::vector<DebugStall> m_debugStalls;
    double m_stallShowAt = 0.0;
    // Milestone 10: when the NPC market next runs (0: set on the first tick, an interval ahead),
    // and today's totals (server days are unix days; they start again with the server).
    double m_npcMarketAt = 0.0;
    GoldLedger m_gold;            // milestone 11
    double m_goldHourAt = 0.0;    // when the hour ends (0: set on the first market tick)
    double m_goldHourStart = 0.0; // when it began
    struct NpcMarketDay
    {
        i64 day = -1;
        u64 gold = 0;
        std::unordered_map<std::string, u32> posted, bought; // units, by price-history key
    } m_npcDay;
    struct Timer { glm::ivec3 cell; Voxel from, to; double at; }; // regrow nodes / refill chests / shared nodes running out
    struct Prop { std::string owner; std::string item; Voxel replaced; glm::ivec3 cell{0}; }; // replaced: restored on pickup
    u64 m_rngState = 0;
    // Persistence (GameServerCharacter.cpp). m_characters is the newest copy of every character
    // touched this session (by account), so reconnects never read a row still waiting to be written.
    std::unordered_map<std::string, persist::CharacterRecord> m_characters;
    std::unordered_map<std::string, persist::AccountRecord> m_accounts; // by folded name
    std::unique_ptr<persist::IoThread> m_io;      // writes (null: memory only)
    std::unique_ptr<persist::Database> m_dbRead;  // loads at join
    double m_lastFlush = 0.0, m_lastPositionSave = 0.0;
    u64 m_gearUidSaved = 0;
    bool m_worldSavedOnce = false;
    bool m_timersRelative = false;
    bool m_timersDirty = false; // a timer started without a voxel edit (a shared node's first pull): save it anyway
    // Status scripts: endings waiting for their onExpire, and how deep hooks are nested (a hook
    // that applies a status runs that one's onApply, but not forever).
    struct EndedStatus
    {
        net::NetId bearer = 0;
        ActiveStatus status;
        const char* reason = "";
    };
    std::vector<EndedStatus> m_endedStatuses;
    int m_statusHookDepth = 0;
    std::unordered_map<u32, Party> m_parties;
    u32 m_nextParty = 1;
    std::string m_partiesSaved; // what the database has (saved again when it differs)
    static constexpr double kOfflinePartyKeep = 300.0;   // a disconnected member keeps their slot this long
    static constexpr double kRestoredPartyKeep = 1800.0; // after a restart, everyone gets this long to come back
    double m_lastPartyRefresh = 0.0;
    struct VendorNpc
    {
        std::string vendor;
        std::vector<i32> stock; // left per item (-1 unlimited)
        double restockedAt = 0.0;
        // Stage 13: a pawn shop's resale stock (VendorDef::resale): what players sold it, on sale
        // from `from` until `until` (server time), oldest first. Saved by `place` (v14).
        struct Resold
        {
            u64 key = 0;
            SlotContent item;
            u32 price = 0;
            double from = 0.0, until = 0.0;
        };
        std::vector<Resold> resold;
        std::string place; // a pawn shop's name in the save: "vendor@x,y,z" (its post); "" = no shelf
    };
    u64 m_nextResale = 1;
    void dropResale(u64 key); // a bought-back thing leaves the shelf; a resold one leaves its seller's buy back
    // A vendor's state as it spawns at `at`; a pawn shop takes back the shelf saved for its place.
    VendorNpc newVendor(const VendorDef& v, const glm::vec3& at);
    std::unordered_map<std::string, std::vector<persist::ResaleRecord>> m_savedShelves; // loaded, until its shop spawns
    std::unordered_set<std::string> m_shelvesDirty;                                       // places to save at the next flush
    static i64 unixSeconds();
    bool m_devVendorsPlaced = false;
    bool m_devBrokerPlaced = false;
    bool m_devStablesPlaced = false;
    std::unordered_map<net::NetId, VendorNpc> m_vendors; // loaded timers hold seconds left until the first tick knows the clock
    struct Projectile
    {
        u32 id = 0;
        net::NetId owner = 0;
        const AbilityDef* ability = nullptr;
        glm::vec3 position{0.0f}, velocity{0.0f};
        float gravity = 0.0f, travelled = 0.0f, maxDistance = 0.0f;
    };
    u32 m_nextProjectile = 1;
    struct PendingAoe { const AbilityDef* ability = nullptr; net::NetId caster = 0; glm::vec3 centre{0.0f}; double at = 0.0; };
    // A world with its own voxels, streaming, creatures and effects: the overworld or a dungeon
    // instance (ADR-0019). Players and combatants carry the id of the realm they're in; nothing
    // (replication, hits, AoE, Lua queries) crosses realms.
    struct Realm
    {
        u32 id = kOverworld;
        std::string dungeonId;                     // "" = the overworld
        u64 seed = 0;
        std::unique_ptr<ColumnSource> ownedSource; // dungeons own their generator
        const ColumnSource* source = nullptr;
        std::unique_ptr<ServerWorld> world;
        std::unique_ptr<ChunkStreamer> streamer;
        std::unique_ptr<ServerNavSource> navSource;
        std::unique_ptr<nav::NavGrid> nav;
        std::unique_ptr<WaterFlow> water;
        std::vector<Timer> timers;
        std::unordered_map<u64, Prop> props;       // by packed cell
        struct BlockLoot
        {
            glm::ivec3 cell{0};
            LootPool pool;
        };
        std::unordered_map<u64, BlockLoot> blockLoot; // by packed cell (v22: unemptied chests)
        // Shared harvest nodes (Stage 10; docs/SKILLS.md#shared-nodes): by packed cell, the
        // accounts that harvested a node since its first pull. Its expiry is a Timer (node -> depleted).
        struct SharedNode
        {
            Voxel node;
            double expires = 0.0;
            std::vector<std::string> harvested;
        };
        std::unordered_map<u64, SharedNode> shared;
        std::vector<Projectile> projectiles;
        std::vector<PendingAoe> aoes;
        std::vector<CreatureSpawner> spawners;
        struct TriggerOccupant
        {
            bool isPlayer = false;
            glm::vec3 lastPos{0.0f};
        };
        struct TriggerZone
        {
            WorldZone zone;
            std::string stampId;
            std::unordered_map<net::NetId, TriggerOccupant> occupants;
        };
        std::vector<TriggerZone> triggerZones;
        struct NoAggroZone
        {
            WorldZone zone;
            std::string stampId;
            bool enabled = true;
        };
        std::vector<NoAggroZone> noAggroZones;
        glm::vec3 spawn{0.5f, 0.0f, 0.5f};         // x / z where (re)spawning players stand; y from the source
        bool overworld() const { return dungeonId.empty(); }
        // Dungeon instances (GameServerDungeons.cpp; docs/DUNGEONS.md).
        const DungeonDef* dungeon = nullptr;
        const DungeonGenerator* dungeonGen = nullptr;
        double createdAt = 0.0, emptySince = -1.0;
        bool cleared = false;
        bool heroic = false;        // Stage 15: creatures at kHeroicLevel, Heroic rewards (docs/DUNGEONS.md#heroic)
        std::optional<size_t> sourcePortal; // index into m_portals that launched this instance, if any
        std::unordered_map<std::string, int> roomGroups; // room tag -> spawn group
        std::unordered_set<std::string> roomsCleared;
        // The boss encounter.
        net::NetId boss = 0;
        int bossPhase = 0;          // 0 = not pulled
        bool sealed = false;
        std::vector<glm::ivec3> sealCells;
        u32 encounterVersion = 0, encounterSent = ~0u;
    };
    glm::vec3 realmSpawn(const Realm& r) const
    {
        const glm::vec2 at = r.source->dryNear(r.spawn.x, r.spawn.z);
        return {at.x, r.source->surfaceHeight(floorToInt(at.x), floorToInt(at.y)) + 1.0f, at.y};
    }
    std::unordered_map<u32, std::unique_ptr<Realm>> m_realms;
    u32 m_nextRealm = 1;
    u64 m_streamBytesRetired = 0; // streamed by realms that no longer exist (metrics)
    Realm& addRealm(u32 id, const ColumnSource& source, std::unique_ptr<ColumnSource> owned, std::string dungeonId);
    Realm& realm(u32 id) { return *m_realms.at(id); }
    const Realm& realm(u32 id) const { return *m_realms.at(id); }
    Realm& realmOf(const Player& p) { return realm(p.realm); }
    const Realm& realmOf(const Player& p) const { return realm(p.realm); }
    Realm& realmOf(const Combatant& c) { return realm(c.realm); }
    const Realm& realmOf(const Combatant& c) const { return realm(c.realm); }
    // Combat.
    entt::registry m_reg;
    std::unordered_map<net::NetId, entt::entity> m_combatIds;
    std::vector<net::CombatEvent> m_combatEvents; // this tick's, sent to everyone near either side
    std::vector<net::NetId> m_removedEntities;   // despawned this tick (creatures)
    bool m_arenaPlaced = false;
    u32 m_tick = 0;
public:
    static constexpr float kReach = 5.0f;
    static constexpr u32 kMaxProps = 8;
    size_t pendingTimers() const
    {
        size_t n = 0;
        for (const auto& [_, r] : m_realms) n += r->timers.size();
        return n;
    }
private:
    // Metrics.
    std::vector<double> m_tickMs;
    double m_simAcc = 0, m_replAcc = 0, m_streamAcc = 0;
    u64 m_snapshotBytes = 0, m_streamBytesAtSecond = 0;
    u64 m_socialBytes = 0;
    u32 m_marketSearches = 0; // milestone 13: this second's searches, their time and bytes
    double m_marketSearchMs = 0.0, m_marketSearchMaxMs = 0.0;
    u64 m_marketBytes = 0;
    std::array<double, kSimPartCount> m_simParts{}; // ms this second
    u64 m_creatureTicks = 0, m_pathSearches = 0;
    double m_secondStart = -1.0;
    net::HostTraffic m_trafficAtSecond;
    double m_knownAcc = 0, m_oldestMax = 0;
    u32 m_knownSamples = 0;
    std::vector<ServerSecond> m_seconds;
};

} // namespace bq::sim
