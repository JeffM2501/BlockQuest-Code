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

inline constexpr int kGameSchemaVersion = 8; // 1: Stage 6A; 2: parties (Stage 6B); 3: layered look; 4: quests; 5: bank tabs, gear durability; 6: bind point; 7: reputation; 8: friends, ignores

struct AccountRecord
{
    std::string key;     // folded name (primary key)
    std::string display; // the name as first typed
    std::string keyHash; // hex SHA-256 of salt + client key; empty = unclaimed (imported)
    std::string salt;    // hex
    i64 created = 0, lastLogin = 0; // unix seconds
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

// A party as saved (Stage 6B): its members' accounts and display names, in join order.
struct SavedParty
{
    u32 id = 0;
    std::string leader;
    std::vector<std::pair<std::string, std::string>> members; // account, display name
};

namespace store
{

// Creates or upgrades the schema to kGameSchemaVersion. False if the file is newer than this
// build understands or a statement failed.
bool migrate(Database& db);

std::vector<AccountRecord> loadAccounts(Database& db);
bool upsertAccount(Database& db, const AccountRecord& a);
bool touchLogin(Database& db, std::string_view key, i64 when);

std::optional<CharacterRecord> loadCharacter(Database& db, std::string_view accountKey);
struct SaveRow
{
    std::string account; // folded name
    CharacterRecord character;
    bool writeInventory = true; // false: the inventory rows are unchanged since the last save
};
// Writes every row in one transaction (all or nothing). Rows for an account that doesn't exist
// yet are refused by the foreign key, so post the account first.
bool saveCharacters(Database& db, std::span<const SaveRow> rows);

std::optional<std::string> meta(Database& db, std::string_view key);
bool setMeta(Database& db, std::string_view key, std::string_view value);
// The largest gear uid stored anywhere (0 if none).
u64 maxGearUid(Database& db);

// Replaces every saved party (one transaction); parties are few.
bool saveParties(Database& db, std::span<const SavedParty> parties);
std::vector<SavedParty> loadParties(Database& db);

// Replaces the saved timers and props (one transaction).
bool saveWorldState(Database& db, std::span<const SavedTimer> timers, std::span<const SavedProp> props);
void loadWorldState(Database& db, std::vector<SavedTimer>& timers, std::vector<SavedProp>& props);

// Stage 4 character files (ADR-0018): each becomes an unclaimed account plus character, unless
// that name exists already. Returns how many were imported. The files are left in place.
int importJsonCharacters(Database& db, const std::filesystem::path& dir);

} // namespace store

} // namespace bq::persist
