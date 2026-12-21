#pragma once
// Combat content (Stage 4; docs/CLASSES_AND_ABILITIES.md, docs/COMBAT.md). Loaded from
// assets:/data/{classes,abilities,statuses,creatures}/*.json; any file may hold any section:
//
//   progression  level cap, specialization level, XP per level, global cooldown
//   classes      tiered classes: tier 1 starters, tier 2 specializations with a parent
//   abilities    what a button does: cost, cooldown, cast time, kind (melee arc, projectile, ...),
//                power, statuses applied, optional Lua script
//   statuses     buffs / debuffs: stat modifiers, damage or healing over time, control effects
//   creatures    training dummies and brutes (Stage 5 adds real AI)
#include "bq/core/Types.h"
#include "bq/model/AppearanceCatalog.h"
#include "bq/items/ItemData.h"

#include <glm/vec3.hpp>

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace bq::vfs
{
class Vfs;
}

namespace bq
{

enum class DamageType : u8 { Physical = 0, Magic = 1 };
enum class ResourceKind : u8 { None = 0, Stamina = 1, Mana = 2 };

enum class AbilityKind : u8
{
    MeleeArc = 0,  // sweep an arc in front of the caster
    Projectile = 1, // server-simulated projectile along the aim
    GroundAoe = 2, // circle where the aim ray meets the ground (optional delay)
    Self = 3,      // statuses / heal on the caster
    Targeted = 4,  // soft-locked enemy or ally within range and line of sight
    Dash = 5,      // move the caster along the aim (collision-checked), optional hit at the end
    SelfAoe = 6,   // circle around the caster
};
std::optional<AbilityKind> abilityKindFromString(std::string_view s);
const char* nameOf(AbilityKind k);

// Who an ability may affect.
enum class TargetFilter : u8 { Enemy = 0, Ally = 1, Self = 2 };

struct ProgressionDef
{
    int levelCap = 20;
    int specLevel = 10;           // tier 2 (a Path, House, Guild or School) unlocks here
    int spec2Level = 20;          // tier 3 specializations unlock here (Stage 14)
    // Talents (Stage 14 milestone 2): a point at talent_from and every talent_every levels after;
    // a branch's row r opens once (r - 1) × talent_row_points are spent in that branch.
    int talentFrom = 10;
    int talentEvery = 1;
    int talentRowPoints = 2;
    int talentPoints(int level) const; // points a character of this level has
    double globalCooldown = 1.0;  // seconds
    std::vector<u32> xpToNext;    // XP needed to go from level i+1 to i+2 (size levelCap - 1)
    u32 xpFor(int level) const;   // XP needed to leave `level` (0 at the cap)
};

struct ClassDef
{
    std::string id, name, description;
    int tier = 1;
    std::string parent;          // tier 2+: the class it branches from
    std::string kit;             // tier 2+: a shared kit (Stage 14: "kits") whose stats and abilities it adds
    int unlockLevel = 1;
    ResourceKind resource = ResourceKind::Stamina;
    u32 color = 0xAAAAAAFF;
    StatMap baseStats;           // at level 1
    StatMap perLevel;            // added for every level above 1
    struct Grant { int level = 1; std::string ability; };
    std::vector<Grant> abilities;
};

// Talents (Stage 14 milestone 2, docs/CLASSES_AND_ABILITIES.md#talents). Each tier 2 class owns a
// tree of branches; a talent has 1-3 ranks, each adding `stats` and changing `ability` by `cost`,
// `cooldown` and `power` (fractions: -0.1 = 10% less), and may grant an ability at its first rank.
struct TalentDef
{
    std::string id, name, description;
    int row = 1;                 // 1..5
    int ranks = 1;               // 1..3
    StatMap stats;               // per rank
    std::string ability;         // the ability it changes ("" none)
    double cost = 0.0, cooldown = 0.0, power = 0.0; // per rank, -0.9..2
    std::string grants;          // an ability learned at rank 1 ("" none)
    std::string script;          // Stage 14 milestone 11: a keystone's hook module ("" none; docs/CLASSES_AND_ABILITIES.md#keystones)
};

struct TalentBranch
{
    std::string id, name;
    std::string exclusive;       // branches sharing a tag: points in one lock the others ("" none)
    std::vector<TalentDef> talents;
};

struct TalentTree
{
    std::string cls;             // the tier 2 class it belongs to
    std::vector<TalentBranch> branches;
};

// Learned talents: id -> rank (1..ranks).
using TalentRanks = std::map<std::string, int>;

// What a character's talents do to one ability: multipliers, 1 = unchanged.
struct AbilityTalentMod
{
    double cost = 1.0, cooldown = 1.0, power = 1.0;
};

// Stage 15: what a riding status looks like (docs/ITEMS_AND_CRAFTING.md#mounts).
struct MountLook
{
    std::string model = "horse"; // the model under the rider
    u32 color = 0x7A4E2CFF;      // its coat (the model's skin slot)
    float saddle = 1.05f;        // the rider's seat, metres above the ground
    float scale = 1.0f;
};

inline constexpr double kMountStatusSeconds = 1.0e7; // a riding status: until you get off

struct StatusDef
{
    std::string id, name, description;
    bool harmful = true;
    double duration = 5.0;
    StatMap flat, percent;       // stat modifiers while active (per stack)
    double tickInterval = 0.0;   // 0 = no ticks
    double tickPower = 0.0;      // damage (or healing) per tick, per stack, before stats
    double tickCoeff = 0.0;      // × caster's spell_power (or damage for physical)
    DamageType tickType = DamageType::Magic;
    bool tickHeals = false;
    enum class Stacking : u8
    {
        Refresh,
        Stack,
        PerCaster
    } stacking = Stacking::Refresh;
    int maxStacks = 1;
    bool stun = false, root = false, silence = false, taunt = false, invulnerable = false;
    bool hidden = false;         // Stage 14: stealth (creatures notice within 3 m, players outside the party beyond 8 m don't see you; docs/CLASSES_AND_ABILITIES.md#hidden)
    double absorb = 0.0;         // shield points (absorbs damage before health)
    double absorbCoeff = 0.0;    // × caster's spell_power / healing_power
    double reflect = 0.0;        // fraction of direct damage taken sent back to the attacker (magic)
    u32 color = 0xCCCCCCFF;
    std::string script;          // Lua hooks: onApply, onTick, onDamageDealt, onDamageTaken, onExpire (ENGINEERING_GUIDE 4.4)
    std::optional<MountLook> mount; // Stage 15: riding (a Bridle's status; not harmful)
};

struct AbilityDef
{
    std::string id, name, description;
    std::string icon; // RPG Awesome icon name for the action bar; empty = initials
    AbilityKind kind = AbilityKind::MeleeArc;
    TargetFilter targets = TargetFilter::Enemy;
    ResourceKind resource = ResourceKind::None;
    double cost = 0.0;
    double cooldown = 0.0;
    bool globalCooldown = true;  // triggers (and waits for) the global cooldown
    double castTime = 0.0;       // 0 = instant
    double channel = 0.0;        // channelled: hits every `tickInterval` for this long
    double tickInterval = 0.5;
    double range = 3.0;          // metres (melee reach, projectile max distance, target range)
    double arcDegrees = 90.0;    // melee arc
    double radius = 0.0;         // AoE radius
    double delay = 0.0;          // ground AoE: seconds before it lands (telegraphed)
    double speed = 30.0;         // projectiles, m/s
    double gravity = 0.0;        // projectiles, m/s^2
    double dashDistance = 0.0;
    double power = 0.0;          // base damage (or healing)
    double coeff = 0.0;          // × damage (physical) or spell_power / healing_power
    DamageType damageType = DamageType::Physical;
    bool heals = false;
    double threat = 1.0;         // taunt-free aggro weight
    std::vector<std::string> statuses;     // applied to whatever it hits
    std::vector<std::string> selfStatuses; // applied to the caster on cast
    std::string weapon;          // required equipped weapon kind ("melee" (daggers too), "dagger", "bow", "staff", "shield"; "" = any)
    std::string script;          // Lua hooks: canCast, onCast, onHit, modifyDamage
    u32 color = 0xCCCCCCFF;
    std::string anim;            // Stage 7: the clip casters play ("" = attack, shoot or cast by kind)
    std::string effect;          // Stage 10: a built-in effect on completion ("recall": to the bind point); self abilities only
    bool breakOnDamage = false;  // Stage 10: taking damage interrupts the cast
};

// Stage 15: a rare creature's places, timer and unique drop (docs/COMBAT.md#rare-creatures).
struct RareDef
{
    std::vector<std::string> biomes;          // where it may appear (biome names)
    float minDistance = 0.0f, maxDistance = 0.0f; // metres from the world's centre (max 0 = no limit)
    bool cave = false;                        // in the caves under those biomes, at least `minDepth` down
    float minDepth = 0.0f;
    double respawnMin = 3600.0, respawnMax = 10800.0; // seconds after a kill before it may appear again
    std::string uniqueAffix, uniqueSlot;      // its unique gear: the affix (`unique`) and the slot
    std::vector<std::string> uniqueFocus;     // the gear roller's focuses for the rest of the piece
    double uniqueChance = 0.2;
};

// Stage 15: a world boss's places, timer and arena (docs/COMBAT.md#world-bosses).
struct WorldBossDef
{
    std::string biome;                             // where its places are
    float minDistance = 0.0f, maxDistance = 0.0f;  // metres from the world's centre (max 0 = 4 km)
    int places = 3;                                // places it may rise at, found when the server starts
    float arena = 40.0f;                           // metres around its place it won't leave
    double respawnMin = 14400.0, respawnMax = 21600.0; // seconds from a kill to the next rise
    double warning = 300.0;                        // the announcement this long before it rises
};

struct CreatureDef
{
    std::string id, name;
    bool dummy = false;          // training dummy: never dies, resets after `resetAfter` idle seconds
    double health = 100.0;
    double armor = 0.0, ward = 0.0;
    int level = 1;
    double damage = 5.0;         // per attack, physical
    double attackRange = 2.2;
    double attackArc = 100.0;    // degrees
    double windup = 0.6;         // telegraph before the hit lands
    double attackInterval = 2.0;
    double moveSpeed = 3.5;      // m/s (0 = never moves)
    double aggroRadius = 12.0;
    double leashRadius = 30.0;
    double resetAfter = 8.0;     // dummies: back to full health after this long unhurt
    bool hitsBack = false;       // dummies: swing at whoever is in front every attackInterval
    u32 xp = 0;
    double respawnSeconds = 20.0;
    std::string loot;            // loot table id
    std::string script;          // Lua hooks: onAggro, onTick, onDamaged, onDeath, chooseAbility
    glm::vec3 size{0.8f, 1.9f, 0.8f};
    u32 color = 0x8A6A4AFF;
    // Stage 5 (docs/AI_AND_NAVIGATION.md).
    std::string ai = "melee";    // melee | ranged | caster | support (dummies ignore it)
    struct Ability
    {
        std::string id;
        double weight = 1.0;
        double minRange = 0.0;   // only when the target is at least this far
        double belowHealth = 1.0; // only when the creature (support: the ally) is below this health fraction
    };
    std::vector<Ability> abilities; // cast through the player ability pipeline
    double preferredRange = 12.0; // ranged / caster: stay about this far from the target
    double fleeRange = 4.0;       // ranged / caster: back off when a player gets this close
    double spellPower = 0.0, healingPower = 0.0;
    double patrolRadius = 0.0;    // wander around home when idle
    bool elite = false, boss = false;
    bool npc = false;             // Stage 6A: townsfolk (vendors): no AI, nobody's enemy, can't be hurt
    // Stage 11 (docs/QUESTS.md#escort-and-defend): never picks a fight or fights back, but its
    // faction's enemies can attack it (escorted travellers, things to defend). Not an npc.
    bool passive = false;
    bool alert = false;           // Stage 14: notices hidden players within 5 m in front (else 3 m)
    bool guard = false;           // Stage 11: an npc that fights its faction's enemies and players Hostile to it (docs/FACTIONS.md#guards)
    std::string faction;          // Stage 11 (docs/FACTIONS.md): assets:/data/factions; "" = none (fights players unless npc)
    bool binds = false;           // Stage 10: an npc players bind their respawn point at (innkeepers, priests)
    bool heals = false;           // Stage 11: an npc that heals and cures players for free (priests; docs/FACTIONS.md#priests)
    bool caravan = false;         // Stage 10: a Caravan Master (npc): travel to visited towns for gold
    bool artificer = false;       // Stage 11: makes rolled gear for a voucher (npc; docs/ITEMS_AND_CRAFTING.md#rolled-gear)
    std::optional<RareDef> rare;  // Stage 15: a rare creature (docs/COMBAT.md#rare-creatures)
    std::optional<WorldBossDef> worldBoss; // Stage 15: a world boss (docs/COMBAT.md#world-bosses)
    // Stage 11: the organization an npc works for (a faction id, e.g. "temple"); any of its members
    // gives and takes the organization's quests (docs/QUESTS.md#organizations). "" = none.
    std::string org;
    // Stage 7 (docs/MODELS_AND_ANIMATION.md): how clients draw it. `size` stays the hitbox and
    // the box drawn when there is no model.
    std::string model;               // assets:/models/<model>.bqmodel ("" = boxes)
    double scale = 1.0;              // multiplies the model
    std::vector<std::string> clips;  // animation folders, searched in order (default: the model's, then humanoid)
    model::CreatureAppearanceRule appearance; // optional layered face/hair/accessory variation pool
};

// What a `mob_spawn` marker (POI stamps, dungeon rooms) puts there: `count` creatures picked by
// weight, each with its own spawner (Stage 5; assets/data/spawns).
struct SpawnTableDef
{
    std::string id;
    struct Entry { std::string creature; double weight = 1.0; };
    std::vector<Entry> entries;
    int countMin = 1, countMax = 1;
    double spread = 2.0;          // metres around the marker
    double respawnSeconds = -1.0; // < 0: the creature's own respawn_seconds
};

class CombatDatabase
{
public:
    void parse(std::string_view json, const std::string& sourceName, std::vector<std::string>& errors);
    // Cross-reference checks (classes -> abilities, abilities -> statuses, creatures -> loot).
    void validate(const ItemDatabase* items, std::vector<std::string>& errors);
    // Load assets:/data/{classes,abilities,statuses,creatures,spawns}. Returns false with the first error.
    bool load(const vfs::Vfs& vfs, const ItemDatabase* items, std::string* error);

