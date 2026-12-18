// Stage 12 milestone 12 (docs/SOCIAL.md#scripting): Lua for mail and companies. bq.mail.send puts
// a system letter in any player's mailbox (quest rewards by mail); bq.company.* reads companies
// and adds lines to their logs. The events (OnMailReceived, OnCompanyChanged, OnFriendOnline) are
// emitted where those things happen (GameServerMail/Company/Social.cpp).
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"

#include <sol/sol.hpp>

#include <ctime>
#include <format>

namespace bq::sim
{

namespace
{
constexpr size_t kMailFromMax = 32; // a system sender's name ("The Temple")
}

void GameServer::bindCommunityApi()
{
    sol::state& lua = m_scripts->lua();
    sol::table bq = lua["bq"];
    const ItemDatabase& db = m_content.items;

    // A player by entity id (as events give it) or by character name: their folded account.
    auto accountOf = [this](const sol::object& who) -> std::string
    {
        if (who.is<double>())
        {
            const Player* p = playerByEntity(static_cast<net::NetId>(who.as<double>()));
            return p ? p->account : std::string();
        }
        if (who.is<std::string>())
        {
            const std::string a = persist::foldName(who.as<std::string>());
            return m_accounts.contains(a) ? a : std::string();
        }
        return {};
    };

    // bq.mail.send(to, subject, body [, {from, gold, items = { {item, count, variant}, ... }}])
    //   -> true | false, why. A system letter: no postage, it can't be returned, and its gold and
    //   items come from nowhere. Bad arguments are errors; a missing player or a full mailbox is not.
    sol::table mail = lua.create_table();
    bq["mail"] = mail;
    mail.set_function("send", [this, &db, accountOf](const sol::object& to, const std::string& subject, const std::string& body, sol::optional<sol::table> opts) -> std::tuple<bool, std::string>
    {
        if (subject.empty() || subject.size() > net::kMailSubjectMax)
            throw sol::error(std::format("bq.mail.send: the subject must be 1..{} bytes", net::kMailSubjectMax));
        if (body.size() > net::kMailBodyMax) throw sol::error(std::format("bq.mail.send: the body is at most {} bytes", net::kMailBodyMax));
        persist::MailRecord letter;
        letter.fromName = "The Postmaster";
        if (opts)
        {
            const sol::table& o = *opts;
            if (auto from = o.get<sol::optional<std::string>>("from"))
            {
                if (from->empty() || from->size() > kMailFromMax) throw sol::error(std::format("bq.mail.send: from must be 1..{} bytes", kMailFromMax));
                letter.fromName = *from;
            }
            const double gold = o.get_or("gold", 0.0);
            if (gold < 0 || gold > net::kMailGoldMax || gold != static_cast<double>(static_cast<u64>(gold)))
                throw sol::error(std::format("bq.mail.send: gold must be a whole 0..{}", net::kMailGoldMax));
            letter.gold = static_cast<u64>(gold);
            if (auto items = o.get<sol::optional<sol::table>>("items"))
                for (size_t i = 1; i <= items->size(); ++i)
                {
                    const sol::table it = (*items)[i];
                    const std::string item = it.get_or("item", std::string());
                    const std::string var = it.get_or("variant", std::string());
                    const double count = it.get_or("count", 1.0);
                    const bool known = var.empty() ? db.item(item) != nullptr : (db.part(item) && db.material(var));
                    if (!known) throw sol::error("bq.mail.send: unknown item '" + item + (var.empty() ? "" : ":" + var) + "'");
                    const u32 most = db.maxStack(item);
                    if (count < 1 || count > most || count != static_cast<double>(static_cast<u32>(count)))
                        throw sol::error(std::format("bq.mail.send: {} count must be 1..{}", item, most));
                    letter.items.push_back(ItemStack{item, var, static_cast<u32>(count)});
                }
            if (letter.items.size() > net::kMailItemsMax) throw sol::error(std::format("bq.mail.send: at most {} items", net::kMailItemsMax));
        }
        letter.to = accountOf(to);
        if (letter.to.empty()) return {false, "no such player"};
        if (inboxSize(letter.to) >= net::kInboxMax) return {false, "their mailbox is full"};
        letter.id = m_nextMailId++;
        letter.subject = subject;
        letter.body = body;
        letter.sentAt = static_cast<i64>(std::time(nullptr));
        if (Player* o = playerByName(letter.to)) systemChat(*o, std::format("New mail from {}: {}", letter.fromName, subject));
        BQ_LOG_INFO("script", "mail: {} -> {}: {} gold, {} item(s)", letter.fromName, displayNameOf(letter.to), letter.gold, letter.items.size());
        const persist::MailRecord sent = letter;
        m_gold.made("scripts", sent.gold); // milestone 11: gold a script mails is new
        putMail(std::move(letter));
        flushCharacters(false);
        mailArrived(sent);
        return {true, ""};
    });

    // bq.company.* : a company as a table, or nil.
    sol::table company = lua.create_table();
    bq["company"] = company;
    auto info = [this](const persist::CompanyRecord& c, const std::string& account) -> sol::table
    {
        sol::table t = m_scripts->lua().create_table();
        t["id"] = static_cast<double>(c.id);
        t["name"] = c.name;
        t["tag"] = c.tag;
        t["motd"] = c.motd;
        t["gold"] = static_cast<double>(c.gold);
        t["hall"] = c.hall.empty() ? std::string() : hallName(c.hall);
        sol::table members = m_scripts->lua().create_table();
        for (size_t i = 0; i < c.members.size(); ++i)
        {
            const auto& mb = c.members[i];
            sol::table m = m_scripts->lua().create_table();
            m["name"] = mb.name;
            m["rank"] = std::string(net::nameOf(static_cast<net::CompanyRank>(mb.rank)));
            if (const Player* o = playerByName(mb.account)) m["player"] = static_cast<double>(o->id);
            else m["player"] = 0.0;
            members[i + 1] = m;
            if (mb.rank == 0) t["leader"] = mb.name;
            if (mb.account == account) t["rank"] = std::string(net::nameOf(static_cast<net::CompanyRank>(mb.rank)));
        }
        t["members"] = members;
        return t;
    };
    // bq.company.of(player) -> the company of a player (entity id or name), with their `rank`, or nil.
    company.set_function("of", [this, accountOf, info](const sol::object& who) -> sol::object
    {
        const std::string account = accountOf(who);
        const persist::CompanyRecord* c = account.empty() ? nullptr : companyOf(account);
        return c ? sol::make_object(m_scripts->lua(), info(*c, account)) : sol::make_object(m_scripts->lua(), sol::lua_nil);
    });
    // bq.company.find(name or tag) -> a company, or nil (names ignore case; tags are upper case).
    company.set_function("find", [this, info](const std::string& key) -> sol::object
    {
        const std::string folded = persist::foldName(key);
        for (const auto& [_, c] : m_companies)
            if (persist::foldName(c.name) == folded || c.tag == key) return sol::make_object(m_scripts->lua(), info(c, {}));
        return sol::make_object(m_scripts->lua(), sol::lua_nil);
    });
    // bq.company.log(company id, text) -> true if it has that company: a line in its log (the vault
    // window shows it), at most net::kCompanyLogTextMax bytes.
    company.set_function("log", [this](double id, const std::string& text) -> bool
    {
        if (text.empty() || text.size() > net::kCompanyLogTextMax)
            throw sol::error(std::format("bq.company.log: the text must be 1..{} bytes", net::kCompanyLogTextMax));
        auto it = m_companies.find(static_cast<i64>(id));
        if (it == m_companies.end()) return false;
        logCompany(it->second, text);
        saveCompany(it->second);
        flushCharacters(false);
        return true;
    });
}

} // namespace bq::sim
