#pragma once
// Protocol v6 combat messages (Stage 4; docs/NETWORK_PROTOCOL.md, docs/COMBAT.md).
// Ability, status and class ids travel as 32-bit FNV hashes (ItemDatabase::hashId); content
// loading rejects collisions and the content hash guarantees both sides have the same data.
#include "bq/net/GameMessages.h"

#include <glm/vec3.hpp>

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace bq::net
{

// ---- client -> server -----------------------------------------------------------------------
struct CastRequest
{
    u32 seq = 0;            // client counter, echoed in the CastEvent so prediction can match it
    u32 ability = 0;        // hash
    u32 viewTick = 0;       // server tick the client was rendering (lag compensation)
    glm::vec3 origin{0.0f}; // aim ray (camera through the cursor / crosshair)
    glm::vec3 dir{0.0f, 0.0f, -1.0f};
    NetId hint = 0;         // soft-lock candidate under the cursor (0 = none)
};

// ---- server -> client -----------------------------------------------------------------------
enum class CastPhase : u8 { Start = 0, Complete = 1, Interrupt = 2, Rejected = 3 };

struct CastEvent
{
    NetId caster = 0;
    u32 ability = 0;
    CastPhase phase = CastPhase::Start;
    f32 duration = 0.0f;    // Start: cast / channel time (0 = instant); Complete: cooldown started
    NetId target = 0;
    glm::vec3 point{0.0f};  // where it was aimed (ground AoE centre, projectile direction end)
    u32 seq = 0;            // the caster's CastRequest seq (0 for observers)
    std::string reason;     // Rejected: why ("not enough mana", "out of range")
};

struct CombatEvent
{
    NetId source = 0, target = 0;
    u32 what = 0;           // ability or status hash (0 = creature attack)
    u8 kind = 0;            // HitKind
    f32 amount = 0.0f;
};
struct CombatEvents
{
    std::vector<CombatEvent> events; // at most 64 per message
};

struct ProjectileSpawn
{
    u32 id = 0;
    NetId owner = 0;
    u32 ability = 0;
    glm::vec3 origin{0.0f}, velocity{0.0f};
    f32 gravity = 0.0f;
    f32 maxDistance = 0.0f;
};
struct ProjectileEnd
{
    u32 id = 0;
    glm::vec3 position{0.0f};
    NetId hit = 0; // entity hit (0 = terrain or out of range)
};

struct StatusEntry
{
    u32 status = 0;
    u8 stacks = 1;
    f32 remaining = 0.0f, duration = 0.0f;
};
struct StatusUpdate
{
    NetId entity = 0;
    std::vector<StatusEntry> statuses; // the full set (at most 32)
};

struct CooldownEntry
{
    u32 ability = 0;
    f32 remaining = 0.0f, total = 0.0f;
};
enum CharacterFlag : u8
{
    kCharNeedsClass = 1 << 0,
    kCharCanSpecialize = 1 << 1,
    kCharDevCommands = 1 << 2,
    kCharNoAggro = 1 << 3,
    kCharCanRespec = 1 << 4 /* v21: a Guildmaster offers resets (or Dev commands) */,
    kCharMod = 1 << 5 /* v34: a moderator (docs/MODERATION.md) */,
    kCharAdmin = 1 << 6 /* v34: an admin (kCharMod too) */
};
struct CharacterState
{
    u32 cls = 0, spec = 0;  // class hashes (0 = none yet)
    u8 level = 1;
    u32 xp = 0, xpToNext = 0;
    u8 flags = 0;           // CharacterFlag
    std::vector<u32> abilities;          // known ability hashes
    std::vector<CooldownEntry> cooldowns; // running cooldowns (the client counts them down)
    f32 globalCooldown = 0.0f;            // remaining
    u64 gold = 0;                         // v8
    struct Talent
    {
        u32 talent = 0; // hash of the talent id
        u8 rank = 0;
    };
    std::vector<Talent> talents;          // v21: learned talents (≤ 64)
    u8 respecs = 0;                       // v21: resets in the current window (each doubles the next)
};

inline constexpr size_t kMaxCombatEventsPerMessage = 64;

Packet encode(const CastRequest& m);
Packet encode(const CastEvent& m);
Packet encode(const CombatEvents& m);
Packet encode(const ProjectileSpawn& m);
Packet encode(const ProjectileEnd& m);
Packet encode(const StatusUpdate& m);
Packet encode(const CharacterState& m);

std::optional<CastRequest> decodeCastRequest(std::span<const u8> p);
std::optional<CastEvent> decodeCastEvent(std::span<const u8> p);
std::optional<CombatEvents> decodeCombatEvents(std::span<const u8> p);
std::optional<ProjectileSpawn> decodeProjectileSpawn(std::span<const u8> p);
std::optional<ProjectileEnd> decodeProjectileEnd(std::span<const u8> p);
std::optional<StatusUpdate> decodeStatusUpdate(std::span<const u8> p);
std::optional<CharacterState> decodeCharacterState(std::span<const u8> p);

} // namespace bq::net
