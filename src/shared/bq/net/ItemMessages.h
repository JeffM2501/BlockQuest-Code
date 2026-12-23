#pragma once
// Protocol v4 gameplay messages (Stage 3): player actions, inventory replication, stats,
// gathering progress, single-voxel block updates and replicated gear appearance.
// Byte layouts: docs/NETWORK_PROTOCOL.md. All of these travel on reliable channels.
//
// Item ids travel as strings inside inventory messages (owner only, low rate) and as 32-bit
// FNV hashes inside EntityAppearance (broadcast to everyone nearby). Clients and servers have the
// same item data because the content hash matched at the handshake.
#include "bq/items/ActionBar.h"
#include "bq/items/Bank.h"
#include "bq/items/Inventory.h"
#include "bq/model/AppearanceCatalog.h"
#include "bq/net/GameMessages.h"

#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace bq
{
class BinaryWriter;
class BinaryReader;
} // namespace bq

namespace bq::net
{

// ---- client -> server -----------------------------------------------------------------------
enum class ActionKind : u8
{
    Move = 1,        // ints: from, to, count (0 = all)
    Equip = 2,       // ints: bag slot
    Unequip = 3,     // ints: equipment ref (kEquipBase + i)
    Discard = 4,     // ints: slot, count (0 = all)
    Refine = 10,     // strs: recipe id, [add-in item ids...]; ints: [quantity, default 1]
    CraftPart = 11,  // strs: part id, material id; ints: [quantity, default 1]
    Assemble = 12,   // strs: gear id; ints: bag slot per part slot (-1 = empty optional), [quantity, default 1]
    Upgrade = 13,    // ints: gear ref
    Affix = 14,      // ints: gear ref, rune slot
    GatherStart = 20, // ints: x, y, z
    GatherStop = 21,
    UseBlock = 22,    // ints: x, y, z, [autoLoot: 1/0, default 1] (open a loot chest / use block)
    PlaceProp = 23,   // ints: bag slot, x, y, z
    PickupProp = 24,  // ints: x, y, z
    Talk = 25,        // ints: npc entity id: its quests, else its shop               (v15)
    UseItem = 26,     // ints: bag slot (an item that gives a quest: read it)         (v15)
    Bind = 27,        // ints: npc entity id (one whose creature `binds`): respawn here (v17)
    SetBarSlot = 30,   // ints: bar slot; strs: kind ("", "action", "item"), id   (v5)
    SwapBarSlots = 31, // ints: bar slot a, bar slot b                           (v5)
    Respawn = 40,      // dead: come back at the spawn point now                 (v6)
    SpawnCreature = 41, // Dev servers (--dev-commands): strs: creature id        (v6)
    ChooseClass = 42,  // strs: starter class id (once; Dev servers may change it) (v6)
    ChooseSpec = 43,   // strs: specialization id, at the specialization level  (v6)
    SetLevel = 44,     // Dev: ints: level                                       (v6)
    ResetClass = 45,   // Dev: back to no class, start level                    (v6)
    LeaveInstance = 46, // in a dungeon: back to the portal you came through     (v7)
    JoinInstance = 47,  // party members (Dev: anyone): strs: player name: join their dungeon (v7)
    ReturnToSpawn = 48, // Dev: back to the world spawn point (leaves a dungeon)    (v9)
    SetTimeOfDay = 49,  // Dev: ints: hour (0..23), minute (0..59)                 (v12)
    // Stage 6A social and economy (v8; docs/SOCIAL.md).
    PartyInvite = 50,   // strs: player name
    PartyRespond = 51,  // ints: 1 accept / 0 decline (the newest invite)
    PartyLeave = 52,
    PartyKick = 53,     // leader: strs: player name
    PartyPromote = 54,  // leader: strs: player name
    TradeRequest = 60,  // strs: player name (within 5 m)
    TradeRespond = 61,  // ints: 1 accept / 0 decline
    TradeOffer = 62,    // ints: gold (0..2^31-1), then up to 8 pairs (bag slot, count; 0 = the whole stack) (v9)
    TradeAccept = 63,   // lock in the current offers
    TradeCancel = 64,
    VendorOpen = 70,    // ints: vendor entity id
    VendorBuy = 71,     // ints: vendor entity, stock index, count, price seen (Stage 13: checked on resale items)
    VendorSell = 72,    // ints: vendor entity, bag slot, count (0 = all)
    VendorBuyback = 73, // ints: vendor entity, buyback index
    VendorRepair = 74,  // ints: vendor entity (one that repairs), gear ref (-1 = everything worn and in the bag) (v16)
    DuelRequest = 80,   // strs: player name
    DuelRespond = 81,   // ints: 1 accept / 0 decline
    DuelForfeit = 82,
    SetLook = 90,       // v14: strs[0] = serialized CharacterLook JSON
    // Quests (v15; docs/QUESTS.md): from the quest dialog the server last sent (QuestOffer).
    QuestAccept = 100,  // strs: quest id
    QuestComplete = 101, // strs: quest id; ints (v18, optional): the choose_one reward picked (from 0)
    QuestAbandon = 102, // strs: quest id (from the quest log)
    // Personal bank (v16; Stage 9, items/Bank.h). Refs: bag 0..35, bank kBankBase + index.
    BankOpen = 110,     // ints: banker entity id
    BankMove = 111,     // ints: from ref, to ref, count (0 = all); bag <-> bank or within the bank
    BankBuyTab = 112,   // the next tab, for game.json bank.tab_prices
    BankClose = 113,
    BankDeposit = 114,  // ints: bag slot: into the bank, merging into stacks first, then the first empty slot
    // Stage 10 (v17; docs/WORLD_MAP_AND_TRAVEL.md#caravans).
    CaravanOpen = 120,   // ints: Caravan Master entity id: the travel window (CaravanState)
    CaravanTravel = 121, // ints: town region x, z: pay the fee and go there
    CaravanClose = 122,
    SetSkill = 123,      // Dev: ints: level; strs: skill id ("" = every skill) (docs/SKILLS.md)
    // Stage 11 (v18; docs/FACTIONS.md#reputation).
    SetReputation = 124, // Dev: ints: standing; strs: faction id ("" = every faction with reputation)
    PriestHeal = 125,    // ints: priest entity id: full health and mana, harmful statuses gone; once per cooldown (v18)
    DialogueChoose = 126, // ints: npc entity id, choice index (DialogueState): say it (v18; docs/DIALOGUE.md)
    // ints: Artificer entity id, EquipSlot, focus, second focus (-1 = none): one voucher for a piece
    // of rolled gear (v18; docs/ITEMS_AND_CRAFTING.md#rolled-gear)
    Commission = 127,
    // Stage 12 (v19; docs/SOCIAL.md#friends-and-ignore). strs: a player's name (online or not).
    FriendAdd = 128,
    FriendRemove = 129,
    IgnoreAdd = 130,
    IgnoreRemove = 131,
    // strs: part of a name, a class id ("" = any), a company tag ("" = any); ints: lowest and
    // highest level (0 = any). The answer is a WhoList (v19; docs/SOCIAL.md#who).
    WhoQuery = 132,
    // Stage 12 (v19; docs/SOCIAL.md#mail). ints: a letter's id. Sending is its own message (MailSend).
    MailTake = 133,   // take everything a letter carries (gold and items), or nothing if it doesn't fit
    MailRead = 134,   // mark it read
    MailDelete = 135, // delete it (only once it carries nothing)
    MailReturn = 136, // send it back to whoever sent it, unread
    // Stage 12 companies (v19; docs/SOCIAL.md#companies).
    CompanyCharter = 137, // ints: the registrar's entity; strs: name, tag (costs game.json companies.charter_cost)
    CompanyInvite = 138,  // strs: player name (Officer and up)
    CompanyRespond = 139, // ints: 1 join / 0 decline (the newest invite)
    CompanyLeave = 140,
    CompanyKick = 141,    // strs: player name (Officer and up; a lower rank only)
    CompanyDisband = 142, // the Leader
    CompanyPromote = 143, // strs: player name: one rank up, still below yours (game.json ranks' "promote")
    CompanyDemote = 144,  // strs: player name: one rank down (a lower rank than yours; "promote")
    CompanyLead = 145,    // strs: player name: the Leader hands on leadership and becomes an Officer
    CompanyNote = 146,    // strs: player name, note (<= 60 bytes; yours, or a lower rank's with "notes")
    CompanyMotd = 147,    // strs: the message of the day in up to four 64-byte pieces, joined in order (<= 200 bytes, "" clears; ranks' "motd")
    CompanyDeposit = 148, // ints: gold: from your purse into the company's (any member)
    CompanyLease = 149,   // ints: the Hall Clerk: lease its hall for companies.hall_down from the company purse (ranks' "hall")
    CompanyRelease = 150, // give up the company's hall (ranks' "hall")
    CompanyVaultOpen = 152,  // ints: x, y, z: a company_vault block in your company's hall
    CompanyVaultMove = 153,  // ints: from ref, to ref, count (0 = all): bag <-> vault (kVaultBase + index) or within it; out of it counts against ranks' "withdraw_items"
    CompanyWithdraw = 154,   // ints: gold: from the purse, at the open vault (ranks' "withdraw_gold" a day)
    CompanyVaultClose = 155,
    SetNoAggro = 151,     // Dev: ints: 1 on / 0 off (omit to toggle): hostile mobs ignore players
    DevGold = 156,        // Dev: ints: gold to add to your purse (Stage 12 play test: charters, halls, postage)
    // Stage 13 the market (v20; docs/SOCIAL.md#the-market). ints[0] is always a Broker's entity id
    // within reach; the answer to all but MarketClose is a MarketState.
    MarketOpen = 157,   // your listings
    // ints: page (from 0), sort (0 cheapest each, 1 newest, 2 ending soonest), equip slot (-1 any;
    // EquipSlot 1-8), lowest and highest tier (0 = any), lowest and highest price for the lot (0 =
    // any); strs: part of an item's name, a trade category, a trade kind ("" = any). Milestone 6.
    MarketSearch = 158,
    MarketList = 159,   // ints: bag slot, count (0 = the whole stack), price for the lot, days (one of game.json market.days)
    MarketCancel = 160, // ints: listing id: back to your bag, or by mail when it doesn't fit; the fee isn't refunded
    MarketBuy = 161,    // ints: listing id, the price you saw: to your bag, or by mail when it doesn't fit
    MarketClose = 162,
    MarketPrices = 163, // ints: bag slot: the recent sales of what it holds, in the next MarketState (milestone 6)
    // Stage 13 milestone 7, Bazaar stalls (docs/SOCIAL.md#bazaar-stalls). The first int is the
    // Bazaar Steward or stall merchant you are at.
    BazaarOpen = 164, // ints: npc
    StallRent = 165,  // ints: Steward, stall number, days
    StallRenew = 166, // ints: Steward, days
    StallGiveUp = 167, // ints: Steward: the goods come back by mail
    StallStock = 168, // ints: Steward or your stall's merchant, bag slot, count (0 = all), price for the lot
    StallTake = 169,  // ints: Steward or your stall's merchant, listing id: back to the bag
    StallBuy = 170,   // ints: stall merchant, listing id, the price seen
    BazaarClose = 171,
    // Milestone 9, consignment (docs/SOCIAL.md#consignment). The first int is the Consigner.
    ConsignOpen = 172,  // ints: Consigner, page (of everything left with it, cheapest each first)
    ConsignLeave = 173, // ints: Consigner, bag slot, count (0 = all), price for the lot
    ConsignTake = 174,  // ints: Consigner, listing id: one of yours back to the bag
    ConsignBuy = 175,   // ints: Consigner, listing id, the price seen
    ConsignClose = 176,
    DevMarketTick = 177, // Dev: the NPC market runs once now (milestone 10; /market tick)
    DevEconomy = 178,    // Dev: gold made and sunk, as system chat lines (milestone 11; /economy)
    // Stage 14 milestone 2: talents (docs/CLASSES_AND_ABILITIES.md#talents).
    TalentLearn = 179,   // strs: talent id: one more rank (v21)
    TalentReset = 180,   // ints: what (0 talents, 1 talents and the tier 3 choice, 2 everything from tier 2), the gold you saw: at the Guildmaster offering resets (Dev: anywhere) (v21)
    // v22: corpse and chest loot dialog.
    LootCreature = 181,  // ints: creature entity id, [autoLoot: 1/0, default 1]
    LootTake = 182,      // ints: loot item id (0 = gold, >0 = item id) from currently open loot
    LootAll = 183,       // take all gold and items from currently open loot
    LootClose = 184,     // close currently open loot dialog
    // v23 (Stage 15): in a dungeon's waiting room: ints: 1 Heroic / 0 normal (docs/DUNGEONS.md#heroic)
    PortalMode = 185,
    // v24 (Stage 15): party loot (docs/SOCIAL.md#loot-modes).
    PartyLootMode = 186, // leader: ints: LootMode; strs: [the looter's name] (Group; "" = the leader)
    LootVote = 187,      // ints: group loot box id, item id, LootVote (Pass, Greed or Need)
    // v25 (Stage 15): raids, ready checks and target markers (docs/SOCIAL.md#raids).
    RaidForm = 188,      // party leader: your party becomes a raid
    RaidInvite = 189,    // raid leader or assistant: strs: a party leader's name (their party joins)
    RaidRespond = 190,   // party leader: ints: 1 accept / 0 decline (the newest raid invite)
    RaidLeave = 191,     // party leader: your party leaves its raid
    RaidPromote = 192,   // raid leader: strs: a raid member's name: they lead the raid
    RaidAssist = 193,    // raid leader: strs: name; ints: 1 make assistant / 0 not
    ReadyCheck = 194,    // party leader, or raid leader or assistant: start a ready check
    ReadyAnswer = 195,   // ints: 1 ready / 0 not ready
    SetMarker = 196,     // party leader, or raid leader or assistant: ints: creature, TargetMarker (0 clears)
    // Stage 15 milestone 10: fishing (v27; docs/SKILLS.md#fishing). A rod must be held.
    FishCast = 197,      // ints: x, y, z of a water cell within reach
    FishHook = 198,      // a bite: hook it (within the hook window)
    FishReel = 199,      // ints: 1 pulling / 0 easing off
    FishStop = 200,      // reel the line in (a cast, a bite or a fish on the line)
    // Stage 15 milestone 11 (v28; docs/ACHIEVEMENTS.md#titles).
    SetTitle = 201,      // strs: a title an achievement of yours gives ("" wears none)
    // Stage 17 (v36; docs/SETTINGS.md#view-distance).
    ViewDistance = 202,  // ints: chunk columns to stream around you (the server clamps it, as in the hello)
};
const char* nameOf(ActionKind k);

// Slot contents in the InventoryUpdate encoding (also used by TradeState / VendorStock).
void writeSlotContent(BinaryWriter& w, const SlotContent& c);
bool readSlotContent(BinaryReader& r, SlotContent& out);

inline constexpr size_t kMaxActionInts = 32; // room for trade offers and full SetLook payloads
inline constexpr size_t kMaxActionStrings = 4;
inline constexpr size_t kMaxIdLength = 64;

struct PlayerAction
{
    u32 requestId = 0;
    ActionKind kind = ActionKind::Move;
    std::vector<i32> ints;
    std::vector<std::string> strs;
    i32 intAt(size_t i, i32 fallback = 0) const { return i < ints.size() ? ints[i] : fallback; }
    std::string strAt(size_t i) const { return i < strs.size() ? strs[i] : std::string(); }
};

// ---- server -> client -----------------------------------------------------------------------
struct ActionResult
{
    u32 requestId = 0;
    bool ok = false;
    std::string message; // error, or what happened ("Crafted Iron Sword")
};

struct InventorySlotUpdate
{
    i32 ref = 0; // 0..35 bag, kEquipBase + 0..8 equipment
    SlotContent content;
};

// InventoryState (full, on join) and InventoryDelta (changed slots) share this layout.
struct InventoryUpdate
{
    bool full = false;
    std::vector<InventorySlotUpdate> slots;
};

struct PlayerStats
{
    std::map<std::string, f32> stats;
};

enum class GatherState : u8 { Active = 0, Done = 1, Cancelled = 2 };

struct GatherProgress
{
    i32 x = 0, y = 0, z = 0;
    f32 progress = 0.0f; // 0..1
    f32 seconds = 0.0f;  // total time for this node with the player's gather speed
    GatherState state = GatherState::Active;
    std::string message; // why it was cancelled, or what dropped
};

struct BlockUpdate
{
    i32 x = 0, y = 0, z = 0;
    u32 voxel = 0; // Voxel::bits
};

struct AppearancePart
{
    u32 part = 0, material = 0; // id hashes
    friend bool operator==(const AppearancePart&, const AppearancePart&) = default;
};

struct AppearanceSlot
{
    u8 slot = 0;  // equipment index 0..8
    u32 gear = 0; // gear template hash
    u8 upgrade = 0;
    std::vector<AppearancePart> parts;
    friend bool operator==(const AppearanceSlot&, const AppearanceSlot&) = default;
};

struct EntityAppearance
{
    NetId id = 0;
    u32 light = 0; // RGBA glow colour, 0 = none
    f32 lightRadius = 0.0f;
    std::vector<AppearanceSlot> slots;
    std::optional<model::CharacterLook> look; // v14: player layered face/hair/accessory look
    std::string tag; // Stage 12: a player's company tag ("" = none, <= 4), shown before the name on nameplates
    std::string title; // v28 (Stage 15): the title they wear ("" = none, <= 24), shown under the name
    u32 mount = 0;   // v26 (Stage 15): the riding status's id hash, 0 = on foot (docs/ITEMS_AND_CRAFTING.md#mounts)
    bool gm = false; // v34 (Stage 16): a moderator with /gm on: [GM] before the name
    friend bool operator==(const EntityAppearance&, const EntityAppearance&) = default;
};

struct ServerMessage
{
    std::string text; // toast / chat line (Lua bq.message, loot, etc.)
    bool banner = false; // v34 (Stage 16): a server announcement, shown as a banner
};

// The owner's whole action bar: on join and after every accepted edit (12 small entries).
struct ActionBarState
{
    ActionBar bar;
};

// The owner's bank while its window is open (v16; Stage 9). Sent on opening and after every
// change; banker 0 closes the window.
struct BankState
{
    NetId banker = 0;
    u8 tabs = 0;          // usable tabs (36 slots each)
    u8 maxTabs = 0;       // tabs that can be had (start + the prices in game.json)
    u32 nextTabPrice = 0; // 0 = no more tabs to buy
    std::vector<InventorySlotUpdate> slots; // non-empty slots; ref = kBankBase + index
};

// v22: currently open loot dialog (corpse or lootable block). source == None closes it.
enum class LootSource : u8 { None = 0, Creature = 1, Block = 2 };

struct LootItem
{
    u32 id = 0; // unique per entry in the current loot pool (0 is reserved for gold)
    SlotContent content;
};

inline constexpr size_t kMaxLootItems = 32;

// S->C (v27): your fishing line. Sent when its phase changes and 10 times a second while reeling;
// phase None ends it (the reason comes as a message).
enum class FishPhase : u8
{
    None,
    Waiting, // the bobber is in the water
    Bite,    // hook it now
    Reeling, // pull, and ease off when the line strains
};
struct FishingState
{
    FishPhase phase = FishPhase::None;
    glm::vec3 bobber{0.0f};
    f32 tension = 0.0f, progress = 0.0f; // 0..1 while reeling (tension 1 snaps the line)
    f32 timeLeft = 0.0f;                 // the bite's window, or the reel's limit
    bool pulling = false;
    friend bool operator==(const FishingState&, const FishingState&) = default;
};

struct LootState
{
    LootSource source = LootSource::None;
    NetId entity = 0;
    i32 x = 0, y = 0, z = 0;
    std::string title;
    u32 gold = 0;
    std::vector<LootItem> items;
};

// v24 (Stage 15): the group loot box (docs/SOCIAL.md#the-group-loot-box). A party in Group mode
// puts a kill's better items in a box; every member near it votes on each, and the server rolls.
// Sent to each voter whenever a box of theirs changes, whole (no boxes = none open).
enum class LootVote : u8 { None = 0, Pass = 1, Greed = 2, Need = 3 };
inline constexpr size_t kMaxGroupLootBoxes = 8;

struct GroupLootEntry
{
    u32 id = 0; // unique in its box
    SlotContent content;
    LootVote mine = LootVote::None;
    u8 votes = 0; // voters who have voted on it
};

struct GroupLootBox
{
    u32 id = 0;
    std::string title; // the creature's name
    f32 timeLeft = 0.0f; // seconds when sent
    u8 voters = 0;
    std::vector<GroupLootEntry> items;
};

struct GroupLootState
{
    std::vector<GroupLootBox> boxes;
};

// Build an appearance from an inventory's equipment.
EntityAppearance appearanceOf(NetId id, const Inventory& inv, u32 light, f32 lightRadius);

Packet encode(const PlayerAction& m);
Packet encode(const ActionResult& m);
Packet encode(const InventoryUpdate& m);
Packet encode(const PlayerStats& m);
Packet encode(const GatherProgress& m);
Packet encode(const BlockUpdate& m);
Packet encode(const EntityAppearance& m);
Packet encode(const ServerMessage& m);
Packet encode(const ActionBarState& m);
Packet encode(const BankState& m);
Packet encode(const LootState& m);
Packet encode(const GroupLootState& m);

std::optional<PlayerAction> decodePlayerAction(std::span<const u8> p);
std::optional<ActionResult> decodeActionResult(std::span<const u8> p);
std::optional<InventoryUpdate> decodeInventoryUpdate(std::span<const u8> p); // State or Delta
std::optional<PlayerStats> decodePlayerStats(std::span<const u8> p);
std::optional<GatherProgress> decodeGatherProgress(std::span<const u8> p);
std::optional<BlockUpdate> decodeBlockUpdate(std::span<const u8> p);
std::optional<EntityAppearance> decodeEntityAppearance(std::span<const u8> p);
std::optional<ServerMessage> decodeServerMessage(std::span<const u8> p);
std::optional<ActionBarState> decodeActionBarState(std::span<const u8> p);
std::optional<BankState> decodeBankState(std::span<const u8> p);
std::optional<LootState> decodeLootState(std::span<const u8> p);
Packet encode(const FishingState& m);
std::optional<FishingState> decodeFishingState(std::span<const u8> p);
std::optional<GroupLootState> decodeGroupLootState(std::span<const u8> p);

} // namespace bq::net
