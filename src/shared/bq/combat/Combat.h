#pragma once
// Combat rules (Stage 4; docs/COMBAT.md). Pure functions and small value types, shared by the
// server (authoritative), the client (previews, tooltips) and the tests.
#include "bq/combat/CombatData.h"

#include <glm/vec3.hpp>

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace bq
{

using EntityRef = u32; // combat id of whoever caused something (the server uses NetIds; 0 = none)

// ---- damage and healing ---------------------------------------------------------------------

inline constexpr double kCritMultiplier = 1.5;
inline constexpr double kBlockArcDegrees = 120.0;

// Fraction of damage removed by armor (physical) or ward (magic): r / (r + 50 + 10 × level).
double mitigation(double resist, int attackerLevel);

struct HitInput
{
    double power = 0.0;        // ability base
    double coeff = 0.0;        // × attacker's damage (physical), spell_power (magic) or healing_power (heals)
    DamageType type = DamageType::Physical;
    bool heal = false;
    int attackerLevel = 1;
    double attackerStat = 0.0; // damage / spell_power / healing_power, already picked by the caller
    double critChance = 0.0;   // 0..1
    double roll = 1.0;         // uniform 0..1 from the server RNG (crit if roll < critChance)
    double resist = 0.0;       // defender's armor (physical) or ward (magic)
    bool blocked = false;      // defender blocking and facing the attacker (physical only)
    double blockPower = 0.0;   // fraction blocked, 0..0.9
    bool invulnerable = false; // dodging or an invulnerable status
    double damageTakenMult = 1.0; // statuses on the defender (e.g. Shield Wall 0.5)
    double damageDoneMult = 1.0;  // statuses on the attacker (e.g. Rage 1.25)
};

enum class HitKind : u8 { Hit = 0, Crit = 1, Blocked = 2, Dodged = 3, Immune = 4, Heal = 5, HealCrit = 6, Absorbed = 7 };

struct HitResult
{
    double amount = 0.0; // after everything (health change magnitude, before absorb shields)
    HitKind kind = HitKind::Hit;
};

HitResult computeHit(const HitInput& in);

// True if `attackerPos` is inside the defender's frontal block arc.
bool insideBlockArc(const glm::vec3& defenderPos, float defenderYaw, const glm::vec3& attackerPos);
// Melee arc test: is `target` within `range` and `arcDegrees` of the caster's facing (yaw)?
bool insideArc(const glm::vec3& origin, float yaw, const glm::vec3& target, float range, float arcDegrees);

// ---- vitals -----------------------------------------------------------------------------------

struct Vitals
{
    double health = 100.0, maxHealth = 100.0;
    double stamina = 100.0, maxStamina = 100.0;
    double mana = 100.0, maxMana = 100.0;
    double breath = 10.0, maxBreath = 10.0; // seconds of air (players; game.json breath_seconds)
    bool alive() const { return health > 0.0; }
    double resource(ResourceKind k) const;
    bool spend(ResourceKind k, double amount); // false (and nothing spent) if not enough
};

// Clamp vitals to new maxima (keeping the same fraction of health when max_health changes).
void applyMaxima(Vitals& v, const StatMap& stats);
// Regen for `dt` seconds. Out of combat health regenerates too.
void regenerate(Vitals& v, const StatMap& stats, double dt, bool inCombat);

// ---- movement stamina (docs/CLIMBING.md) ------------------------------------------------------

enum class MoveEffort : u8 { None, Sprint, Hang, Climb };
struct MoveStaminaRates
{
    double sprint = 6.0, climb = 12.0, hang = 6.0; // per second, before sprint_cost / climb_cost
    double recoverFraction = 0.2;
};
// One tick of stamina for moving: pays the effort's rate × its cost stat (sprint_cost or
// climb_cost, default 1) and holds regeneration back for the tick (stamina_regen is added to the
// drain, so with regenerate() the net loss is the cost). Returns the new exhausted flag: set on
// reaching 0, cleared once stamina is back to recoverFraction of max (or on death).
bool payMoveStamina(Vitals& v, bool exhausted, MoveEffort effort, const StatMap& stats, const MoveStaminaRates& rates, double dt);

// ---- status effects ---------------------------------------------------------------------------

struct ActiveStatus
{
    const StatusDef* def = nullptr;
    EntityRef caster = 0;
    int stacks = 1;
    double remaining = 0.0;
    double nextTick = 0.0;    // seconds until the next tick
    double absorbLeft = 0.0;
    double casterPower = 0.0; // caster's spell_power / damage when applied (ticks and shields scale with it)
    int casterLevel = 1;
};

struct StatusTick
{
    const StatusDef* def = nullptr;
    EntityRef caster = 0;
    double amount = 0.0; // unmitigated damage or healing for this tick
    bool heals = false;
    DamageType type = DamageType::Magic;
    int casterLevel = 1;
    int stacks = 1;
};

// Damage over time (Stage 14 milestone 8): `dot_resist` shortens a harmful status that ticks
// damage by that fraction, capped at kMaxDotResist. Damage per tick, heals, stuns and roots are
// untouched.
inline constexpr double kMaxDotResist = 0.6;
bool ticksDamage(const StatusDef& def);
double dotDurationScale(const StatMap& bearerStats); // 1 - clamp(dot_resist, 0, kMaxDotResist)

class StatusSet
{
public:
    // Apply or refresh / stack per the status's rules. Returns true if anything changed.
    // `durationScale` multiplies the duration it starts or refreshes with (dot_resist).
    bool apply(const StatusDef& def, EntityRef caster, double casterPower, int casterLevel, double durationScale = 1.0);
    // caster 0 = every instance. `gone` (optional) gets what was removed, for status scripts.
    bool remove(std::string_view id, EntityRef caster = 0, std::vector<ActiveStatus>* gone = nullptr);
    // Remove all harmful (or all helpful) statuses; returns how many went.
    size_t purge(bool harmful, std::vector<ActiveStatus>* gone = nullptr);
    // Advance time: fills ticks due in this step and the statuses that ended (ran out, or a
    // shield used up: absorbLeft 0 with time left).
    void update(double dt, std::vector<StatusTick>& ticks, std::vector<ActiveStatus>& expired);

    const std::vector<ActiveStatus>& active() const { return m_active; }
    bool has(std::string_view id) const;
    bool stunned() const, rooted() const, silenced() const, invulnerable() const;
    bool hidden() const; // Stage 14: a stealth status is on
    EntityRef taunter() const; // caster of the newest taunt (0 = none)
    double reflect() const;    // summed reflect fraction of active statuses
    // Stat modifiers: flat per stack, then percent per stack.
    void modify(StatMap& stats) const;
    // Soak damage into absorb shields; returns what is left over.
    double absorb(double amount);
    // Bumps on every change, so replication can send StatusUpdate only when it moves.
    u32 version() const { return m_version; }

private:
    std::vector<ActiveStatus> m_active;
    u32 m_version = 0;
};

// ---- lag compensation -------------------------------------------------------------------------

// The last second of an entity's positions at 20 Hz (server ticks), for rewinding hit tests to
// what a client saw when it attacked (ADR-0016).
class PositionHistory
{
public:
    static constexpr size_t kSize = 24;
    void record(u32 tick, const glm::vec3& position, float yaw);
    // Position at `tick` (exact, or the nearest recorded neighbour; nullopt if empty).
    std::optional<glm::vec3> at(u32 tick) const;
    void clear() { m_count = 0; }

private:
    struct Sample { u32 tick; glm::vec3 position; float yaw; };
    std::array<Sample, kSize> m_samples{};
    size_t m_head = 0, m_count = 0;
};

// Clamp the tick a client says it was viewing to at most `maxRewindTicks` in the past.
u32 rewindTick(u32 serverTick, u32 clientViewTick, u32 maxRewindTicks = 5);

// ---- geometry ---------------------------------------------------------------------------------

// Ray vs axis-aligned box (feet-centred: x/z half extents, y from feet to feet + height).
// Returns the distance along the ray, or nullopt.
std::optional<float> rayBox(const glm::vec3& origin, const glm::vec3& dir, float maxDist, const glm::vec3& feet, const glm::vec3& size);
// Closest distance from the segment a..b to the box (0 if they touch).
float segmentBoxDistance(const glm::vec3& a, const glm::vec3& b, const glm::vec3& feet, const glm::vec3& size);

} // namespace bq
