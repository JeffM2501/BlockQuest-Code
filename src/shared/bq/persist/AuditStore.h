#pragma once
// The audit log in the game database (Stage 16 milestone 9; docs/MODERATION.md#the-audit-log):
// who traded, sold, mailed, moved, came, went and moderated, so an admin can find out what happened.
#include "bq/core/Types.h"
#include "bq/persist/Database.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bq::persist
{

struct AuditRow
{
    i64 at = 0;          // unix seconds
    std::string kind;    // "trade", "sale", "mail_sent", ... (docs/MODERATION.md)
    std::string actor;   // the character who did it (folded name; "" = the server or an NPC)
    std::string target;  // the other character ("" = none)
    std::string detail;  // a JSON object: what depends on the kind
};

struct AuditQuery
{
    std::string name; // folded: rows it acted in or was the target of ("" = everyone)
    std::string kind; // a kind, or how several begin ("mail"); "" = all
    i64 since = 0;    // unix seconds
    int limit = 50;
};

namespace store
{
bool appendAudit(Database& db, std::span<const AuditRow> rows); // in one transaction
std::vector<AuditRow> searchAudit(Database& db, const AuditQuery& q); // the newest first
int pruneAudit(Database& db, i64 before); // returns how many went
} // namespace store

} // namespace bq::persist
