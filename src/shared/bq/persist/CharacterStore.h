#pragma once
// The game database's account and character tables (docs/PERSISTENCE.md, ADR-0022, ADR-0023).
// Plain functions over a Database: the server calls them on its I/O thread for writes and on a
// read connection for the occasional load at join.
//
// One character per account; an account is a player name (case-insensitive) bound to the hash of
// the client key that first used it.
#include "bq/items/Bank.h"
#include "bq/items/Inventory.h"
#include "bq/persist/Database.h"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace bq::persist
{

inline constexpr int kGameSchemaVersion = 24; // 1: Stage 6A; 2: parties (Stage 6B); 3: layered look; 4: quests; 5: bank tabs, gear durability; 6: bind point; 7: reputation; 8: friends, ignores; 9: mail; 10: companies; 11: member notes; 12: company purse and hall; 13: company vault, log and withdrawal counts; 14: pawn shop resale shelves; 15: the player market; 16: Bazaar stalls; 17: talents; 18: Heroic lockouts; 19: Master Server player_accounts & multi-character ownership; 20: achievements and titles; 21: deleted characters kept for restoring (Stage 16); 22: roles, mutes, bans and last addresses; 23: the audit log; 24: raids, creature timers (Stage 16)

struct AccountRecord
{
    std::string key;     // folded name (primary key)
    std::string display; // the name as first typed
    std::string keyHash; // hex SHA-256 of salt + client key; empty = unclaimed (imported)
    std::string salt;    // hex
    i64 created = 0, lastLogin = 0; // unix seconds
    std::string ownerPlayerId; // v19: Master Server player_id (empty for local dev accounts)
};

// Lightweight character summary returned in CharacterList (Milestone 3).
struct CharacterSlotSummary
{
    std::string key;   // folded character name (unique per server)
    std::string name;  // display name
    std::string cls;   // class id (empty if not chosen yet)
    int level = 1;
};

// v21 (Stage 16 milestone 3): a deleted character kept so an admin can restore it.
struct DeletedCharacter
{
    i64 id = 0;
    std::string key, name, ownerPlayerId, cls;
    int level = 1;
    i64 deletedAt = 0, purgeAt = 0; // unix seconds
};

struct CharacterRecord
{
    std::string cls, spec;
    int level = 1;
    u32 xp = 0;
    u64 gold = 0;
    bool hasPosition = false; // false: spawn at the world spawn
    float x = 0.0f, y = 0.0f, z = 0.0f, yaw = 0.0f;
    std::string actionBar;              // ActionBar JSON (ActionBar.h); empty: build a default bar
    std::string lookJson;               // v3: AppearanceCatalog::serializeLookJson(); empty = default
    std::string questsJson;             // v4: QuestLog::toJson(); empty = no quests yet
    std::string talentsJson;            // v17: {"t": {talent: rank}, "resets": n, "since": unix}; empty = none
    bool inventorySaved = false;        // false: imported from a Stage 4 file, give the starter kit
    int bankTabs = kBankStartTabs;      // v5
    bool hasBind = false;               // v6: false = respawn at the world spawn
    float bindX = 0.0f, bindY = 0.0f, bindZ = 0.0f;
    std::string bindName;               // v6: "Thornwick" (the town) or the npc's name
    i64 recallReadyAt = 0;              // v6: unix seconds the recall cooldown ends (0 = ready)
    std::vector<u8> explored;           // v6: Exploration::cellsBlob() (fog-of-war cells)
    std::string townsVisited;           // v6: Exploration::townsText()
    std::vector<std::pair<std::string, u64>> skills; // v6: character_skills (skill id, total XP > 0)
    std::vector<std::string> recipes;                // v6: character_recipes (learned, not basic, recipe ids)
    std::vector<std::pair<std::string, i32>> reputation; // v7: character_reputation (faction id, standing != 0)
    std::vector<std::string> friends;                    // v8: friends (folded account names, in the order added)
    std::vector<std::string> ignores;                    // v8: ignores (folded account names, in the order added)
    std::vector<std::pair<std::string, i64>> heroicLockouts; // v18: heroic_lockouts (dungeon id, unix day its Heroic rewards were taken)
    struct Achievement
    {
        std::string id;
        u32 progress = 0;
        i64 completed = 0; // unix seconds, 0 = not yet
        friend bool operator==(const Achievement&, const Achievement&) = default;
    };
    std::vector<Achievement> achievements; // v20: character_achievements (progress > 0 or completed)
    std::string title;                     // v20: characters.title, the title worn ("" = none)
    // Non-empty slots by ref: bag, equipment, and the bank (kBankBase + index, same table).
    std::vector<std::pair<int, SlotContent>> inventory;
};

// Lower-case ASCII: names compare without case.
std::string foldName(std::string_view name);

// Hex SHA-256 of salt + key.
std::string hashAccountKey(std::string_view saltHex, std::span<const u8> key);

// Overworld state tied to edited voxels (saved alongside the region files).
struct SavedTimer { i32 x = 0, y = 0, z = 0; u32 from = 0, to = 0; double remaining = 0.0; }; // regrow / refill
struct SavedProp { i32 x = 0, y = 0, z = 0; std::string owner, item; u32 replaced = 0; };   // placed props

// A letter (Stage 12, v9; docs/SOCIAL.md#mail). Keyed by the recipient's folded account name.
struct MailRecord
{
    i64 id = 0;
    std::string to;       // the recipient's account (folded)
    std::string from;     // the sender's account ("" = a system letter: it can't be returned)
    std::string fromName; // as shown ("Alice", "The Postmaster")
    std::string subject, body;
    u64 gold = 0;
    std::vector<SlotContent> items; // stacks and gear, in order
    i64 sentAt = 0;                 // unix seconds; reset when it is returned
    bool read = false;
    bool returned = false; // it came back to its sender
};
// A change to the mail tables, written in the same transaction as the character rows.
struct MailOp
{
    bool erase = false; // true: delete rec.id; false: insert or replace rec (and its items)
    MailRecord rec;
};

// A company (Stage 12, v10; docs/SOCIAL.md#companies). Members are keyed by folded account name;
// rank 0 is the Leader (CompanyRank in net/SocialMessages.h).
struct CompanyMemberRecord
{
    std::string account, name; // folded account, display name
    u8 rank = 3;
    i64 joined = 0; // unix seconds (succession: the longest-serving goes first)
    std::string note; // v11: a line about them (their own, or set by a higher rank)
    // v13: what they took out of the vault on real day `outDay` (unix seconds / 86400).
    i64 outDay = 0;
    u64 goldOut = 0;
    u32 itemsOut = 0;
};
struct CompanyLogEntry // v13: the vault log, oldest first
{
    i64 at = 0; // unix seconds
    std::string text;
};
struct CompanyRecord
{
    i64 id = 0;
    std::string name, tag;
    i64 founded = 0;
    std::string motd;
    std::vector<CompanyMemberRecord> members; // in join order
    // v12 (Stage 12 milestone 9): the company purse, and the hall it leases ("" = none; else the
    // Hall Clerk's post as "x,y,z", which names the hall), when the lease began and until when
    // its rent is paid (unix seconds).
    u64 gold = 0;
    std::string hall;
    i64 hallLeased = 0, hallPaidUntil = 0;
    // v13 (milestone 10): the vault, by slot index (empty slots are monostate; may be shorter than
    // the tabs allow), and its log (the newest kept; the server trims it).
    std::vector<SlotContent> vault;
    std::vector<CompanyLogEntry> log;
};
// A pawn shop's resale shelf (Stage 13, v14; docs/SOCIAL.md#merchants). `place` names the shop:
// its vendor id and post, as "pawnbroker@x,y,z". Times are unix seconds.
struct ResaleRecord
{
    SlotContent item;
    u32 price = 0;
    i64 from = 0, until = 0; // on sale from `from` until `until`
};
// A whole shelf, written in the same transaction as the character rows (it replaces what was
// saved for that place; an empty shelf deletes it), so a sale and the shelf it lands on are
// saved together.
struct ShelfRecord
{
    std::string place;
    std::vector<ResaleRecord> items; // oldest first
};

// The player market (Stage 13, v15; docs/SOCIAL.md#the-market). A listing: something a player put
// up for sale, held by the market until it sells, is cancelled or runs out. `channel` 0 is a
// Broker (any Broker sells it); later channels (a stall, a consigner) name their `place`.
struct ListingRecord
{
    i64 id = 0;
    std::string seller, sellerName; // folded account, display name
    u8 channel = 0;
    std::string place;
    SlotContent item;
    u64 price = 0; // for the whole listing
    u64 fee = 0;   // paid up front
    i64 listed = 0, expires = 0; // unix seconds
};
struct MarketOp
{
    bool erase = false; // true: delete rec.id; false: insert or replace it
    ListingRecord rec;
};
// A sale, for price history: the item's market key (an item id, "item:variant" for a part, the
// gear template for gear), how many and the price of the lot. The newest 20 per key are kept.
struct SaleRecord
{
    std::string key;
    u32 count = 1;
    u64 price = 0;
    i64 at = 0; // unix seconds
    u8 channel = 0;
};
inline constexpr size_t kSalesKeptPerItem = 20;
// Market changes, written in the same transaction as the character rows and the mail, so a sale,
// the buyer's gold and item, and the seller's letter are saved together or not at all.
// A rented Bazaar stall (Stage 13 milestone 7, v16; docs/SOCIAL.md#bazaar-stalls): its place
// (its stall merchant's post, "stall@x,y,z"), the town and its number there, who rents it and
// until when. Its goods are market listings on channel 1 with this place.
struct StallRecord
{
    std::string place, town;
    u32 number = 0;
    std::string renter, renterName; // folded account, display name
    i64 rented = 0, paidUntil = 0;  // unix seconds
};
struct StallOp
{
    bool erase = false; // true: delete rec.place; false: insert or replace it
    StallRecord rec;
};
struct MarketChanges
{
    std::vector<MarketOp> listings;
    std::vector<SaleRecord> sales;
    std::vector<StallOp> stalls; // v16
    bool empty() const { return listings.empty() && sales.empty() && stalls.empty(); }
};

// A change to the company tables, written in the same transaction as the character rows.
struct CompanyOp
{
    bool erase = false; // true: delete rec.id and its members; false: insert or replace it whole
    CompanyRecord rec;
};

// A party as saved (Stage 6B): its members' accounts and display names, in join order.
struct SavedParty
{
    u32 id = 0;
    std::string leader;
    std::vector<std::pair<std::string, std::string>> members; // account, display name
};

// Stage 16 milestone 12: a raid over saved parties.
struct SavedRaid
{
    u32 id = 0;
    std::string leader;                  // account
    std::vector<u32> parties;            // the forming party first
    std::vector<std::string> assistants; // accounts
};

// When a rare or world boss may next appear, on unix time, so it goes on while the server is down.
struct SavedCreatureTimer
{
    std::string creature;
    double at = 0.0;
    i32 place = 0;   // a world boss's: which of its places
    bool up = false; // it was out
};

namespace store
{

// Creates or upgrades the schema to kGameSchemaVersion. False if the file is newer than this
// build understands or a statement failed.
bool migrate(Database& db);

std::vector<AccountRecord> loadAccounts(Database& db);
bool upsertAccount(Database& db, const AccountRecord& a);
bool touchLogin(Database& db, std::string_view key, i64 when);

// v19: Master Server player accounts and multi-character slots (default maxCharacters = 4).
bool upsertPlayerAccount(Database& db, std::string_view playerId, std::string_view displayName, i64 when = 0);
int countCharactersForPlayer(Database& db, std::string_view playerId);
std::vector<CharacterSlotSummary> listCharactersForPlayer(Database& db, std::string_view playerId);
bool createCharacterForPlayer(Database& db, std::string_view playerId, std::string_view displayName, int maxCharacters = 4, std::string* err = nullptr);
bool deleteCharacterForPlayer(Database& db, std::string_view playerId, std::string_view characterKey, std::string* err = nullptr);
// v21: copies every row of the character (account, character, inventory and bank, skills,
// recipes, reputation, achievements, lockouts) into deleted_characters, kept until `purgeAt`.
// Call before deleteCharacterForPlayer. Friends, mail and parties aren't kept.
bool archiveCharacter(Database& db, std::string_view characterKey, i64 purgeAt, std::string* err = nullptr);
std::vector<DeletedCharacter> listDeletedCharacters(Database& db, std::string_view ownerPlayerId = {}); // empty: all
// Puts the rows back; the name must be free. Removes the kept copy.
bool restoreDeletedCharacter(Database& db, i64 id, std::string* err = nullptr);
int purgeDeletedCharacters(Database& db, i64 now); // returns how many were dropped

std::optional<CharacterRecord> loadCharacter(Database& db, std::string_view accountKey);
struct SaveRow
{
    std::string account; // folded name
    CharacterRecord character;
    bool writeInventory = true; // false: the inventory rows are unchanged since the last save
};
// Writes every row in one transaction (all or nothing). Rows for an account that doesn't exist
// yet are refused by the foreign key, so post the account first.
// Mail changes go in the same transaction, so a letter and the gold and items it moved are
// saved together or not at all.
// Company changes too (a charter and the gold it cost), and pawn shop shelves (Stage 13).
// And market listings and sales (v15).
bool saveCharacters(Database& db, std::span<const SaveRow> rows, std::span<const MailOp> mail = {}, std::span<const CompanyOp> companies = {},
    std::span<const ShelfRecord> shelves = {}, const MarketChanges& market = {});
// Every letter, oldest first.
std::vector<MailRecord> loadMail(Database& db);
// Every company with its members, by id.
std::vector<CompanyRecord> loadCompanies(Database& db);
// Every saved pawn shop shelf, by place (v14).
std::vector<ShelfRecord> loadShelves(Database& db);
// Every market listing, by id, and the kept sales, oldest first (v15).
std::vector<ListingRecord> loadListings(Database& db);
std::vector<SaleRecord> loadSales(Database& db);
std::vector<StallRecord> loadStalls(Database& db);

std::optional<std::string> meta(Database& db, std::string_view key);
bool setMeta(Database& db, std::string_view key, std::string_view value);
// The largest gear uid stored anywhere (0 if none).
u64 maxGearUid(Database& db);

// Replaces every saved party and raid (one transaction); they are few.
bool saveParties(Database& db, std::span<const SavedParty> parties, std::span<const SavedRaid> raids = {});
std::vector<SavedParty> loadParties(Database& db);
std::vector<SavedRaid> loadRaids(Database& db);

// Adds or replaces these timers; the others stay (v24).
bool saveCreatureTimers(Database& db, std::span<const SavedCreatureTimer> timers);
std::vector<SavedCreatureTimer> loadCreatureTimers(Database& db);

// Replaces the saved timers and props (one transaction).
bool saveWorldState(Database& db, std::span<const SavedTimer> timers, std::span<const SavedProp> props);
void loadWorldState(Database& db, std::vector<SavedTimer>& timers, std::vector<SavedProp>& props);

// Stage 4 character files (ADR-0018): each becomes an unclaimed account plus character, unless
// that name exists already. Returns how many were imported. The files are left in place.
int importJsonCharacters(Database& db, const std::filesystem::path& dir);

} // namespace store

} // namespace bq::persist
