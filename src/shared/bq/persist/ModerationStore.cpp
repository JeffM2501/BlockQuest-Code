#include "bq/persist/ModerationStore.h"

namespace bq::persist::store
{

std::vector<RoleRecord> loadRoles(Database& db)
{
    std::vector<RoleRecord> out;
    auto s = db.prepare("SELECT holder, role, granted_by, granted_at FROM roles;");
    while (s.step()) out.push_back({s.getText(0), s.getText(1), s.getText(2), s.getInt(3)});
    return out;
}

bool saveRole(Database& db, const RoleRecord& r)
{
    if (r.role.empty() || r.role == "player")
    {
        auto d = db.prepare("DELETE FROM roles WHERE holder = ?1;");
        d.bind(1, r.holder);
        return d.run();
    }
    auto s = db.prepare("INSERT OR REPLACE INTO roles (holder, role, granted_by, granted_at) VALUES (?1, ?2, ?3, ?4);");
    s.bind(1, r.holder).bind(2, r.role).bind(3, r.grantedBy).bind(4, r.grantedAt);
    return s.run();
}

std::vector<PunishmentRecord> loadPunishments(Database& db, i64 now)
{
    {
        auto d = db.prepare("DELETE FROM punishments WHERE until <> 0 AND until <= ?1;");
        d.bind(1, now);
        d.run();
    }
    std::vector<PunishmentRecord> out;
    auto s = db.prepare("SELECT kind, holder, name, address, at, until, reason, given_by FROM punishments;");
    while (s.step())
        out.push_back({s.getText(0), s.getText(1), s.getText(2), s.getText(3), s.getInt(4), s.getInt(5), s.getText(6), s.getText(7)});
    return out;
}

bool savePunishment(Database& db, const PunishmentRecord& p)
{
    auto s = db.prepare(
        "INSERT OR REPLACE INTO punishments (kind, holder, name, address, at, until, reason, given_by) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8);");
    s.bind(1, p.kind).bind(2, p.holder).bind(3, p.name).bind(4, p.address);
    s.bind(5, p.at).bind(6, p.until).bind(7, p.reason).bind(8, p.by);
    return s.run();
}

bool erasePunishment(Database& db, std::string_view kind, std::string_view holder)
{
    auto s = db.prepare("DELETE FROM punishments WHERE kind = ?1 AND holder = ?2;");
    s.bind(1, kind).bind(2, holder);
    return s.run();
}

std::vector<AddressRecord> loadAddresses(Database& db)
{
    std::vector<AddressRecord> out;
    auto s = db.prepare("SELECT holder, address, at FROM last_addresses;");
    while (s.step()) out.push_back({s.getText(0), s.getText(1), s.getInt(2)});
    return out;
}

bool saveAddress(Database& db, const AddressRecord& a)
{
    auto s = db.prepare("INSERT OR REPLACE INTO last_addresses (holder, address, at) VALUES (?1, ?2, ?3);");
    s.bind(1, a.holder).bind(2, a.address).bind(3, a.at);
    return s.run();
}

bool eraseAddress(Database& db, std::string_view holder)
{
    auto s = db.prepare("DELETE FROM last_addresses WHERE holder = ?1;");
    s.bind(1, holder);
    return s.run();
}

} // namespace bq::persist::store
