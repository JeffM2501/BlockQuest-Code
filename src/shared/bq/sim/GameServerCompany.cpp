// Stage 12 companies (docs/SOCIAL.md#companies): player organisations chartered at a registrar
// (a dialogue's "charter" answer) for game.json companies.charter_cost gold. One company per
// account; names and tags unique without regard to case. Ranks: Leader, Officer, Member,
// Initiate; game.json companies.ranks says what each may do (invite, remove, promote and demote,
// set notes: only ever to a lower rank; the Leader may do everything). Anyone may leave and set
// their own note; the Leader may disband or hand on leadership. When the Leader leaves, the longest-serving Officer takes over, else the
// longest-serving member; a company nobody is left in is gone. Every change is written with the
// character rows in one transaction (flushCharacters: m_companyOps rides along), so a charter and
// the gold it cost are saved together.
//
// Milestone 9, halls: every member may put gold in the company purse. A Hall Clerk lets the hall
// they stand in (named by their post, so both shifts let the same hall): a rank with "hall" leases
// it for companies.hall_down from the purse, which pays the first rent_days; then hall_rent comes
// out of the purse every rent_days. A purse that can't pay loses the hall (the lease lapses).
#include "bq/sim/GameServer.h"

#include "bq/sim/AuditDetail.h"
#include "bq/core/Log.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cctype>
#include <ctime>
#include <cstdio>
#include <format>

