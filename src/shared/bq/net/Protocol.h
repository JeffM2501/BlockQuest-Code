#pragma once
// Wire protocol. Every packet = u8 MessageType + BinaryWriter payload.
// Bump kProtocolVersion on any incompatible change. See docs/NETWORK_PROTOCOL.md.
#include "bq/core/Types.h"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bq::net
{

inline constexpr u32 kProtocolVersion = 38; // 4: Stage 3 items; 5: action bar; 6: Stage 4 combat; 7: Stage 5 dungeons; 8: Stage 6A persistence & social; 9: trade counts; 10: breath; 11: climbing, exhaustion; 12: world time; 13: auto-climb; 14: layered appearance; 15: quests; 16: bank, gear durability; 17: bind points, recall, map state; 18: reputation; 19: friends and ignore, /who; 20: Stage 13 economy; 21: Stage 14 three class tiers; 22: lootable corpses and loot dialog; 23: Heroic dungeons; 24: party loot modes and the group loot box; 25: raids, ready checks, target markers; 26: mounts; 27: fishing; 28: achievements and titles; 29: Stage 16 encrypted session (key exchange, sealed packets); 30: Master Server session token in the hello; 31: the character lobby (CharacterActionResult reason); 32: class and look on create, each character's look and gear in the list; 33: claiming a key file's character; 38: input batches send only what changed
inline constexpr u16 kDefaultPort = 27015;
inline constexpr u32 kMaxPlayers = 128;
inline constexpr size_t kMaxPlayerNameLength = 32;
inline constexpr size_t kMaxAppearanceBlob = 2048; // v32: an encoded EntityAppearance in the lobby messages

// ENet channels.
enum class Channel : u8
{
    Control = 0, // reliable: handshake, session control
    State = 1,   // unreliable sequenced: movement / entity snapshots (Stage 2)
    Stream = 2,  // reliable: chunk streaming (Stage 1/2)
    Count = 3,
};

// Sent as ENet disconnect `data`.
enum class DisconnectReason : u32
{
    Unknown = 0,
    ClientQuit = 1,
    VersionMismatch = 2,
    ContentMismatch = 3,
    ServerFull = 4,
    Timeout = 5,
    ServerShutdown = 6,
    BadMessage = 7,
    NameTaken = 8,     // v8: the name belongs to another account key
    AlreadyOnline = 9, // v8: this character is already in the world
    AuthFailed = 10,   // Master Server rejected session token
    TokenExpired = 11, // Master Server session token expired
    UntrustedServer = 12, // v29: the client refused the server's identity key (ADR-0031)
    CharacterLimit = 13,  // v30: a new character would pass this server's characters per account
    Kicked = 14,          // v34: a moderator disconnected them
    Banned = 15,          // v34: this account or address is banned (docs/MODERATION.md)
    TooManyRequests = 16, // v35: this address connects or fails to sign in too often
};
const char* nameOf(DisconnectReason r);

enum class MessageType : u8
{
    // Handshake (this file).
    ClientHello = 1,
    ServerWelcome = 2,
    ServerReject = 3,
    // v29 (Stage 16, ADR-0031): the key exchange, the only messages sent unencrypted (with a
    // ServerReject for a version mismatch or a refused exchange).
    ClientKeyExchange = 4,
    ServerKeyExchange = 5,
    // In-session game messages (GameMessages.h).
    InputBatch = 10,
    Snapshot = 11,
    EntitySpawn = 12,
    EntityDespawn = 13,
    ColumnInfo = 14,
    ChunkData = 15,
    ColumnUnload = 16,
    ChunkRequest = 17,
    ServerCorrection = 18,
    // Stage 3 gameplay (ItemMessages.h).
    PlayerAction = 20,
    ActionResult = 21,
    InventoryState = 22,
    InventoryDelta = 23,
    PlayerStats = 24,
    GatherProgress = 25,
    BlockUpdate = 26,
    EntityAppearance = 27,
    ServerMessage = 28,
    ActionBarState = 29, // v5 (ItemMessages.h)
    // Stage 4 combat (CombatMessages.h), v6.
    CastRequest = 40,
    CastEvent = 41,
    CombatEvents = 42,
    ProjectileSpawn = 43,
    ProjectileEnd = 44,
    StatusUpdate = 45,
    CharacterState = 46,
    // Stage 5 dungeons (DungeonMessages.h), v7.
    RealmChange = 50,
    PortalGroup = 51,
    EncounterState = 52,
    CreatureYell = 53,
    DebugPath = 54,
    // Stage 6A social and economy (SocialMessages.h), v8.
    ChatSend = 60,
    ChatMessage = 61,
    PartyState = 62,
    PartyInvite = 63,
    TradeState = 64,
    VendorStock = 65,
    DuelState = 66,
    WorldTime = 67, // v12: the day and night clock
    // Quests (v15; QuestMessages.h, docs/QUESTS.md).
    QuestLogState = 70,
    QuestOffer = 71,
    // Stage 9 (v16; ItemMessages.h).
    BankState = 72,
    // Stage 10 (v17; MapMessages.h).
    MapState = 73,
    CaravanState = 74, // the Caravan Master's travel window
    SkillState = 75,   // gathering and crafting skills (SkillMessages.h)
    RecipeState = 76,  // learned recipes (SkillMessages.h)
    RepState = 77,     // Stage 11: standing with each faction (FactionMessages.h)
    DialogueState = 78, // Stage 11: a node of an npc's dialogue tree (QuestMessages.h)
    FriendsState = 79,  // Stage 12 (v19): your friends (online or not) and ignore list (SocialMessages.h)
    WhoList = 80,       // Stage 12 (v19): the answer to WhoQuery: who is online (SocialMessages.h)
    MailSend = 81,      // Stage 12 (v19): C->S: send a letter (SocialMessages.h; answered by an ActionResult)
    MailState = 82,     // Stage 12 (v19): S->C: your mailbox
    CompanyState = 83,  // Stage 12 (v19): S->C: your company and its roster, or the charter form (SocialMessages.h)
    CompanyInvite = 84, // Stage 12 (v19): S->C: someone invites you to their company (answer with CompanyRespond)
    CompanyVault = 85,  // Stage 12 (v19): S->C: the company vault you have open, its purse, your limits and its log
    MarketState = 86,   // Stage 13 (v20): S->C: the market at the Broker you have open: your listings or a search (SocialMessages.h)
    BazaarState = 87,   // Stage 13 (v20): S->C: the Bazaar Steward's or a stall merchant's window (SocialMessages.h)
    StallShow = 88,     // Stage 13 (v20): S->C: the rented Bazaar stalls near you: signs and counters (SocialMessages.h)
    ConsignState = 89,  // Stage 13 (v20): S->C: the Consigner's window (SocialMessages.h)
    LootState = 90,     // v22: S->C: loot dialog for a corpse or lootable block (ItemMessages.h)
    GroupLootState = 91, // v24 (Stage 15): S->C: your party's group loot boxes, to vote on (ItemMessages.h)
    RaidState = 92,       // v25 (Stage 15): S->C: your raid: its parties and members (SocialMessages.h)
    ReadyCheckState = 93, // v25: S->C: a ready check and the answers so far (SocialMessages.h)
    MarkerState = 94,     // v25: S->C: the target markers your party or raid sees (SocialMessages.h)
    // Character-select lobby (Milestone 3).
    CharacterList = 95,         // S->C: player's character slots + server maxSlots (default 4)
    CharacterSelect = 96,       // C->S: pick an existing character to enter the world
    CharacterCreate = 97,       // C->S: create a new character slot
    CharacterDelete = 98,       // C->S: delete one of the player's characters
    CharacterActionResult = 99, // S->C: result of create/delete/select
    FishingState = 100,         // v27 (Stage 15): S->C: your fishing line (ItemMessages.h)
    AchievementState = 101,     // v28 (Stage 15): S->C: your achievements and title (QuestMessages.h)
    CharacterClaim = 102,       // v33 (Stage 16): C->S, in the lobby: take over a key file's character
    ModCommand = 103,           // v34 (Stage 16): C->S: a moderator's command line (SocialMessages.h)
};

inline constexpr size_t kAccountKeySize = 32;
inline constexpr size_t kMaxSessionTokenLength = 256;

struct ClientHello
{
    u32 protocolVersion = kProtocolVersion;
    u64 contentHash = 0; // hash of assets the client loaded (game.json etc.)
    std::string playerName;
    u8 streamRadius = 12;   // chunk columns the client wants streamed (server clamps)
    bool hasDebugSpawn = false; // honoured only by servers started with --allow-debug-spawn
    f32 debugSpawnX = 0.0f, debugSpawnZ = 0.0f;
    // v8: the client's secret for this server (ADR-0023). The first key a name connects with
    // claims it; later connections must present the same key. All zero = no key (refused when the
    // server requires one).
    std::array<u8, kAccountKeySize> accountKey{};
    // v30 (Stage 16): the Master Server session token, on servers run with --auth master (sent
    // only inside the encrypted session). Empty on key-file servers.
    std::string sessionToken;
};

struct ServerWelcome
{
    u32 clientId = 0;
    u32 tickRate = 20;
    u64 serverTick = 0;
    u64 worldSeed = 0;
    std::string serverName;
    u16 entityId = 0;          // the client's own player entity (NetId)
    f32 spawnX = 0.0f, spawnY = 0.0f, spawnZ = 0.0f;
    f32 spawnYaw = 0.0f;       // v37: which way it faces
    f32 aoiRadius = 128.0f;
    u8 streamRadius = 12;      // radius the server will actually stream
    bool allowFly = false;
};

struct ServerReject
{
    DisconnectReason reason = DisconnectReason::Unknown;
    std::string message;
};

// v29: the client's first message. The version sits where ClientHello's did, so a server can
// still answer VersionMismatch to any client.
struct ClientKeyExchange
{
    u32 protocolVersion = kProtocolVersion;
    std::array<u8, 32> ephemeral{}; // the client's one-use X25519 key
};

// v29: the server's answer: its one-use key, its identity key, and its signature over both
// one-use keys (crypto::exchangeTranscript). Everything after this is sealed.
struct ServerKeyExchange
{
    std::array<u8, 32> ephemeral{};
    std::array<u8, 32> identity{};
    std::array<u8, 64> signature{};
};

struct CharacterEntry
{
    std::string key;  // folded character name (unique id on this server)
    std::string name; // display name
    std::string cls;  // class id (empty if not chosen yet)
    u16 level = 1;
    // v32: an encoded EntityAppearance (ItemMessages.h; its id 1): the look and the gear worn,
    // for the select screen to draw. Empty: none known.
    std::vector<u8> appearance;
};

struct CharacterList
{
    u8 maxSlots = 4;
    std::vector<CharacterEntry> characters;
};

struct CharacterSelect
{
    std::string key;
};

struct CharacterCreate
{
    std::string name;
    std::string cls; // v32: a starter class's id ("" = choose in the world)
    // v32: an encoded EntityAppearance (its id 1) carrying the chosen look (empty = a look from
    // the name).
    std::vector<u8> appearance;
};

struct CharacterDelete
{
    std::string key;
};

// v33: a character made with a key file (ADR-0023) moves to the signed-in player. `accountKey` is
// that key file's 32 bytes, as a key-mode hello carries it.
struct CharacterClaim
{
    std::string name;
    std::array<u8, kAccountKeySize> accountKey{};
};

struct CharacterActionResult
{
    bool ok = false;
    std::string message;
    // v31: why it failed (NameTaken, CharacterLimit, AlreadyOnline, BadMessage), so a client
    // picking a character by itself can stop with the same reason a refused hello gives.
    DisconnectReason reason = DisconnectReason::Unknown;
};

using Packet = std::vector<u8>;

Packet encode(const ClientHello& m);
Packet encode(const ServerWelcome& m);
Packet encode(const ServerReject& m);
Packet encode(const ClientKeyExchange& m);
Packet encode(const ServerKeyExchange& m);
Packet encode(const CharacterList& m);
Packet encode(const CharacterSelect& m);
Packet encode(const CharacterCreate& m);
Packet encode(const CharacterDelete& m);
Packet encode(const CharacterClaim& m);
Packet encode(const CharacterActionResult& m);

std::optional<MessageType> peekType(std::span<const u8> packet);
// Protocol version of a ClientHello or ClientKeyExchange without decoding the rest, so a server
// can answer VersionMismatch even when the layout changed between versions.
std::optional<u32> peekHelloVersion(std::span<const u8> packet);
std::optional<ClientHello> decodeClientHello(std::span<const u8> packet);
std::optional<ServerWelcome> decodeServerWelcome(std::span<const u8> packet);
std::optional<ServerReject> decodeServerReject(std::span<const u8> packet);
std::optional<ClientKeyExchange> decodeClientKeyExchange(std::span<const u8> packet);
std::optional<ServerKeyExchange> decodeServerKeyExchange(std::span<const u8> packet);
std::optional<CharacterList> decodeCharacterList(std::span<const u8> packet);
std::optional<CharacterSelect> decodeCharacterSelect(std::span<const u8> packet);
std::optional<CharacterCreate> decodeCharacterCreate(std::span<const u8> packet);
std::optional<CharacterDelete> decodeCharacterDelete(std::span<const u8> packet);
std::optional<CharacterClaim> decodeCharacterClaim(std::span<const u8> packet);
std::optional<CharacterActionResult> decodeCharacterActionResult(std::span<const u8> packet);
std::optional<ServerWelcome> decodeServerWelcome(std::span<const u8> packet);
std::optional<ServerReject> decodeServerReject(std::span<const u8> packet);

} // namespace bq::net