    const ProgressionDef& progression() const { return m_progression; }
    const ClassDef* cls(std::string_view id) const;
    const AbilityDef* ability(std::string_view id) const;
    const StatusDef* status(std::string_view id) const;
    const CreatureDef* creature(std::string_view id) const;
    const SpawnTableDef* spawnTable(std::string_view id) const;
    const AbilityDef* abilityByHash(u32 h) const;
    const StatusDef* statusByHash(u32 h) const;
    const CreatureDef* creatureByHash(u32 h) const;
    const ClassDef* classByHash(u32 h) const;

    const std::vector<ClassDef>& classes() const { return m_classes; }
    // Shared kits (Stage 14): a ClassDef with only stats and abilities, added by the classes naming it.
    const std::vector<ClassDef>& kits() const { return m_kits; }
    const ClassDef* kit(std::string_view id) const;
    // Talents: a tier 2 class's tree (nullptr: none), and a talent by id with its branch.
    const std::vector<TalentTree>& talentTrees() const { return m_talentTrees; }
    const TalentTree* talentTree(std::string_view cls) const;
    struct TalentRef
    {
        const TalentTree* tree = nullptr;
        const TalentBranch* branch = nullptr;
        const TalentDef* talent = nullptr;
    };
    TalentRef talent(std::string_view id) const;
    // Why `id` can't take one more rank for a line (its tier 2 is `tier2`) at `level`, given what it
    // has learned: "" when it can. The server and the Character window share it.
    std::string talentBlocker(std::string_view tier2, const TalentRanks& learned, int level, std::string_view id) const;
    // Points spent in all, and in one branch.
    static int talentSpent(const TalentRanks& learned);
    static int branchSpent(const TalentBranch& b, const TalentRanks& learned);
    // Learned talents that still fit the tree of `tier2` and the points at `level`; anything else
    // (another tree's, ranks past the top, more points than the level has) empties them all.
    TalentRanks validTalents(std::string_view tier2, const TalentRanks& learned, int level) const;
    // Stats the talents add, abilities they grant, and what they do to one ability.
    StatMap talentStats(const TalentRanks& learned) const;
    std::vector<const AbilityDef*> talentGrants(const TalentRanks& learned) const;
    AbilityTalentMod talentMod(const TalentRanks& learned, std::string_view ability) const;
    const std::vector<AbilityDef>& abilities() const { return m_abilities; }
    const std::vector<StatusDef>& statuses() const { return m_statuses; }
    const std::vector<CreatureDef>& creatures() const { return m_creatures; }
    const std::vector<SpawnTableDef>& spawnTables() const { return m_spawnTables; }

