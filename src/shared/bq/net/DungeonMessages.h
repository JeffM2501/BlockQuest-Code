#pragma once
// Stage 5 dungeon and encounter messages (protocol v7). See docs/NETWORK_PROTOCOL.md and
// docs/DUNGEONS.md. Encoders return complete packets; decoders return nullopt on any malformed or
// out-of-range input.
#include "bq/net/GameMessages.h"
#include "bq/net/Protocol.h"

#include <glm/vec3.hpp>

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace bq::net
{

// S->C (reliable): you are now in another realm. Drop every entity and column and build the new
// world: the overworld from the welcome seed, or dungeon `dungeonId` assembled from `seed`.
enum class RealmKind : u8 { Overworld = 0, Dungeon = 1 };
struct RealmChange
{
    u32 realm = 0;
    u32 tick = 0;     // server tick of the change: snapshots from before it are ignored
    RealmKind kind = RealmKind::Overworld;
    std::string dungeonId;
    u64 seed = 0;
    glm::vec3 spawn{0.0f};
    std::string name; // shown in the HUD
    std::vector<std::string> themeTags; // portal theme filter used when assembling the dungeon
};

// S->C (reliable): you're standing in a dungeon entry or exit waiting zone.
// countdown < 0 = you left it; maxMembers == 0 = per-player exit countdown inside a dungeon.
struct PortalGroup
{
    std::string dungeonId;
    std::string name;
    f32 countdown = -1.0f;
    u8 members = 0;
    u8 maxMembers = 5;
    bool heroic = false;   // v23: the group goes in Heroic (docs/DUNGEONS.md#heroic)
    bool canHeroic = false; // v23: every member is level 30, and you may choose (a party's leader, or anyone)
    bool exiting() const { return maxMembers == 0 && countdown >= 0.0f; }
};

// S->C (reliable): the dungeon's boss encounter, for the boss frame.
struct EncounterState
{
    NetId boss = 0;
    u8 phase = 0;     // 0 = not started
    bool sealed = false;
    bool cleared = false;
    std::string name;
};

// S->C (reliable): a creature shouts (boss scripts' bq.say).
inline constexpr size_t kMaxYellLength = 160;
struct CreatureYell
{
    NetId creature = 0;
    std::string text;
};

// S->C (reliable, Dev servers only): a creature's current nav path, for the debug overlay.
inline constexpr size_t kMaxDebugPathPoints = 48;
struct DebugPath
{
    NetId creature = 0;
    std::vector<glm::vec3> points;
};

Packet encode(const RealmChange& m);
Packet encode(const PortalGroup& m);
Packet encode(const EncounterState& m);
Packet encode(const CreatureYell& m);
Packet encode(const DebugPath& m);
std::optional<RealmChange> decodeRealmChange(std::span<const u8> p);
std::optional<PortalGroup> decodePortalGroup(std::span<const u8> p);
std::optional<EncounterState> decodeEncounterState(std::span<const u8> p);
std::optional<CreatureYell> decodeCreatureYell(std::span<const u8> p);
std::optional<DebugPath> decodeDebugPath(std::span<const u8> p);

} // namespace bq::net
