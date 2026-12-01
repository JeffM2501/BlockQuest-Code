#pragma once
// Server-side combat components (Stage 4; docs/COMBAT.md). Every combatant (players and
// creatures) is an entity in GameServer's EnTT registry with a Combatant; creatures also have a
// Creature brain. Players keep their Player record and point at their entity.
#include "bq/combat/Combat.h"
#include "bq/net/GameMessages.h"
#include "bq/physics/CharacterController.h"

#include <glm/vec3.hpp>

#include <unordered_map>
#include <vector>

namespace bq::sim {

inline constexpr double kCombatLingerSeconds = 5.0; // "in combat" for this long after dealing or taking damage
inline constexpr double kPlayerRespawnSeconds = 15.0;
inline constexpr double kDodgeStaminaCost = 25.0;
inline constexpr double kBlockStaminaPerHit = 8.0;
inline constexpr double kSprintStaminaPerSecond = 6.0;

struct Combatant {
    net::NetId id = 0;
    bool isPlayer = false;
    u32 clientId = 0;                 // players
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
    double diedAt = -1.0;             // < 0 while alive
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

struct Creature {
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
};

// A creature that comes back after it dies (arena, later POI spawners in Stage 5).
struct CreatureSpawner {
    const CreatureDef* def = nullptr;
    glm::vec3 position{0.0f}; // x/z used; y found from the terrain when it spawns
    float yaw = 0.0f;
    net::NetId current = 0;   // alive creature (0 = none)
    double respawnAt = 0.0;
};

} // namespace bq::sim