    // Tier 1 classes, and the specializations of `parent` (tier 2 of a starter, tier 3 of a tier 2).
    std::vector<const ClassDef*> starters() const;
    std::vector<const ClassDef*> specializations(std::string_view parent) const;
    // The chosen line below a starter, from tier 2 down: `spec` is the deepest choice (tier 2 or 3).
    // Empty when `spec` is empty, unknown, or doesn't descend from `starter`.
    std::vector<const ClassDef*> lineage(std::string_view starter, std::string_view spec) const;
    // The next choice open to a line at a level: the tier it would be (2 or 3), or 0 when none.
    int nextChoiceTier(std::string_view starter, std::string_view spec, int level) const;
    // Base stats of a class line at a level: the starter's, then each tier's (and its kit's) on top.
    StatMap classStats(std::string_view starter, std::string_view spec, int level) const;
    // Abilities known at a level by a starter and its line (with kits).
    std::vector<const AbilityDef*> knownAbilities(std::string_view starter, std::string_view spec, int level) const;

private:
    void index();
    ProgressionDef m_progression;
    std::vector<ClassDef> m_classes;
    std::vector<ClassDef> m_kits;
    std::vector<TalentTree> m_talentTrees;
    std::vector<AbilityDef> m_abilities;
    std::vector<StatusDef> m_statuses;
    std::vector<CreatureDef> m_creatures;
    std::vector<SpawnTableDef> m_spawnTables;
    std::unordered_map<u32, size_t> m_abilityHash, m_statusHash, m_creatureHash, m_classHash;
};

} // namespace bq
