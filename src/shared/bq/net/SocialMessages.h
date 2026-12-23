#pragma once
// Stage 6A social and economy messages (protocol v8): chat, parties, trade, vendors and duels;
// and the world clock (v12).
// See docs/NETWORK_PROTOCOL.md and docs/SOCIAL.md. Encoders return complete packets; decoders
// return nullopt on any malformed or out-of-range input.
#include "bq/net/GameMessages.h"
#include "bq/net/ItemMessages.h"
#include "bq/net/Protocol.h"

#include <glm/vec3.hpp>

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace bq::net
{

inline constexpr size_t kMaxChatLength = 200;     // bytes of UTF-8
inline constexpr size_t kMaxPartySize = 5;
inline constexpr size_t kMaxTradeSlots = 8;
inline constexpr size_t kMaxVendorItems = 48;
inline constexpr size_t kMaxBuyback = 10;
inline constexpr size_t kMaxFriends = 100; // Stage 12: per account, each list
inline constexpr size_t kMaxIgnores = 100;
inline constexpr size_t kMaxWhoRows = 50; // a WhoList shows at most this many (and says how many matched)
// Stage 12 mail (docs/SOCIAL.md#mail).
inline constexpr size_t kMailSubjectMax = 60;  // bytes
inline constexpr size_t kMailBodyMax = 500;    // bytes
inline constexpr u32 kMailGoldMax = 100000;    // a letter carries at most this much gold
inline constexpr size_t kMailItemsMax = 6;     // and this many attachments (stacks or gear)
inline constexpr size_t kInboxMax = 50;        // letters in one mailbox
inline constexpr u32 kMailPostage = 2;         // gold a letter ...
inline constexpr u32 kMailPostagePerItem = 1;  // ... plus this per attachment
// Stage 13 the market (docs/SOCIAL.md#the-market).
inline constexpr size_t kMarketPageRows = 50; // rows in one MarketState page
inline constexpr size_t kMarketQueryMax = 64; // bytes of a search
inline constexpr size_t kMarketHistory = 10;  // recent sales shown for one item

enum class ChatChannel : u8 { Say = 0, Party = 1, Whisper = 2, World = 3, System = 4, Company = 5 /* Stage 12 */, Raid = 6 /* Stage 15, v25 */ };
const char* nameOf(ChatChannel c);

// C->S (reliable).
struct ChatSend
{
    ChatChannel channel = ChatChannel::Say;
    std::string target; // whisper: the recipient's name
    std::string text;
};

// S->C (reliable). Whispers come back to their sender too, with `to` filled in.
struct ChatMessage
{
    ChatChannel channel = ChatChannel::Say;
    std::string from;   // empty for System
    std::string to;     // whisper recipient
    NetId fromEntity = 0;
    std::string text;
    std::string tag;    // Stage 12: the sender's company tag ("" = none), <= 4
    bool gm = false;    // v34 (Stage 16): a moderator with /gm on: shown as [GM]
};

// v34 (Stage 16, C->S, reliable): a moderator's command, as typed without the '/'
// ("ban Name 3 spamming"). Answered with an ActionResult and system chat lines (docs/MODERATION.md).
inline constexpr size_t kMaxModCommandLength = 400;
struct ModCommand
{
    u32 requestId = 0;
    std::string line;
};
Packet encode(const ModCommand& m);
std::optional<ModCommand> decodeModCommand(std::span<const u8> p);

// v25 (Stage 15): raids (docs/SOCIAL.md#raids). Up to 4 parties; each keeps its own members.
inline constexpr size_t kMaxRaidParties = 4;
inline constexpr size_t kMaxRaidSize = kMaxRaidParties * 5;

// v24 (Stage 15): who loots a party's kills (docs/SOCIAL.md#loot-modes). New parties use Group.
enum class LootMode : u8 { FreeForAll = 0, Personal = 1, Group = 2 };
const char* nameOf(LootMode m);

// S->C (reliable): your party, after every change (no members = not in a party).
struct PartyMember
{
    std::string name;
    NetId entity = 0;   // 0 while offline
    bool online = true;
    bool leader = false;
    bool inDungeon = false;
    u8 level = 1;
    u32 cls = 0;        // class hash (spec if chosen)
    u8 health = 255;    // 0..255 of max
    bool looter = false; // v24: the party's designated looter (in Group mode)
    bool assistant = false; // v25: a raid assistant (RaidState only)
};
struct PartyState
{
    u32 partyId = 0;
    std::vector<PartyMember> members;
    LootMode lootMode = LootMode::Group; // v24
};

// S->C (reliable): someone invites you to their party (answer with PartyRespond).
struct PartyInvite
{
    std::string from;
    bool raid = false; // v25: their raid invites your party (answer with RaidRespond)
};

// S->C (reliable, v25): your raid, after every change (raidId 0 = not in a raid). Each party is as
// in PartyState; members carry `assistant`. Health changes are sent at most twice a second.
struct RaidState
{
    u32 raidId = 0;
    std::string leader; // display name
    std::vector<PartyState> parties; // the leader's first
};

// S->C (reliable, v25): a ready check (docs/SOCIAL.md#ready-checks). Sent when it starts, on each
// answer, and when it ends (`done`). from "" closes the window.
enum class ReadyAnswer : u8 { Waiting = 0, Ready = 1, NotReady = 2 };
struct ReadyCheckState
{
    std::string from;
    f32 timeLeft = 0.0f;
    bool done = false;
    struct Answer
    {
        std::string name;
        ReadyAnswer answer = ReadyAnswer::Waiting;
    };
    std::vector<Answer> answers;
};
inline constexpr f32 kReadyCheckSeconds = 30.0f;

// v25: target markers over creatures (docs/SOCIAL.md#target-markers). 0 = none.
enum class TargetMarker : u8 { None = 0, Skull = 1, Cross = 2, Star = 3, Moon = 4, Square = 5, Diamond = 6 };
inline constexpr u8 kTargetMarkerCount = 6;
const char* nameOf(TargetMarker m);
std::optional<TargetMarker> targetMarkerFromString(std::string_view s);

// S->C (reliable, v25): every marker your party or raid has placed, whole, on each change.
struct MarkerState
{
    struct Mark
    {
        NetId entity = 0;
        TargetMarker marker = TargetMarker::None;
    };
    std::vector<Mark> marks;
};

// S->C (reliable, v19): your friends and ignore list, whole, at join and after any change (yours,
// or a friend logging in or out). Names are display names, in the order added.
struct FriendsState
{
    struct Friend
    {
        std::string name;
        bool online = false;
        u8 level = 0; // 0 while offline
    };
    std::vector<Friend> friends;
    std::vector<std::string> ignores;
};

// S->C (reliable, v19): the answer to a WhoQuery: online players matching it, by name.
struct WhoList
{
    struct Row
    {
        std::string name;
        u8 level = 1;
        std::string cls;   // class id ("" = not chosen yet), <= 32
        std::string where; // a town, a biome or a dungeon, <= 64
        std::string tag;   // company tag ("" = none), <= 4
    };
    u16 total = 0;         // how many matched (rows holds the first kMaxWhoRows)
    std::vector<Row> rows;
};

// C->S (reliable, v19): send a letter. Answered by an ActionResult with this requestId. Each
// attachment is a bag slot and how many of its stack (0 = all of it).
struct MailSend
{
    u32 requestId = 0;
    std::string to; // a player's name, online or not
    std::string subject, body;
    u32 gold = 0;
    std::vector<std::pair<u8, u32>> items; // bag slot, count
};

// S->C (reliable, v19): your mailbox, newest first. Sent at login and whenever it changes.
struct MailState
{
    enum : u8
    {
        kRead = 1,
        kReturned = 2
    }; // flags; returned: it came back to you
    struct Letter
    {
        u32 id = 0;
        std::string from; // the sender's name ("" for a system letter)
        std::string subject, body;
        u32 gold = 0;
        std::vector<SlotContent> items; // <= kMailItemsMax
        u8 flags = 0;
        u32 expiresIn = 0; // seconds until it goes back (or, returned, is deleted)
    };
    std::vector<Letter> letters; // <= kInboxMax
};

// Companies (Stage 12, v19; docs/SOCIAL.md#companies). Ranks, highest first.
enum class CompanyRank : u8 { Leader = 0, Officer = 1, Member = 2, Initiate = 3 };
const char* nameOf(CompanyRank r); // "Leader", ...
inline constexpr size_t kCompanyNameMin = 3, kCompanyNameMax = 24; // letters, spaces and apostrophes
inline constexpr size_t kCompanyTagMin = 2, kCompanyTagMax = 4;    // letters
inline constexpr size_t kCompanyMembersMax = 500;                  // the most game.json allows
inline constexpr size_t kCompanyNoteMax = 60;                      // a member's note, bytes
inline constexpr size_t kCompanyMotdMax = 200;                     // the message of the day, bytes
inline constexpr size_t kCompanyHallNameMax = 80;                  // "Company hall, <town>"
// The rules a name and a tag must follow ("" = fine, else why not). The server checks again,
// and that no other company has them.
std::string companyNameProblem(std::string_view name);
std::string companyTagProblem(std::string_view tag);

// S->C (reliable): your company, whole, at login and after any change (a member joining,
// leaving, changing rank, logging in or out). id 0: you have none. `registrar` is set while a
// registrar's charter form is open for you (the dialogue's "charter" answer).
struct CompanyState
{
    struct Member
    {
        std::string name;
        CompanyRank rank = CompanyRank::Initiate;
        bool online = false;
        u8 level = 0;  // 0 while offline
        u32 days = 0;  // days since they joined
        std::string note; // milestone 6 (<= kCompanyNoteMax)
    };
    u32 id = 0;
    std::string name, tag;
    CompanyRank rank = CompanyRank::Initiate; // yours
    std::vector<Member> members;              // in join order
    NetId registrar = 0;
    u32 charterCost = 0; // with the form: what a charter costs
    std::string motd;    // milestone 7: the message of the day (<= kCompanyMotdMax)
    // Milestone 9: the company purse and hall (members only).
    u32 gold = 0;
    std::string hall;    // "" = none, else its name ("Company hall, Ashford")
    u16 rentDays = 0;    // whole days until rent is next due
    u32 rentDue = 0;     // what it will be
    // With a Hall Clerk's ledger open (to anyone): this clerk's hall and its terms.
    NetId clerk = 0;
    u8 hallStatus = 0;   // 0 free, 1 yours, 2 another company's
    std::string hallName, hallTenant; // its name; who holds it (status 2)
    u32 hallDown = 0, hallRent = 0;
    u16 rentPeriod = 0;  // days
};

// S->C (reliable, milestone 10): the company vault while you have it open (open = false closes
// the window). Slots are the non-empty ones, ref = kVaultBase + index.
inline constexpr size_t kCompanyLogSent = 50;   // the newest log lines sent
inline constexpr size_t kCompanyLogTextMax = 120;
struct CompanyVault
{
    struct Line
    {
        u32 ago = 0; // seconds
        std::string text;
    };
    bool open = false;
    u8 tabs = 0;
    std::vector<InventorySlotUpdate> slots;
    u32 gold = 0;          // the purse
    i32 goldLeft = -1;     // what you may still take out today (-1: no limit)
    i32 itemsLeft = -1;    // stacks or pieces you may still take out today (-1: no limit)
    std::vector<Line> log; // newest first
};

// S->C (reliable): someone invites you into their company.
struct CompanyInvite
{
    std::string from, company, tag;
};

// S->C (reliable): the trade window. Each side offers gold and whole bag slots.
enum class TradePhase : u8 { Closed = 0, Incoming = 1, Outgoing = 2, Open = 3 };
struct TradeSide
{
    u64 gold = 0;
    std::vector<SlotContent> items; // at most kMaxTradeSlots
    std::vector<i32> slots;         // bag slots offered (your side only; empty for theirs)
    std::vector<u32> counts;        // v9: how many of each slot's stack (0 = all; your side only)
    bool accepted = false;
};
struct TradeState
{
    TradePhase phase = TradePhase::Closed;
    std::string partner;
    TradeSide mine, theirs;
    std::string message; // why it closed ("Trade complete", "Out of range", ...)
};

// S->C (reliable): a vendor's window. Sell prices are value x sellRate for the listed categories.
struct VendorItem
{
    SlotContent item;  // an ItemStack (count = how many one purchase gives)
    u32 price = 0;     // per purchase
    i32 stock = -1;    // -1 = unlimited
    std::string locked; // v18: why this player can't buy it yet ("Requires Honored with Townsfolk"; "" = can)
};
struct VendorBuyback
{
    SlotContent item;
    u32 price = 0;
};
struct VendorStock
{
    NetId vendor = 0;   // 0 = closed
    std::string name;
    std::vector<VendorItem> items;
    std::vector<VendorBuyback> buyback;
    std::vector<std::string> buys; // item categories it buys ("material", "gear", ...)
    f32 sellRate = 0.0f;
    f32 repairRate = 0.0f;         // v16: > 0 = it repairs gear (game.json durability.repair_rate)
    u8 discount = 0;               // v18: percent off the prices shown, for this player's standing (0..50)
    std::vector<std::string> prefers; // v20: trade kinds it pays preferRate for (Inventory.h tradeKinds)
    f32 preferRate = 0.0f;
    // v20: a wholesaler (VendorDef::Bulk): what it pays for a full stack (0 = no bulk rates), and
    // `bulkStep` off for each `bulkPer` units bought past the first, at most `bulkMost`.
    f32 bulkRate = 0.0f;
    u16 bulkPer = 0;
    f32 bulkStep = 0.0f, bulkMost = 0.0f;
    u8 payBonus = 0; // v20: percent of value added to what it pays, for this player's standing (0..50; the Artificer)
};

// S->C (reliable; v20): the market at the Broker you have open (Stage 13). `view` 0 is your own
// listings (every one), 1 a search: listings whose item name holds `query`, cheapest each first,
// page `page` of `total` matches. Also the terms: what listing costs and what a sale keeps back.
struct MarketRow
{
    u32 id = 0;
    SlotContent item;
    u32 price = 0;       // for the lot
    std::string seller;  // display name
    u32 secondsLeft = 0; // until it runs out
    bool mine = false;
    std::string where; // milestone 8: "" at any Broker; a stall's goods: "Stall 2, Ashford", bought there
};
struct MarketState
{
    NetId broker = 0; // 0 = closed
    u8 view = 0;
    std::string query;
    u16 page = 0;
    u32 total = 0;
    std::vector<MarketRow> rows; // <= kMarketPageRows
    u8 yours = 0, maxListings = 0; // how many you have listed, of how many allowed
    f32 feePerDay = 0.0f, cut = 0.0f;
    u32 feeMin = 0;
    std::vector<u8> days; // the durations offered (1-8)
    u8 defaultDays = 0;
    // Milestone 6: the search's order (MarketSearch), and the newest sales of the item last asked
    // about with MarketPrices ("" = none asked), newest first.
    u8 sort = 0;
    std::string historyName;
    struct Sale
    {
        u32 price = 0, count = 1; // the lot, and how many it was
        u32 secondsAgo = 0;
    };
    std::vector<Sale> history; // <= kMarketHistory
};

// S->C (reliable; v20): the Bazaar window (Stage 13 milestone 7). `kind` 0: a Bazaar Steward:
// every stall of its town, and your own goods if your stall is there. 1: a stall merchant: that
// stall and its goods. `focus` is the stall whose goods are listed (0 = none).
inline constexpr size_t kBazaarStallsMax = 32;
inline constexpr size_t kBazaarGoodsMax = 24;
struct BazaarState
{
    NetId npc = 0; // 0 = closed
    u8 kind = 0;
    std::string town;
    u32 rentPerDay = 0;
    u8 maxDays = 0, slots = 0; // rent paid ahead at most; goods on a stall
    f32 cut = 0.0f;
    struct Stall
    {
        u8 number = 0;       // 1.. in the town
        std::string renter;  // display name; "" = free
        u32 secondsLeft = 0; // of paid rent
        u8 goods = 0;
        bool mine = false;
    };
    std::vector<Stall> stalls; // <= kBazaarStallsMax
    u8 focus = 0;
    struct Good
    {
        u32 id = 0; // its listing
        SlotContent item;
        u32 price = 0; // for the lot
    };
    std::vector<Good> goods;   // <= kBazaarGoodsMax
    std::string yourStall;     // "Stall 2, Ashford" ("" = you rent none)
    u32 yourSecondsLeft = 0;
};

// S->C (reliable; v20): the Consigner's window (Stage 13 milestone 9). Everything left with this
// town's Consigner (one page, cheapest each first, of `total`), and your own goods here. Rows are
// the market's: `where` is empty, `secondsLeft` until it goes back by mail. npc 0 = closed.
inline constexpr size_t kConsignMineMax = 50;
struct ConsignState
{
    NetId npc = 0;
    std::string town;
    f32 cut = 0.0f;
    u8 days = 0, maxItems = 0; // how long goods stay; how many you may leave here
    u16 page = 0;
    u32 total = 0;
    std::vector<MarketRow> rows; // <= kMarketPageRows
    std::vector<MarketRow> mine; // <= kConsignMineMax
};

// S->C (reliable; v20): the rented Bazaar stalls near you, for the world (Stage 13 milestone 8):
// the renter's name for the stall's sign, and its goods for the counter. A stall is named by its
// merchant's anchor (the npc_anchor cell); the client finds the stall's counter and sign in its own
// town plan. Sent when what you would see changes; a stall not listed is free.
inline constexpr size_t kStallShowMax = 32;
inline constexpr size_t kStallShowGoodsMax = 24;
struct StallShow
{
    struct Stall
    {
        glm::ivec3 anchor{0};
        std::string renter;              // display name
        std::vector<SlotContent> goods;  // <= kStallShowGoodsMax, in the order they were stocked
    };
    std::vector<Stall> stalls; // <= kStallShowMax
};

// S->C (reliable): your duel.
enum class DuelPhase : u8 { None = 0, Incoming = 1, Outgoing = 2, Countdown = 3, Active = 4 };
struct DuelState
{
    DuelPhase phase = DuelPhase::None;
    std::string opponent;
    NetId opponentEntity = 0;
    glm::vec3 centre{0.0f};
    f32 radius = 0.0f;
    f32 timeLeft = 0.0f; // countdown or the time limit
};

// S->C (reliable, v12): the time of day, on joining and whenever it jumps (docs/TOWNS.md).
struct WorldTime
{
    f32 hour = 8.0f;        // 0..24
    f32 dayMinutes = 24.0f; // real minutes per game day (0 = the clock stands still)
};

Packet encode(const ChatSend& m);
Packet encode(const ChatMessage& m);
Packet encode(const PartyState& m);
Packet encode(const PartyInvite& m);
Packet encode(const RaidState& m);
Packet encode(const ReadyCheckState& m);
Packet encode(const MarkerState& m);
Packet encode(const TradeState& m);
Packet encode(const VendorStock& m);
Packet encode(const DuelState& m);
Packet encode(const WorldTime& m);
Packet encode(const FriendsState& m);
Packet encode(const WhoList& m);
Packet encode(const MailSend& m);
Packet encode(const MailState& m);
Packet encode(const CompanyState& m);
Packet encode(const CompanyInvite& m);
Packet encode(const CompanyVault& m);
Packet encode(const MarketState& m);
Packet encode(const BazaarState& m);
Packet encode(const StallShow& m);
Packet encode(const ConsignState& m);

std::optional<ChatSend> decodeChatSend(std::span<const u8> p);
std::optional<ChatMessage> decodeChatMessage(std::span<const u8> p);
std::optional<PartyState> decodePartyState(std::span<const u8> p);
std::optional<PartyInvite> decodePartyInvite(std::span<const u8> p);
std::optional<RaidState> decodeRaidState(std::span<const u8> p);
std::optional<ReadyCheckState> decodeReadyCheckState(std::span<const u8> p);
std::optional<MarkerState> decodeMarkerState(std::span<const u8> p);
std::optional<TradeState> decodeTradeState(std::span<const u8> p);
std::optional<VendorStock> decodeVendorStock(std::span<const u8> p);
std::optional<DuelState> decodeDuelState(std::span<const u8> p);
std::optional<WorldTime> decodeWorldTime(std::span<const u8> p);
std::optional<FriendsState> decodeFriendsState(std::span<const u8> p);
std::optional<WhoList> decodeWhoList(std::span<const u8> p);
std::optional<MailSend> decodeMailSend(std::span<const u8> p);
std::optional<MailState> decodeMailState(std::span<const u8> p);
std::optional<CompanyState> decodeCompanyState(std::span<const u8> p);
std::optional<CompanyInvite> decodeCompanyInvite(std::span<const u8> p);
std::optional<CompanyVault> decodeCompanyVault(std::span<const u8> p);
std::optional<MarketState> decodeMarketState(std::span<const u8> p);
std::optional<BazaarState> decodeBazaarState(std::span<const u8> p);
std::optional<StallShow> decodeStallShow(std::span<const u8> p);
std::optional<ConsignState> decodeConsignState(std::span<const u8> p);

// Chat text as the server relays it: valid UTF-8 (bad sequences dropped), no control characters,
// trimmed, at most kMaxChatLength bytes (never cutting a character in half).
std::string sanitizeChat(std::string_view text);

} // namespace bq::net