namespace bq::sim
{

namespace
{

net::ActionResult fail(u32 requestId, std::string msg) { return {requestId, false, std::move(msg)}; }
net::ActionResult done(u32 requestId, std::string msg = {}) { return {requestId, true, std::move(msg)}; }

i64 unixNow() { return static_cast<i64>(std::time(nullptr)); }

using Rank = net::CompanyRank;
constexpr u8 rankOf(Rank r) { return static_cast<u8>(r); }

constexpr double kCompanyInviteTimeout = 60.0; // seconds an invite can be answered
constexpr float kRegistrarKeep = 8.0f;         // metres: the charter form (and a hall ledger) closes past this
constexpr u64 kPurseMax = 2000000000;          // the most a company purse holds

std::string trimmed(std::string_view s)
{
    const auto a = s.find_first_not_of(' ');
    if (a == std::string_view::npos) return {};
    return std::string(s.substr(a, s.find_last_not_of(' ') - a + 1));
}

std::string upper(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string titled(const persist::CompanyRecord& c) { return std::format("{} <{}>", c.name, c.tag); }

} // namespace

persist::CompanyRecord* GameServer::companyOf(std::string_view account)
{
    const auto it = m_companyOf.find(std::string(account));
    if (it == m_companyOf.end()) return nullptr;
    const auto c = m_companies.find(it->second);
    return c == m_companies.end() ? nullptr : &c->second;
}

std::string GameServer::companyNameOf(net::NetId player) const
{
    const auto e = m_byEntity.find(player);
    if (e == m_byEntity.end()) return {};
    const auto p = m_players.find(e->second);
    if (p == m_players.end()) return {};
    const auto it = m_companyOf.find(p->second.account);
    if (it == m_companyOf.end()) return {};
    const auto c = m_companies.find(it->second);
    return c == m_companies.end() ? std::string() : c->second.name;
}

void GameServer::saveCompany(const persist::CompanyRecord& c)
{
    m_companyOps.push_back({false, c});
    for (const auto& mb : c.members)
        if (Player* o = playerByName(mb.account)) o->companyDirty = true;
}

void GameServer::companyChanged(const persist::CompanyRecord& c, const char* change, const std::string& member, const std::string& by)
{
    m_events.emit(GameEvent::OnCompanyChanged,
        {{"company", static_cast<double>(c.id)}, {"name", c.name}, {"tag", c.tag}, {"change", std::string(change)}, {"member", member}, {"by", by}});
}

void GameServer::disbandCompany(i64 id, const std::string& why, const std::string& by, const std::string& heir)
{
    const auto it = m_companies.find(id);
    if (it == m_companies.end()) return;
    companyChanged(it->second, "disbanded", {}, by);
    if (!heir.empty())
    {
        // The estate: the purse and the vault go to the last leader by mail, six things and up to
        // kMailGoldMax gold a letter. It goes past the inbox's limit: nothing is lost.
        const persist::CompanyRecord& c = it->second;
        std::vector<SlotContent> things;
        for (const auto& s : c.vault)
            if (!std::holds_alternative<std::monostate>(s)) things.push_back(s);
        u64 gold = c.gold;
        size_t next = 0;
        int letters = 0;
        while (gold > 0 || next < things.size())
        {
            persist::MailRecord m;
            m.id = m_nextMailId++;
            m.to = heir;
            m.fromName = c.name;
            m.subject = "The company's estate";
            m.body = std::format("{} was disbanded. What its purse and vault held comes to you, its last leader.", titled(c));
            m.sentAt = static_cast<i64>(std::time(nullptr));
            m.gold = std::min<u64>(gold, net::kMailGoldMax);
            gold -= m.gold;
            while (next < things.size() && m.items.size() < net::kMailItemsMax) m.items.push_back(things[next++]);
            const persist::MailRecord sent = m;
            putMail(std::move(m));
            mailArrived(sent);
            ++letters;
        }
        if (letters)
            if (Player* o = playerByName(heir))
                systemChat(*o, std::format("The purse and vault of {} wait at the mailbox: {} letter{}.", c.name, letters, letters == 1 ? "" : "s"));
    }
    for (const auto& mb : it->second.members)
    {
        m_companyOf.erase(mb.account);
        if (Player* o = playerByName(mb.account))
        {
            o->companyDirty = true;
            if (!why.empty()) systemChat(*o, why);
        }
    }
    BQ_LOG_INFO("server", "company {} disbanded", titled(it->second));
    m_companyOps.push_back({true, std::move(it->second)});
    m_companies.erase(it);
    flushCharacters(false);
}

void GameServer::removeFromCompany(persist::CompanyRecord& c, const std::string& account, const std::string& why)
{
    const auto it = std::find_if(c.members.begin(), c.members.end(), [&](const auto& m)
    { return m.account == account; });
    if (it == c.members.end()) return;
    const bool wasLeader = it->rank == rankOf(Rank::Leader);
    c.members.erase(it);
    m_companyOf.erase(account);
    if (Player* gone = playerByName(account)) gone->companyDirty = true;
    if (c.members.empty())
    {
        disbandCompany(c.id, {}, {}, account); // the last one out
        return;
    }
    std::string heir;
    if (wasLeader)
    { // the longest-serving Officer, else the longest-serving member (ties: who joined first)
        auto next = c.members.end();
        for (auto m = c.members.begin(); m != c.members.end(); ++m)
        {
            const bool officer = m->rank == rankOf(Rank::Officer);
            const bool bestOfficer = next != c.members.end() && next->rank == rankOf(Rank::Officer);
            if (next == c.members.end() || (officer && !bestOfficer) || (officer == bestOfficer && m->joined < next->joined)) next = m;
        }
        next->rank = rankOf(Rank::Leader);
        heir = next->name;
        companyChanged(c, "leader", heir);
    }
    for (const auto& mb : c.members)
        if (Player* o = playerByName(mb.account))
        {
            if (!why.empty()) systemChat(*o, why);
            if (!heir.empty()) systemChat(*o, heir + " now leads the company.");
        }
    saveCompany(c);
    flushCharacters(false);
}

void GameServer::loadTestJoin(Player& p)
{
    persist::CompanyRecord* c = nullptr;
    for (auto& [_, k] : m_companies)
        if (k.tag == "LOAD") c = &k;
    const i64 now = unixNow();
    if (!c)
    {
        persist::CompanyRecord fresh;
        fresh.id = m_nextCompanyId++;
        fresh.name = "Load Testers";
        fresh.tag = "LOAD";
        fresh.founded = now;
        fresh.motd = "Measuring rosters.";
        c = &(m_companies[fresh.id] = std::move(fresh));
    }
    if (static_cast<int>(c->members.size()) >= m_content.config.companies.maxMembers) return;
    // The first is the Leader; the rest Members. Online members' rosters catch up with the next presence round.
    c->members.push_back({p.account, p.name, rankOf(c->members.empty() ? Rank::Leader : Rank::Member), now});
    m_companyOf[p.account] = c->id;
    m_companyOps.push_back({false, *c}); // saved, but not saveCompany: that resends every roster at once
    for (const auto& mb : c->members)
        if (Player* o = playerByName(mb.account); o && o != &p) o->companyStale = true;
}

void GameServer::sendCompanyState(Player& p)
{
    p.companyDirty = false;
    net::CompanyState s;
    const persist::CompanyRecord* mineNow = companyOf(p.account);
    // The tag on their nameplate goes with the appearance, rebuilt when stats are (GameServerItems).
    if (p.appearanceData.tag != (mineNow ? mineNow->tag : std::string())) p.statsDirty = true;
    if (const persist::CompanyRecord* c = mineNow)
    {
        const i64 now = unixNow();
        s.id = static_cast<u32>(c->id);
        s.name = c->name;
        s.tag = c->tag;
        s.motd = c->motd;
        for (const auto& mb : c->members)
        {
            net::CompanyState::Member m;
            m.name = mb.name;
            m.rank = static_cast<Rank>(std::min<u8>(mb.rank, 3));
            if (const Player* o = playerByName(mb.account))
            {
                m.online = true;
                m.level = static_cast<u8>(std::clamp(o->level, 1, 255));
            }
            m.days = static_cast<u32>(std::max<i64>(0, now - mb.joined) / 86400);
            m.note = mb.note;
            if (mb.account == p.account) s.rank = m.rank;
            s.members.push_back(std::move(m));
        }
    }
    else if (p.registrar)
    {
        s.registrar = p.registrar;
        s.charterCost = static_cast<u32>(std::min<u64>(m_content.config.companies.charterCost, 0xFFFFFFFFu));
    }
    const auto& cfg = m_content.config.companies;
    auto gold32 = [](u64 g)
    { return static_cast<u32>(std::min<u64>(g, 0xFFFFFFFFu)); };
    if (mineNow)
    {
        s.gold = gold32(mineNow->gold);
        if (!mineNow->hall.empty())
        {
            s.hall = hallName(mineNow->hall);
            s.rentDays = static_cast<u16>(std::clamp<i64>((mineNow->hallPaidUntil - unixNow()) / 86400, 0, 0xFFFF));
            s.rentDue = gold32(cfg.hallRent);
        }
    }
    if (p.hallClerk)
    {
        s.clerk = p.hallClerk;
        s.hallName = hallName(p.hallKey);
        s.hallDown = gold32(cfg.hallDown);
        s.hallRent = gold32(cfg.hallRent);
        s.rentPeriod = static_cast<u16>(cfg.rentDays);
        for (const auto& [_, c] : m_companies)
            if (c.hall == p.hallKey)
            {
                s.hallStatus = &c == mineNow ? 1 : 2;
                if (s.hallStatus == 2) s.hallTenant = c.name;
            }
    }
    const auto bytes = net::encode(s);
    m_socialBytes += bytes.size(); // milestone 13: the load test reports it
    m_host.send(p.clientId, net::Channel::Control, bytes, true);
}

std::string GameServer::openCharter(Player& p, net::NetId registrar)
{
    if (p.account.empty()) return "A company needs a saved character";
    if (const persist::CompanyRecord* c = companyOf(p.account)) return "You already belong to " + c->name;
    p.registrar = registrar;
    p.companyDirty = true;
    return {};
}

std::string GameServer::hallKeyOf(net::NetId npc) const
{
    glm::vec3 at{0.0f};
    if (const auto it = m_staffPost.find(npc); it != m_staffPost.end())
        at = m_posts[static_cast<size_t>(it->second)].pos;
    else if (const Combatant* c = combatantOf(npc))
        at = c->position;
    else
        return {};
    return std::format("{},{},{}", floorToInt(at.x), floorToInt(at.y), floorToInt(at.z));
}

std::string GameServer::hallName(const std::string& key) const
{
    int x = 0, y = 0, z = 0;
    std::string town;
    if (std::sscanf(key.c_str(), "%d,%d,%d", &x, &y, &z) == 3)
        town = townNameAt(glm::vec3(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)) + glm::vec3(0.5f));
    return town.empty() ? std::string("Company hall") : "Company hall, " + town;
}

std::string GameServer::openHall(Player& p, net::NetId clerk)
{
    const std::string key = hallKeyOf(clerk);
    if (key.empty()) return "They have no hall to let";
    p.hallClerk = clerk;
    p.hallKey = key;
    p.companyDirty = true;
    return {};
}

bool GameServer::hallClerkNear(const Player& p) const
{
    if (!p.hallClerk) return false;
    const entt::entity e = entityOf(p.hallClerk);
    if (e == entt::null || !m_reg.valid(e)) return false;
    const Combatant* c = m_reg.try_get<Combatant>(e);
    return c && c->alive() && c->realm == p.realm && glm::length(c->position - p.sim.state.position) <= kRegistrarKeep;
}

void GameServer::sweepHallRent(i64 now)
{
    const u64 rent = m_content.config.companies.hallRent;
    const i64 period = static_cast<i64>(m_content.config.companies.rentDays) * 86400;
    bool any = false;
    for (auto& [_, c] : m_companies)
    {
        if (c.hall.empty() || c.hallPaidUntil > now) continue;
        u64 paid = 0;
        while (!c.hall.empty() && c.hallPaidUntil <= now)
        {
            if (c.gold < rent)
            {
                const std::string name = hallName(c.hall);
                for (const auto& mb : c.members)
                    if (Player* o = playerByName(mb.account))
                        systemChat(*o, std::format("<{}> The lease on {} has lapsed: the company purse couldn't pay the {} gold rent.", c.tag, name, rent));
                BQ_LOG_INFO("server", "{} lost {}: rent unpaid", titled(c), name);
                logCompany(c, std::format("The lease on {} lapsed: the purse couldn't pay the {} gold rent.", name, rent));
                companyChanged(c, "hall_lapsed", {});
                c.hall.clear();
                c.hallLeased = c.hallPaidUntil = 0;
                break;
            }
            c.gold -= rent;
            m_gold.sunk("companies", rent);
            paid += rent;
            c.hallPaidUntil += period;
        }
        if (paid) logCompany(c, std::format("{} gold rent paid from the purse.", paid));
        if (paid)
            for (const auto& mb : c.members)
                if (Player* o = playerByName(mb.account)) systemChat(*o, std::format("<{}> {} gold rent paid from the company purse.", c.tag, paid));
        saveCompany(c);
        any = true;
    }
    if (any) flushCharacters(false);
}

bool GameServer::registrarNear(const Player& p) const
{
    if (!p.registrar) return false;
    const entt::entity e = entityOf(p.registrar);
    if (e == entt::null || !m_reg.valid(e)) return false;
    const Combatant* c = m_reg.try_get<Combatant>(e);
    return c && c->alive() && c->realm == p.realm && glm::length(c->position - p.sim.state.position) <= kRegistrarKeep;
}

net::ActionResult GameServer::runCompanyAction(Player& p, const net::PlayerAction& a)
{
    const u32 rid = a.requestId;
    if (p.account.empty()) return fail(rid, "A company needs a saved character");
    const auto& cfg = m_content.config.companies;
    persist::CompanyRecord* mine = companyOf(p.account);
    auto myRank = [&]
    {
        for (const auto& mb : mine->members)
            if (mb.account == p.account) return mb.rank;
        return rankOf(Rank::Initiate);
    };
    switch (a.kind)
    {
        case net::ActionKind::CompanyCharter:
        {
            if (mine) return fail(rid, "You already belong to " + mine->name);
            if (!p.registrar || p.registrar != static_cast<net::NetId>(a.intAt(0)) || !registrarNear(p)) return fail(rid, "Ask a registrar to charter a company");
            const std::string name = trimmed(a.strAt(0));
            const std::string tag = upper(trimmed(a.strAt(1)));
            if (auto why = net::companyNameProblem(name); !why.empty()) return fail(rid, why);
            if (auto why = net::companyTagProblem(tag); !why.empty()) return fail(rid, why);
            if (m_names.blocked(name) || m_names.blocked(tag)) return fail(rid, "That name isn't allowed here"); // Stage 16
            const std::string nameKey = persist::foldName(name);
            for (const auto& [_, c] : m_companies)
            {
                if (persist::foldName(c.name) == nameKey) return fail(rid, "There is already a company called " + c.name);
                if (c.tag == tag) return fail(rid, std::format("{} already uses the tag {}", c.name, tag));
            }
            if (p.gold < cfg.charterCost) return fail(rid, std::format("A charter costs {} gold", cfg.charterCost));
            persist::CompanyRecord c;
            c.id = m_nextCompanyId++;
            c.name = name;
            c.tag = tag;
            c.founded = unixNow();
            c.members.push_back({p.account, p.name, rankOf(Rank::Leader), c.founded});
            p.gold -= cfg.charterCost;
            m_gold.sunk("companies", cfg.charterCost);
            p.characterSent = false;
            p.saveDirty = true;
            p.registrar = 0;
            m_companyOf[p.account] = c.id;
            const std::string title = titled(c);
            saveCompany(c);
            companyChanged(c, "chartered", p.name);
            m_companies[c.id] = std::move(c);
            flushCharacters(false); // the company and the gold it cost, in one transaction
            BQ_LOG_INFO("server", "{} chartered {}", p.name, title);
            return done(rid, std::format("You founded {} for {} gold", title, cfg.charterCost));
        }
        case net::ActionKind::CompanyInvite:
        {
            if (!mine) return fail(rid, "You're not in a company");
            if (!cfg.ranks[myRank()].invite) return fail(rid, "Your rank can't invite");
            Player* t = playerByName(a.strAt(0));
            if (!t) return fail(rid, a.strAt(0) + " is not online");
            if (t == &p) return fail(rid, "You're already in it");
            if (t->account.empty()) return fail(rid, t->name + " can't join a company");
            if (const persist::CompanyRecord* theirs = companyOf(t->account)) return fail(rid, t->name + " already belongs to " + theirs->name);
            if (static_cast<int>(mine->members.size()) >= cfg.maxMembers) return fail(rid, "Your company is full");
            if (ignoring(*t, p.account)) // as if declined (docs/SOCIAL.md#friends-and-ignore)
            {
                systemChat(p, t->name + " declined your invite.");
                return done(rid, "Invited " + t->name);
            }
            t->companyInvite = mine->id;
            t->companyInviteFrom = p.account;
            t->companyInviteAt = m_now;
            m_host.send(t->clientId, net::Channel::Control, net::encode(net::CompanyInvite{p.name, mine->name, mine->tag}), true);
            return done(rid, "Invited " + t->name);
        }
        case net::ActionKind::CompanyRespond:
        {
            if (!p.companyInvite || m_now - p.companyInviteAt > kCompanyInviteTimeout) return fail(rid, "No company invite to answer");
            const i64 id = p.companyInvite;
            Player* inviter = playerByName(p.companyInviteFrom);
            p.companyInvite = 0;
            p.companyInviteFrom.clear();
            const auto it = m_companies.find(id);
            if (it == m_companies.end()) return fail(rid, "That company is gone");
            persist::CompanyRecord& c = it->second;
            if (a.intAt(0) == 0)
            {
                if (inviter) systemChat(*inviter, p.name + " declined your invite.");
                return done(rid);
            }
            if (mine) return fail(rid, "You already belong to " + mine->name);
            if (static_cast<int>(c.members.size()) >= cfg.maxMembers) return fail(rid, "Their company is full");
            for (const auto& mb : c.members)
                if (Player* o = playerByName(mb.account)) systemChat(*o, p.name + " joined the company.");
            c.members.push_back({p.account, p.name, rankOf(Rank::Initiate), unixNow()});
            m_companyOf[p.account] = c.id;
            p.registrar = 0;
            companyChanged(c, "joined", p.name);
            saveCompany(c);
            flushCharacters(false);
            return done(rid, "You joined " + titled(c));
        }
        case net::ActionKind::CompanyLeave:
        {
            if (!mine) return fail(rid, "You're not in a company");
            const std::string title = titled(*mine);
            companyChanged(*mine, "left", p.name);
            removeFromCompany(*mine, p.account, p.name + " left the company.");
            return done(rid, "You left " + title);
        }
        case net::ActionKind::CompanyKick:
        {
            if (!mine) return fail(rid, "You're not in a company");
            const std::string who = persist::foldName(a.strAt(0));
            const auto it = std::find_if(mine->members.begin(), mine->members.end(), [&](const auto& m)
            { return m.account == who; });
            if (it == mine->members.end()) return fail(rid, a.strAt(0) + " isn't in your company");
            if (who == p.account) return fail(rid, "To go, leave the company");
            const u8 mr = myRank();
            if (it->rank <= mr) return fail(rid, "You can only remove a lower rank");
            if (!cfg.ranks[mr].kick) return fail(rid, "Your rank can't remove members");
            const std::string name = it->name, title = titled(*mine);
            companyChanged(*mine, "removed", name, p.name);
            removeFromCompany(*mine, who, name + " was removed from the company.");
            if (Player* t = playerByName(who)) systemChat(*t, "You were removed from " + title + ".");
            return done(rid, "Removed " + name);
        }
        case net::ActionKind::CompanyDisband:
        {
            if (!mine) return fail(rid, "You're not in a company");
            if (myRank() != rankOf(Rank::Leader)) return fail(rid, "Only the leader can disband the company");
            const std::string title = titled(*mine);
            disbandCompany(mine->id, title + " was disbanded by " + p.name + ".", p.name, p.account);
            return done(rid);
        }
        case net::ActionKind::CompanyMotd:
        {
            if (!mine) return fail(rid, "You're not in a company");
            if (!cfg.ranks[myRank()].motd) return fail(rid, "Your rank can't set the message of the day");
            // Up to 200 bytes in an action's 64-byte strings: the client splits it, in order.
            const std::string raw = a.strAt(0) + a.strAt(1) + a.strAt(2) + a.strAt(3);
            if (raw.size() > net::kCompanyMotdMax) return fail(rid, std::format("The message of the day is at most {} letters", net::kCompanyMotdMax));
            const std::string motd = trimmed(net::sanitizeChat(raw));
            if (motd.size() > net::kCompanyMotdMax) return fail(rid, std::format("The message of the day is at most {} letters", net::kCompanyMotdMax));
            mine->motd = motd;
            companyChanged(*mine, "motd", {}, p.name);
            for (const auto& mb : mine->members)
                if (Player* o = playerByName(mb.account))
                {
                    o->companyDirty = true;
                    if (!motd.empty()) systemChat(*o, std::format("<{}> Message of the day ({}): {}", mine->tag, p.name, motd));
                }
            saveCompany(*mine);
            flushCharacters(false);
            return done(rid, motd.empty() ? "Message of the day cleared" : "Message of the day set");
        }
        case net::ActionKind::CompanyPromote:
        case net::ActionKind::CompanyDemote:
        case net::ActionKind::CompanyLead:
        case net::ActionKind::CompanyNote:
        {
            if (!mine) return fail(rid, "You're not in a company");
            const std::string who = persist::foldName(a.strAt(0));
            const auto it = std::find_if(mine->members.begin(), mine->members.end(), [&](const auto& m)
            { return m.account == who; });
            if (it == mine->members.end()) return fail(rid, a.strAt(0) + " isn't in your company");
            const u8 mr = myRank();
            const bool self = who == p.account;
            auto tell = [&](const std::string& text)
            {
                for (const auto& mb : mine->members)
                    if (Player* o = playerByName(mb.account)) systemChat(*o, text);
            };
            if (a.kind == net::ActionKind::CompanyNote)
            {
                const std::string note = trimmed(net::sanitizeChat(a.strAt(1)));
                if (note.size() > net::kCompanyNoteMax) return fail(rid, std::format("A note is at most {} letters", net::kCompanyNoteMax));
                if (!self && it->rank <= mr) return fail(rid, "You can only set your own note, or a lower rank's");
                if (!self && !cfg.ranks[mr].notes) return fail(rid, "Your rank can't set others' notes");
                it->note = note;
                saveCompany(*mine);
                flushCharacters(false);
                return done(rid, note.empty() ? "Note cleared" : "Note set");
            }
            if (self) return fail(rid, "Not yourself");
            if (it->rank <= mr) return fail(rid, "Only for a lower rank than yours");
            if (a.kind == net::ActionKind::CompanyLead)
            {
                if (mr != rankOf(Rank::Leader)) return fail(rid, "Only the leader can hand on leadership");
                for (auto& mb : mine->members)
                    if (mb.account == p.account) mb.rank = rankOf(Rank::Officer);
                it->rank = rankOf(Rank::Leader);
                const std::string name = it->name;
                tell(std::format("{} handed leadership to {}.", p.name, name));
                companyChanged(*mine, "leader", name, p.name);
                saveCompany(*mine);
                flushCharacters(false);
                return done(rid, name + " leads the company now");
            }
            if (!cfg.ranks[mr].promote) return fail(rid, "Your rank can't promote or demote");
            const bool up = a.kind == net::ActionKind::CompanyPromote;
            if (up && it->rank - 1 <= mr)
                return fail(rid, mr == rankOf(Rank::Leader) ? "Officer is as high as a promotion goes: /company lead hands on leadership" : "Only to a rank below yours");
            if (!up && it->rank >= rankOf(Rank::Initiate)) return fail(rid, it->name + " is already an Initiate");
            it->rank = static_cast<u8>(up ? it->rank - 1 : it->rank + 1);
            const std::string name = it->name, rank = net::nameOf(static_cast<Rank>(it->rank));
            tell(std::format("{} {} {} to {}.", p.name, up ? "promoted" : "demoted", name, rank));
            companyChanged(*mine, up ? "promoted" : "demoted", name, p.name);
            saveCompany(*mine);
            flushCharacters(false);
            const bool an = rank.front() == 'O' || rank.front() == 'I'; // an Officer, an Initiate
            return done(rid, std::format("{} is {} {} now", name, an ? "an" : "a", rank));
        }
        case net::ActionKind::CompanyDeposit:
        {
            if (!mine) return fail(rid, "You're not in a company");
            const i64 amount = a.intAt(0);
            if (amount <= 0) return fail(rid, "How much gold?");
            if (static_cast<u64>(amount) > p.gold) return fail(rid, "You don't have that much gold");
            if (mine->gold + static_cast<u64>(amount) > kPurseMax) return fail(rid, "The company purse can't hold that much");
            p.gold -= static_cast<u64>(amount);
            p.characterSent = false;
            p.saveDirty = true;
            mine->gold += static_cast<u64>(amount);
            logCompany(*mine, std::format("{} paid {} gold into the purse.", p.name, amount));
            audit("vault_in", p.account, {}, auditDetail({{"company", mine->name}, {"gold", amount}}));
            saveCompany(*mine);
            flushCharacters(false); // your gold and the purse, in one transaction
            return done(rid, std::format("Put {} gold in the company purse", amount));
        }
        case net::ActionKind::CompanyLease:
        {
            if (!mine) return fail(rid, "Only a company can lease a hall");
            if (!p.hallClerk || p.hallClerk != static_cast<net::NetId>(a.intAt(0)) || !hallClerkNear(p)) return fail(rid, "Ask a Hall Clerk to lease a hall");
            if (!cfg.ranks[myRank()].hall) return fail(rid, "Your rank can't lease a hall");
            if (!mine->hall.empty()) return fail(rid, "Your company already leases " + hallName(mine->hall));
            for (const auto& [_, c] : m_companies)
                if (c.hall == p.hallKey) return fail(rid, c.name + " leases this hall");
            if (mine->gold < cfg.hallDown)
                return fail(rid, std::format("The lease takes {} gold from the company purse, which holds {}", cfg.hallDown, mine->gold));
            mine->gold -= cfg.hallDown;
            mine->hall = p.hallKey;
            mine->hallLeased = unixNow();
            mine->hallPaidUntil = mine->hallLeased + static_cast<i64>(cfg.rentDays) * 86400;
            const std::string name = hallName(mine->hall);
            for (const auto& mb : mine->members)
                if (Player* o = playerByName(mb.account)) systemChat(*o, std::format("<{}> {} leased {}.", mine->tag, p.name, name));
            for (auto& [_, o] : m_players) // everyone with this ledger open sees it taken
                if (o.hallKey == mine->hall) o.companyDirty = true;
            BQ_LOG_INFO("server", "{} leased {} ({})", titled(*mine), name, mine->hall);
            logCompany(*mine, std::format("{} leased {} for {} gold.", p.name, name, cfg.hallDown));
            companyChanged(*mine, "hall_leased", {}, p.name);
            saveCompany(*mine);
            flushCharacters(false);
            return done(rid, std::format("Leased {} for {} gold", name, cfg.hallDown));
        }
        case net::ActionKind::CompanyRelease:
        {
            if (!mine) return fail(rid, "You're not in a company");
            if (mine->hall.empty()) return fail(rid, "Your company has no hall");
            if (!cfg.ranks[myRank()].hall) return fail(rid, "Your rank can't give up the hall");
            const std::string key = mine->hall, name = hallName(key);
            mine->hall.clear();
            mine->hallLeased = mine->hallPaidUntil = 0;
            for (const auto& mb : mine->members)
                if (Player* o = playerByName(mb.account)) systemChat(*o, std::format("<{}> {} gave up {}.", mine->tag, p.name, name));
            for (auto& [_, o] : m_players)
                if (o.hallKey == key) o.companyDirty = true;
            logCompany(*mine, std::format("{} gave up {}.", p.name, name));
            companyChanged(*mine, "hall_released", {}, p.name);
            saveCompany(*mine);
            flushCharacters(false);
            return done(rid, "Gave up " + name);
        }
        default: return fail(rid, "Not a company action");
    }
}

} // namespace bq::sim
