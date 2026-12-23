#include "bq/persist/AuditStore.h"

namespace bq::persist::store
{

bool appendAudit(Database& db, std::span<const AuditRow> rows)
{
    if (rows.empty()) return true;
    Transaction t(db);
    auto s = db.prepare("INSERT INTO audit_log (at, kind, actor, target, detail) VALUES (?1, ?2, ?3, ?4, ?5);");
    for (const auto& r : rows)
    {
        s.bind(1, r.at).bind(2, r.kind).bind(3, r.actor).bind(4, r.target).bind(5, r.detail);
        if (!s.run()) return false;
        s.reset();
    }
    return t.commit();
}

std::vector<AuditRow> searchAudit(Database& db, const AuditQuery& q)
{
    // Only the conditions asked for, so SQLite can use the actor and target indexes.
    std::string sql = "SELECT at, kind, actor, target, detail FROM audit_log WHERE at >= ?1";
    if (!q.name.empty()) sql += " AND (actor = ?2 OR target = ?2)";
    if (!q.kind.empty()) sql += " AND substr(kind, 1, length(?3)) = ?3";
    sql += " ORDER BY id DESC LIMIT ?4;";
    auto s = db.prepare(sql);
    s.bind(1, q.since);
    if (!q.name.empty()) s.bind(2, q.name);
    if (!q.kind.empty()) s.bind(3, q.kind);
    s.bind(4, static_cast<i64>(q.limit));
    std::vector<AuditRow> out;
    while (s.step()) out.push_back({s.getInt(0), s.getText(1), s.getText(2), s.getText(3), s.getText(4)});
    return out;
}

int pruneAudit(Database& db, i64 before)
{
    int n = 0;
    {
        auto c = db.prepare("SELECT COUNT(*) FROM audit_log WHERE at < ?1;");
        c.bind(1, before);
        if (c.step()) n = static_cast<int>(c.getInt(0));
    }
    if (n == 0) return 0;
    auto d = db.prepare("DELETE FROM audit_log WHERE at < ?1;");
    d.bind(1, before);
    return d.run() ? n : 0;
}

} // namespace bq::persist::store
