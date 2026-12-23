// Stage 16 milestone 9: the audit log (docs/MODERATION.md#the-audit-log). Rows are gathered on the
// tick and written on the I/O thread with the characters they belong to. Searches run there too,
// after everything posted before them, and are answered on a later tick.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"
#include "bq/core/UtcText.h"
#include "bq/persist/IoThread.h"
#include "bq/sim/AuditDetail.h"

#include <algorithm>
#include <ctime>
#include <format>

namespace bq::sim
{
namespace
{

constexpr size_t kMaxLine = 400; // of a system chat line
constexpr i64 kDay = 86400;
constexpr double kPruneEvery = 6.0 * 3600.0;

i64 unixNow() { return static_cast<i64>(std::time(nullptr)); }

// "3 gold, Oak Log x16, Iron Sword" from a detail's gold and items.
std::string goodsText(const nlohmann::json& d, const char* gold, const char* items)
{
    std::string out;
    if (const u64 g = d.value(gold, u64{0})) out = std::format("{} gold", g);
    if (const auto it = d.find(items); it != d.end() && it->is_array())
        for (const auto& i : *it)
        {
            if (!i.is_object()) continue;
            const u32 n = i.value("count", 1u);
            out += (out.empty() ? "" : ", ") + i.value("name", std::string("?")) + (n > 1 ? std::format(" x{}", n) : std::string());
        }
    return out.empty() ? "nothing" : out;
}

} // namespace

const std::vector<std::string>& GameServer::auditKinds()
{
    static const std::vector<std::string> kinds{"trade", "sale", "mail_sent", "mail_taken", "mail_returned", "vault_in", "vault_out", "created", "claimed", "deleted",
        "login", "logout", "mod"};
    return kinds;
}

// Each item as what it was called then, with its id (and a piece of gear's uid, to follow one piece
// from hand to hand).
nlohmann::json auditItems(std::span<const SlotContent> items, const ItemDatabase& db)
{
    nlohmann::json out = nlohmann::json::array();
    for (const auto& c : items)
    {
        if (const auto* s = std::get_if<ItemStack>(&c))
        {
            nlohmann::json j{{"name", db.displayName(s->item, s->variant)}, {"item", s->item}, {"count", s->count}};
            if (!s->variant.empty()) j["variant"] = s->variant;
            out.push_back(std::move(j));
        }
        else if (const auto* g = std::get_if<GearInstance>(&c))
            out.push_back({{"name", gearName(*g, db)}, {"gear", g->gear}, {"uid", g->uid}});
    }
    return out;
}

std::string auditDetail(const nlohmann::json& object)
{
    // Text players typed may hold broken UTF-8: replaced, never thrown on.
    return object.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

void GameServer::audit(std::string_view kind, std::string actor, std::string target, std::string detail)
{
    if (!m_io) return;
    m_auditOps.push_back({unixNow(), std::string(kind), std::move(actor), std::move(target), std::move(detail)});
}

void GameServer::auditLogout(const Player& p)
{
    audit("logout", p.account, {}, auditDetail({{"address", p.address}, {"minutes", static_cast<i64>((m_now - p.joinedAt) / 60.0)}}));
}

void GameServer::pruneAudit()
{
    if (!m_io || m_now < m_auditPruneAt) return;
    m_auditPruneAt = m_now + kPruneEvery;
    m_io->post([before = unixNow() - m_cfg.auditDays * kDay](persist::Database& db)
    {
        if (const int n = persist::store::pruneAudit(db, before)) BQ_LOG_INFO("server", "audit log: {} old row(s) removed", n);
    });
}

std::string GameServer::auditText(const persist::AuditRow& r) const
{
    auto d = nlohmann::json::parse(r.detail, nullptr, false);
    if (!d.is_object()) d = nlohmann::json::object();
    const auto str = [&](const char* key)
    { return d.value(key, std::string()); };
    const std::string who = r.actor.empty() ? std::string("The server") : displayNameOf(r.actor);
    const std::string other = r.target.empty() ? str("other") : displayNameOf(r.target);
    std::string text;
    if (r.kind == "trade")
        text = std::format("{} gave {} {} for {}", who, other, goodsText(d, "gold", "items"), goodsText(d, "gold_back", "items_back"));
    else if (r.kind == "sale")
        text = std::format("{} sold {} {} for {} gold ({})", r.actor.empty() ? str("seller") : who, other, goodsText(d, "none", "items"), d.value("price", u64{0}), str("where"));
    else if (r.kind == "mail_sent") text = std::format("{} mailed {} {}: \"{}\"", who, other, goodsText(d, "gold", "items"), str("subject"));
    else if (r.kind == "mail_taken") text = std::format("{} took {} from {}'s letter \"{}\"", who, goodsText(d, "gold", "items"), other, str("subject"));
    else if (r.kind == "mail_returned") text = std::format("{}'s letter \"{}\" went back to {} with {}", who, str("subject"), other, goodsText(d, "gold", "items"));
    else if (r.kind == "vault_in") text = std::format("{} put {} in the vault of {}", who, goodsText(d, "gold", "items"), str("company"));
    else if (r.kind == "vault_out") text = std::format("{} took {} from the vault of {}", who, goodsText(d, "gold", "items"), str("company"));
    else if (r.kind == "created") text = std::format("{} was created", str("name"));
    else if (r.kind == "claimed") text = std::format("{} was claimed from a key file", str("name"));
    else if (r.kind == "deleted") text = std::format("{} was deleted at level {}", str("name"), d.value("level", 0));
    else if (r.kind == "login") text = std::format("{} came in from {}", who, str("address"));
    else if (r.kind == "logout") text = std::format("{} left after {} min", who, d.value("minutes", 0));
    else if (r.kind == "mod") text = std::format("{}: /{} ({})", who, str("command"), str("result"));
    else text = std::format("{} {} {}", r.kind, who, other);
    text = utcText(r.at) + "  " + text;
    if (text.size() > kMaxLine)
    {
        size_t end = kMaxLine - 3;
        while (end > 0 && (static_cast<u8>(text[end]) & 0xC0) == 0x80) --end; // never mid-character
        text = text.substr(0, end) + "...";
    }
    return text;
}

// Runs the search after everything already posted; tickAudit() hands the answer to the asker.
void GameServer::askAudit(u32 clientId, std::string title, persist::AuditQuery q)
{
    if (!m_io) return;
    flushCharacters(false); // what just happened is in it
    m_io->post([answers = m_auditAnswers, clientId, title = std::move(title), q = std::move(q)](persist::Database& db) mutable
    {
        AuditAnswer a{clientId, std::move(title), persist::store::searchAudit(db, q)};
        std::lock_guard lock(answers->mutex);
        answers->ready.push_back(std::move(a));
    });
}

void GameServer::tickAudit()
{
    pruneAudit();
    std::vector<AuditAnswer> ready;
    {
        std::lock_guard lock(m_auditAnswers->mutex);
        ready.swap(m_auditAnswers->ready);
    }
    for (const auto& a : ready)
    {
        std::vector<std::string> lines;
        lines.push_back(a.rows.empty() ? a.title + ": nothing" : std::format("{}, newest last:", a.title));
        for (auto it = a.rows.rbegin(); it != a.rows.rend(); ++it) lines.push_back(auditText(*it));
        if (a.clientId == 0)
        {
            for (const auto& l : lines) BQ_LOG_INFO("audit", "{}", l);
            continue;
        }
        const auto p = m_players.find(a.clientId);
        if (p == m_players.end() || roleOf(holderOf(p->second.account)) < Role::Mod) continue; // gone, or no longer one
        for (const auto& l : lines) systemChat(p->second, l);
    }
}

std::vector<persist::AuditRow> GameServer::auditRows(persist::AuditQuery q)
{
    std::vector<persist::AuditRow> out;
    if (!m_io) return out;
    flushCharacters(false);
    m_io->post([&out, &q](persist::Database& db)
    { out = persist::store::searchAudit(db, q); });
    m_io->flush();
    return out;
}

} // namespace bq::sim
