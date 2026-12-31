#pragma once
// Server-side combat components (Stage 4; docs/COMBAT.md). Every combatant (players and
// creatures) is an entity in GameServer's EnTT registry with a Combatant; creatures also have a
// Creature brain. Players keep their Player record and point at their entity.
#include "bq/combat/Combat.h"
#include "bq/net/CombatMessages.h"
#include "bq/net/GameMessages.h"
#include "bq/net/ItemMessages.h"
#include "bq/physics/CharacterController.h"

#include <glm/vec3.hpp>

#include <unordered_map>
#include <vector>

namespace bq::sim
{

inline constexpr double kCombatLingerSeconds = 5.0; // "in combat" for this long after dealing or taking damage
inline constexpr double kLeaveFightSeconds = 10.0;  // a character whose player leaves in combat stays this long (Stage 17)
inline constexpr double kPlayerRespawnSeconds = 15.0;
inline constexpr double kBreathRefillRate = 4.0;     // breath seconds regained per second in air
inline constexpr double kDrownDamageFraction = 0.1;  // of max health, each second at 0 breath
inline constexpr double kContactDamageInterval = 0.5; // seconds between environmental block contact damage hits
inline constexpr u32 kWaterFlowHz = 4;              // WaterFlow ticks per second (docs/WATER.md)
inline constexpr size_t kWaterFlowBudget = 512;     // cells each realm looks at per flow tick
inline constexpr double kDodgeStaminaCost = 25.0;
inline constexpr double kBlockStaminaPerHit = 8.0;
inline constexpr double kCorpseLootSeconds = 60.0; // how long a lootable corpse lingers before despawning
inline constexpr double kLootPoseSeconds = 1.2; // how long a looter crouches at least, also when they take it all at once

struct LootPool
{
    u32 gold = 0;
    std::vector<net::LootItem> items;
    u32 nextId = 1;
    bool empty() const { return gold == 0 && items.empty(); }
};

struct Combatant
{
    net::NetId id = 0;
    bool isPlayer = false;
    bool npc = false;                 // vendors and other townsfolk: nobody's enemy, never hurt (Stage 6A)
    bool guard = false;               // Stage 11: an npc that fights (its creature's `guard`; docs/FACTIONS.md#guards)
    u16 faction = 0;                  // creatures: FactionDatabase index (0 = none; players have none)
    u32 clientId = 0;                 // players
    u32 realm = 0;                    // GameServer realm (0 = overworld)
    glm::vec3 position{0.0f};         // feet
    glm::vec3 size{0.6f, 1.8f, 0.6f}; // hit box (feet-centred)
    float yaw = 0.0f;
    int level = 1;
    Vitals vitals;
    StatMap baseStats;                // players: class + gear; creatures: from their definition
    StatMap stats;                    // baseStats with status modifiers
    StatusSet statuses;
    PositionHistory history;
    double lastHostile = -1e9;        // last time it dealt or took damage
    bool blocking = false;
    bool dodging = false;
    bool exhausted = false;           // players: ran stamina to 0 sprinting or climbing (docs/CLIMBING.md)
    double diedAt = -1.0;             // < 0 while alive
    double nextContactDamage = -1e9;  // next time a damaging block (lava) may hit this combatant
    u32 statusVersionSent = ~0u;      // StatusUpdate goes out when statuses.version() moves
    u32 statsVersion = ~0u;           // statuses.version() the stats were last computed for
    // Casting (Stage 4 abilities).
    u32 castAbility = 0;              // hash of the ability being cast / channelled (0 = none)
    double castEnd = 0.0;
    bool alive() const { return vitals.alive(); }
    bool inCombat(double now) const { return now - lastHostile < kCombatLingerSeconds; }
    glm::vec3 centre() const { return position + glm::vec3(0.0f, size.y * 0.5f, 0.0f); }
    u8 healthByte() const;
    u8 stateBits(double now) const;
};

// A cast in progress (cast time) or a channel, for players and creatures alike.
struct ActiveCast
{
    const AbilityDef* ability = nullptr;
    net::CastRequest req;
    glm::vec3 from{0.0f};     // where the cast started (moving away interrupts)
    double end = 0.0;         // cast finishes / channel stops
    double nextTick = 0.0;    // channels
    bool channel = false;
};

enum class AiState : u8 { Idle, Combat, Evade };

struct Creature
{
    const CreatureDef* def = nullptr;
    glm::vec3 home{0.0f};
    float homeYaw = 0.0f;
    CharacterState body;
    bool settled = false;
    net::NetId target = 0;
    std::unordered_map<net::NetId, double> threat; // damage (× ability threat) per attacker
    double nextAttack = 0.0;
    double windupUntil = -1.0;       // >= 0 while a telegraphed swing is coming
    float windupYaw = 0.0f;
    bool evading = false;            // leashed: walking home, ignores damage
    int spawner = -1;                // index into GameServer's spawners (-1 = spawned by hand)
    float lastMoved = 0.0f;          // horizontal distance moved last step (stuck detection)
    // Stage 5 brain (docs/AI_AND_NAVIGATION.md).
    AiState state = AiState::Idle;
    int group = -1;                  // creatures of one spawn group (room / camp) aggro together
    ActiveCast cast;
    std::unordered_map<const AbilityDef*, double> cooldownUntil;
    double gcdUntil = 0.0;
    std::vector<glm::vec3> path;     // waypoints to the current goal
    size_t pathIndex = 0;
    glm::vec3 pathGoal{0.0f};
    double nextRepath = 0.0;
    bool pathFailed = false;         // the last search toward pathGoal found no way closer: don't walk into what's in the way
    bool pathPartial = false;        // the last search ended at the closest reachable cell, not the goal
    bool pathPending = false;        // waiting for this tick's path budget
    double lastCloser = 0.0;         // last time it got closer to its target (leash on no progress)
    float bestDistance = 1e9f;
    glm::vec3 patrolTarget{0.0f};
    double nextPatrol = 0.0;
    double nextThink = 0.0;          // Lua onTick
    double nextScan = 0.0;           // guards: next look round for monsters (Stage 11)
    int phase = 1;                   // boss scripts (bq.setPhase)
    u32 instance = 0;                // realm it belongs to (dungeon encounters)
    std::string room;                // dungeon room tag ("" = overworld)
    net::NetId summoner = 0;         // spawned by a script (bq.spawnCreature): removed when the encounter resets
    bool folk = false;               // a townsfolk walker: has a FolkWalker component (docs/TOWNS.md)
    bool wanderer = false;           // a wandering biome mob: roams with no fixed home, despawns away from players
    net::NetId leader = 0;           // wanderers that spawned together follow the first of them
    LootPool loot;                   // v22: rolled on death; players loot it from the corpse
    net::NetId lootOwner = 0;        // killer/top damager (and their party)
    double lootedAt = -1.0;          // when the corpse was emptied
    std::unordered_map<net::NetId, LootPool> personal; // Stage 15: a Personal-mode party's own pools, by player
    bool lootEmpty() const
    {
        if (!loot.empty()) return false;
        for (const auto& [_, pool] : personal)
            if (!pool.empty()) return false;
        return true;
    }
};

// A pedestrian or farm worker (docs/TOWNS.md, "Townsfolk"): walks its town's TownLife graph.
struct FolkWalker
{
    u64 town = 0;                 // key of its TownLife on the server
    int farm = -1;                // farm workers: index into TownLife::farms (-1 = pedestrian)
    bool guard = false;           // Stage 11: a patrolling guard (walks like a pedestrian, fights)
    // Stage 11 routines (docs/TOWNS.md#shifts-and-routines): pedestrians wander by day, spend the
    // evening at the tavern and the night at home; staff hold their post on shift.
    enum class Routine : u8 { Wander, Tavern, Home, Post };
    Routine routine = Routine::Wander;
    int home = -1;                // its graph point at home
    int post = -1;                // staff: index of its service post on the server
    bool atRest = false;          // standing at its tavern, home or post
    float workStart = 7.0f, workEnd = 19.0f;
    std::vector<u32> route;       // graph points still to walk, the next first
    glm::vec3 goal{0.0f};         // where it is walking now (a graph point, or a spot in its field)
    bool walking = false;
    bool working = false;         // farm workers: the shift they are on (fields by day, town by night)
    double waitUntil = 0.0;       // standing still until then
    double lastProgress = 0.0;    // last time it got closer to its goal
    float bestDistance = 1e9f;
    int failures = 0;             // goals given up in a row
};

// A creature that comes back after it dies (arena, later POI spawners in Stage 5).
struct CreatureSpawner
{
    const CreatureDef* def = nullptr;
    glm::vec3 position{0.0f}; // x/z used; y found from the terrain when it spawns
    float yaw = 0.0f;
    net::NetId current = 0;   // alive creature (0 = none)
    double respawnAt = 0.0;
    // Stage 5: POI and dungeon markers.
    bool fixedY = false;          // stand at position.y (a floor inside a building / dungeon) instead of the terrain top
    glm::vec3 anchor{0.0f};       // marker origin before spread; fallback if spread lands in a wall
    bool hasAnchor = false;
    int group = -1;               // its creatures aggro together
    double respawnSeconds = -1.0; // < 0: the creature's own; 0 = never comes back
    std::string room;             // dungeon room tag
    bool spent = false;           // killed and doesn't come back
};

} // namespace bq::sim
