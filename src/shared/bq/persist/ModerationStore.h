#pragma once
// Roles, mutes and bans in the game database (Stage 16 milestone 8; docs/MODERATION.md).
//
// A holder is who a role, a mute or a ban belongs to: the Master Server player id, or "c:" and
// the character's folded name for a character opened with a key file.
#include "bq/core/Types.h"
#include "bq/persist/Database.h"

#include <string>
#include <string_view>
#include <vector>

namespace bq::persist
{

struct RoleRecord
{
    std::string holder, role; // "mod" or "admin" (players have no row)
    std::string grantedBy;
    i64 grantedAt = 0; // unix seconds
};

struct PunishmentRecord
{
    std::string kind;    // "mute" or "ban"
    std::string holder;
    std::string name;    // the character's name when it was given
    std::string address; // bans: the last address the holder used ("" = unknown)
    i64 at = 0;          // unix seconds
    i64 until = 0;       // unix seconds; 0 = for good
    std::string reason, by;
    bool active(i64 now) const { return until == 0 || until > now; }
};

struct AddressRecord
{
    std::string holder, address;
    i64 at = 0;
};

namespace store
{
std::vector<RoleRecord> loadRoles(Database& db);
bool saveRole(Database& db, const RoleRecord& r); // an empty role (or "player") removes the row
// Every mute and ban still running; ones that ended are removed.
std::vector<PunishmentRecord> loadPunishments(Database& db, i64 now);
bool savePunishment(Database& db, const PunishmentRecord& p); // replaces the holder's earlier one of the kind
bool erasePunishment(Database& db, std::string_view kind, std::string_view holder);
// The last address each holder joined from, for bans given while they're offline.
std::vector<AddressRecord> loadAddresses(Database& db);
bool saveAddress(Database& db, const AddressRecord& a);
bool eraseAddress(Database& db, std::string_view holder);
} // namespace store

} // namespace bq::persist
