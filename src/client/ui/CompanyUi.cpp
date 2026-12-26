// Companies on the client (Stage 12; docs/SOCIAL.md#companies): the charter form a registrar
// opens (the dialogue's "charter" answer), the invite prompt, /company in chat, and the company
// window (G, milestone 8): the roster (online first), ranks, notes, the message of the day, and
// inviting and managing members from it; milestone 9: the company purse, its hall, and a Hall
// Clerk's ledger (the dialogue's "hall" answer) for leasing one. What it offers follows
// game.json's rank table; the server checks everything again.
#include "ClientApp.h"

#include "ui/UiHelpers.h"

#include <algorithm>
#include <cctype>
#include <format>

namespace bq::client
{

namespace
{
std::string upper(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string trimmed(const std::string& s)
{
    const auto a = s.find_first_not_of(' ');
    if (a == std::string::npos) return {};
    return s.substr(a, s.find_last_not_of(' ') - a + 1);
}
} // namespace

void ClientApp::bindCompanyUi()
{
    if (ui::Node* r = m_ui.screen("company"))
    {
        if (ui::Node* b = r->find("co.close")) b->onClick = [this]
        { m_game.showCompany = false; };
        auto submit = [this, r]
        {
            ui::Node* in = r->find("co.input");
            if (!in) return;
            const std::string text = trimmed(in->edit.text());
            const std::string& mode = m_game.companyEdit;
            if (mode == "motd") companyCommand("motd " + text);
            else if (mode == "deposit")
            {
                if (text.empty() || text.size() > 10 || !std::all_of(text.begin(), text.end(), [](char ch)
                { return ch >= '0' && ch <= '9'; }))
                    return toast("How much gold? A whole number", true);
                sendAction(net::ActionKind::CompanyDeposit, {static_cast<i32>(std::min<long long>(std::stoll(text), 0x7FFFFFFF))});
            }
            else if (mode.starts_with("note:"))
                sendAction(net::ActionKind::CompanyNote, {}, {mode.substr(5), text});
            else if (!text.empty()) sendAction(net::ActionKind::CompanyInvite, {}, {text});
            else return;
            in->edit.setText("");
            m_game.companyEdit.clear();
            m_ui.setFocus(nullptr);
        };
        if (ui::Node* in = r->find("co.input")) in->onSubmit = [submit](const std::string&)
        { submit(); };
        if (ui::Node* b = r->find("co.go")) b->onClick = submit;
        if (ui::Node* b = r->find("co.cancel")) b->onClick = [this, r]
        {
            m_game.companyEdit.clear();
            if (ui::Node* in = r->find("co.input")) in->edit.setText("");
            m_ui.setFocus(nullptr);
        };
        if (ui::Node* b = r->find("co.motd.set")) b->onClick = [this, r]
        {
            m_game.companyEdit = "motd";
            if (ui::Node* in = r->find("co.input"))
            {
                in->edit.setText(m_game.company.motd);
                m_ui.setFocus(in);
            }
        };
        if (ui::Node* b = r->find("co.deposit")) b->onClick = [this, r]
        {
            m_game.companyEdit = "deposit";
            if (ui::Node* in = r->find("co.input"))
            {
                in->edit.setText("");
                m_ui.setFocus(in);
            }
        };
        if (ui::Node* b = r->find("co.release")) b->onClick = [this]
        { companyCommand("release"); };
        if (ui::Node* b = r->find("co.leave")) b->onClick = [this]
        {
            openMenu(std::format("Leave {} <{}>?", m_game.company.name, m_game.company.tag), {{"Leave", [this]
            { sendAction(net::ActionKind::CompanyLeave); }},
                                                                                                 {"Stay", [] {}}});
        };
        if (ui::Node* b = r->find("co.disband")) b->onClick = [this]
        { companyCommand("disband"); };
        if (ui::Node* n = r->find("co.list")) n->userText.clear();
    }
    if (ui::Node* r = m_ui.screen("company_charter"))
    {
        if (ui::Node* b = r->find("charter.close")) b->onClick = [this]
        {
            m_game.charterHidden = m_game.company.registrar;
            m_ui.setFocus(nullptr);
        };
        auto submit = [this, r]
        {
            const ui::Node* n = r->find("charter.name");
            const ui::Node* t = r->find("charter.tag");
            const std::string name = n ? trimmed(n->edit.text()) : std::string();
            const std::string tag = t ? upper(trimmed(t->edit.text())) : std::string();
            if (auto why = net::companyNameProblem(name); !why.empty()) return toast(why, true);
            if (auto why = net::companyTagProblem(tag); !why.empty()) return toast(why, true);
            sendAction(net::ActionKind::CompanyCharter, {static_cast<i32>(m_game.company.registrar)}, {name, tag});
            m_ui.setFocus(nullptr);
        };
        if (ui::Node* b = r->find("charter.go")) b->onClick = submit;
        if (ui::Node* t = r->find("charter.tag")) t->onSubmit = [submit](const std::string&)
        { submit(); };
    }
    if (ui::Node* r = m_ui.screen("company_hall"))
    {
        if (ui::Node* b = r->find("hall.close")) b->onClick = [this]
        { m_game.hallHidden = m_game.company.clerk; };
        if (ui::Node* b = r->find("hall.go")) b->onClick = [this]
        { sendAction(net::ActionKind::CompanyLease, {static_cast<i32>(m_game.company.clerk)}); };
    }
    if (ui::Node* r = m_ui.screen("company_invite"))
    {
        if (ui::Node* b = r->find("cinvite.accept")) b->onClick = [this]
        {
            sendAction(net::ActionKind::CompanyRespond, {1});
            m_game.companyInvite.reset();
        };
        if (ui::Node* b = r->find("cinvite.decline")) b->onClick = [this]
        {
            sendAction(net::ActionKind::CompanyRespond, {0});
            m_game.companyInvite.reset();
        };
    }
}

void ClientApp::updateCompanyWindow()
{
    auto& g = m_game;
    m_ui.show("company", g.showCompany);
    ui::Node* r = m_ui.screen("company");
    if (!r || !g.showCompany) return;
    const net::CompanyState& c = g.company;
    const bool member = c.id != 0;
    const u8 myRank = static_cast<u8>(c.rank);
    const auto& perms = m_content.config.companies.ranks[std::min<size_t>(myRank, 3)];
    auto set = [&](const char* id, auto fn)
    {
        if (ui::Node* n = r->find(id)) fn(*n);
    };
    set("co.title", [&](ui::Node& n)
    { n.text = member ? std::format("{} <{}>", c.name, c.tag) : std::string("Company"); });
    set("co.motd.box", [&](ui::Node& n)
    { n.visible = member; });
    set("co.motd", [&](ui::Node& n)
    { n.text = c.motd.empty() ? std::string("(none set)") : c.motd; });
    set("co.offline", [&](ui::Node& n)
    { n.visible = member; });
    set("co.edit", [&](ui::Node& n)
    { n.visible = member && (perms.invite || !g.companyEdit.empty() || perms.motd); });
    // The text box: invite (if the rank may), a member's note, the message of the day, or gold to pay in.
    const bool noting = g.companyEdit.starts_with("note:"), motd = g.companyEdit == "motd", deposit = g.companyEdit == "deposit";
    const bool editing = noting || motd || deposit;
    set("co.input", [&](ui::Node& n)
    {
        n.text = motd ? std::format("Message of the day (up to {} letters; empty clears it)", net::kCompanyMotdMax) :
            noting    ? std::format("A note for {} (up to {} letters)", g.companyEdit.substr(5), net::kCompanyNoteMax) :
            deposit   ? std::format("Gold to pay in (you have {})", g.character ? g.character->gold : 0) :
                        std::string("A player's name to invite");
        n.visible = perms.invite || editing;
        n.edit.maxBytes = static_cast<u32>(motd ? net::kCompanyMotdMax : noting ? net::kCompanyNoteMax :
                deposit                                                         ? 10 :
                                                                                  24);
    });
    set("co.go", [&](ui::Node& n)
    {
        n.text = motd ? "Set message" : noting ? "Save note" :
            deposit                            ? "Pay in" :
                                                 "Invite";
        n.visible = perms.invite || editing;
    });
    set("co.cancel", [&](ui::Node& n)
    { n.visible = editing; });
    set("co.motd.set", [&](ui::Node& n)
    { n.visible = perms.motd && !editing; });
    // The purse and the hall.
    set("co.purse.row", [&](ui::Node& n)
    { n.visible = member; });
    set("co.purse", [&](ui::Node& n)
    {
        n.text = c.hall.empty() ? std::format("Purse: {} gold. No hall: a Hall Clerk lets them.", c.gold) :
                                  std::format("Purse: {} gold. {}: {} gold rent due in {} day{}.", c.gold, c.hall, c.rentDue, c.rentDays, c.rentDays == 1 ? "" : "s");
    });
    set("co.deposit", [&](ui::Node& n)
    { n.visible = member && !editing; });
    set("co.release", [&](ui::Node& n)
    { n.visible = member && perms.hall && !c.hall.empty(); });
    set("co.leave", [&](ui::Node& n)
    { n.visible = member; });
    set("co.disband", [&](ui::Node& n)
    { n.visible = member && c.rank == net::CompanyRank::Leader; });

    std::vector<const net::CompanyState::Member*> ms;
    for (const auto& m : c.members) ms.push_back(&m);
    const ui::Node* off = r->find("co.offline");
    const bool showOffline = off && off->checked;
    // Online first, then by rank, then longest-serving.
    std::stable_sort(ms.begin(), ms.end(), [](const auto* a, const auto* b)
    {
        if (a->online != b->online) return a->online;
        if (a->rank != b->rank) return a->rank < b->rank;
        return a->days > b->days;
    });
    const auto online = std::count_if(ms.begin(), ms.end(), [](const auto* m)
    { return m->online; });
    set("co.summary", [&](ui::Node& n)
    {
        n.text = member ? std::format("{} member{}, {} online. You are {}.", ms.size(), ms.size() == 1 ? "" : "s", online, net::nameOf(c.rank)) : std::string();
    });
    set("co.hint", [&](ui::Node& n)
    {
        n.text = member ? "Right click or Manage: whisper, promote, notes..." :
                          std::format("You're not in a company. A guildmaster charters one for {} gold, or accept an invite.", m_content.config.companies.charterCost);
    });

    ui::Node* list = r->find("co.list");
    if (!list) return;
    std::string key = std::format("{}|{}|{}|{}", c.id, myRank, showOffline, g.companyEdit);
    for (const auto* m : ms) key += std::format("|{}{}{}{}{}{}", m->name, static_cast<int>(m->rank), m->online, m->level, m->days, m->note);
    if (!uih::changed(*list, key)) return;
    for (const auto* m : ms)
    {
        if (!m->online && !showOffline) continue;
        const std::string name = m->name;
        const bool self = name == m_playerName;
        const u8 rank = static_cast<u8>(m->rank);
        auto row = uih::row(8);
        auto who = uih::label(name, "bold", m->online ? 0u : 0x9A9488FFu);
        who->size.x = 120;
        row->add(std::move(who));
        auto rk = uih::label(net::nameOf(m->rank), "small", m->rank == net::CompanyRank::Leader ? 0xD4AF37FFu : 0xC8C0A8FFu);
        rk->size.x = 60;
        row->add(std::move(rk));
        auto state = uih::label(m->online ? std::format("level {}", m->level) : "offline", "small", m->online ? 0x8CD47EFFu : 0x9A9488FFu);
        state->size.x = 56;
        row->add(std::move(state));
        auto days = uih::label(m->days == 0 ? std::string("new") : std::format("{} d", m->days), "small", 0x9A9488FFu);
        days->size.x = 34;
        days->tooltip = "Days since they joined";
        row->add(std::move(days));
        auto note = uih::label(m->note, "small", 0xC8C0A8FFu);
        note->size.x = 190;
        row->add(std::move(note));
        // What I may do to them: only ever to a lower rank (the table says which), plus my own note.
        MenuItems items;
        if (!self && m->online)
        {
            items.push_back({"Whisper", [this, name]
            { openChat("/w " + name + " "); }});
            items.push_back({"Invite to party", [this, name]
            { sendAction(net::ActionKind::PartyInvite, {}, {name}); }});
        }
        const bool lower = rank > myRank;
        if (lower && perms.promote && rank - 1 > myRank)
            items.push_back({"Promote", [this, name]
            { sendAction(net::ActionKind::CompanyPromote, {}, {name}); }});
        if (lower && perms.promote && rank < 3)
            items.push_back({"Demote", [this, name]
            { sendAction(net::ActionKind::CompanyDemote, {}, {name}); }});
        if (self || (lower && perms.notes))
            items.push_back({self ? "Set my note" : "Set note", [this, name, r]
            {
                m_game.companyEdit = "note:" + name;
                if (ui::Node* in = r->find("co.input")) m_ui.setFocus(in);
            }});
        if (!self && c.rank == net::CompanyRank::Leader)
            items.push_back({"Make leader", [this, name]
            { companyCommand("lead " + name); }});
        if (lower && perms.kick)
            items.push_back({"Remove", [this, name]
            {
                openMenu("Remove " + name + " from the company?", {{"Remove", [this, name]
                { sendAction(net::ActionKind::CompanyKick, {}, {name}); }},
                                                                      {"Keep", [] {}}});
            }});
        if (!items.empty())
        {
            auto open = [this, name, items]
            { openMenu(name, items); };
            auto b = uih::button("Manage", open);
            b->size.x = 70;
            row->add(std::move(b));
            row->onRightClick = open;
        }
        list->add(std::move(row));
    }
    if (member && online <= 1 && ms.size() > 1 && !showOffline) list->add(uih::label("Nobody else is online. Tick Show offline to see everyone.", "small"));
}

void ClientApp::updateCompanyUi()
{
    auto& g = m_game;
    // A Hall Clerk's ledger: this hall, its terms, and whether you can lease it.
    const bool ledger = g.company.clerk != 0 && g.company.clerk != g.hallHidden;
    m_ui.show("company_hall", ledger);
    if (ui::Node* r = m_ui.screen("company_hall"); r && ledger)
    {
        const net::CompanyState& c = g.company;
        const bool member = c.id != 0;
        const auto& perms = m_content.config.companies.ranks[std::min<size_t>(static_cast<size_t>(c.rank), 3)];
        auto set = [&](const char* id, auto fn)
        {
            if (ui::Node* n = r->find(id)) fn(*n);
        };
        set("hall.title", [&](ui::Node& n)
        { n.text = c.hallName; });
        set("hall.status", [&](ui::Node& n)
        {
            n.text = c.hallStatus == 1 ? std::format("Your company's hall. Rent: {} gold in {} day{}.", c.rentDue, c.rentDays, c.rentDays == 1 ? "" : "s") :
                c.hallStatus == 2      ? std::format("Let to {}.", c.hallTenant) :
                                         std::string("To let.");
        });
        set("hall.terms", [&](ui::Node& n)
        {
            n.text = std::format("{} gold down from the company purse, which pays the first {} days; then {} gold every {} days. "
                                 "If the purse can't pay, the hall goes back on the books.",
                c.hallDown, c.rentPeriod, c.hallRent, c.rentPeriod);
        });
        std::string why;
        if (c.hallStatus == 0)
        {
            if (!member) why = "Only a company can lease a hall. A guildmaster charters one.";
            else if (!perms.hall) why = "Your rank can't lease a hall.";
            else if (!c.hall.empty()) why = "Your company already leases " + c.hall + ".";
            else if (c.gold < c.hallDown) why = std::format("The purse needs {} more gold: members pay in from the company window", c.hallDown - c.gold) + keyText(" ({key:company}).");
        }
        set("hall.problem", [&](ui::Node& n)
        { n.text = why; });
        set("hall.purse", [&](ui::Node& n)
        { n.text = member ? std::format("Company purse: {} gold", c.gold) : std::string(); });
        set("hall.go", [&](ui::Node& n)
        {
            n.visible = c.hallStatus == 0;
            n.enabled = why.empty();
        });
    }
    const bool charter = g.company.id == 0 && g.company.registrar != 0 && g.company.registrar != g.charterHidden;
    m_ui.show("company_charter", charter);
    if (ui::Node* r = m_ui.screen("company_charter"); r && charter)
    {
        const ui::Node* n = r->find("charter.name");
        const ui::Node* t = r->find("charter.tag");
        const std::string name = n ? trimmed(n->edit.text()) : std::string();
        const std::string tag = t ? upper(trimmed(t->edit.text())) : std::string();
        if (ui::Node* l = r->find("charter.name")) l->text = "Its name, 3 to 24 letters";
        if (ui::Node* l = r->find("charter.tag")) l->text = "2-4";
        if (ui::Node* l = r->find("charter.preview")) l->text = tag.empty() ? std::string() : std::format("<{}> {}", tag, m_playerName);
        std::string why = name.empty() ? std::string() : net::companyNameProblem(name);
        if (why.empty() && !tag.empty()) why = net::companyTagProblem(tag);
        if (ui::Node* l = r->find("charter.problem")) l->text = why;
        const u64 have = g.character ? g.character->gold : 0;
        if (ui::Node* l = r->find("charter.cost"))
        {
            l->text = std::format("{} gold (you have {})", g.company.charterCost, have);
            l->color = have < g.company.charterCost ? 0x9A3324FFu : 0x3A2A18FFu;
        }
        if (ui::Node* b = r->find("charter.go")) b->enabled = !name.empty() && !tag.empty() && why.empty() && have >= g.company.charterCost;
    }
    updateCompanyWindow();
    if (g.companyInvite && m_frameTime - g.companyInviteAt > 60.0) g.companyInvite.reset();
    m_ui.show("company_invite", g.companyInvite.has_value());
    if (ui::Node* r = m_ui.screen("company_invite"); r && g.companyInvite)
        if (ui::Node* t = r->find("cinvite.text"))
            t->text = std::format("{} invites you to join {} <{}>.", g.companyInvite->from, g.companyInvite->company, g.companyInvite->tag);
}

void ClientApp::companyCommand(const std::string& args)
{
    const auto sp = args.find(' ');
    std::string sub = args.substr(0, sp);
    const std::string arg = sp == std::string::npos ? std::string() : trimmed(args.substr(sp + 1));
    std::transform(sub.begin(), sub.end(), sub.begin(), [](unsigned char c)
    { return static_cast<char>(std::tolower(c)); });
    auto line = [this](const std::string& text)
    { addChatLine(net::ChatChannel::System, {}, {}, text); };
    if (sub == "invite") sendAction(net::ActionKind::CompanyInvite, {}, {arg});
    else if (sub == "kick" || sub == "remove") sendAction(net::ActionKind::CompanyKick, {}, {arg});
    else if (sub == "leave") sendAction(net::ActionKind::CompanyLeave);
    else if (sub == "promote") sendAction(net::ActionKind::CompanyPromote, {}, {arg});
    else if (sub == "demote") sendAction(net::ActionKind::CompanyDemote, {}, {arg});
    else if (sub == "lead")
    {
        if (arg.empty()) return line("/company lead name: hand on leadership (you become an Officer)");
        openMenu(std::format("Make {} the company's leader? You become an Officer.", arg), {{"Hand it on", [this, arg]
        { sendAction(net::ActionKind::CompanyLead, {}, {arg}); }},
                                                                                               {"Not now", [] {}}});
    }
    else if (sub == "motd") // no text clears it; sent in 64-byte pieces (an action's strings), joined by the server
    {
        if (arg.size() > net::kCompanyMotdMax) return line(std::format("The message of the day is at most {} letters", net::kCompanyMotdMax));
        std::vector<std::string> parts;
        for (size_t at = 0; at < arg.size(); at += net::kMaxIdLength) parts.push_back(arg.substr(at, net::kMaxIdLength));
        sendAction(net::ActionKind::CompanyMotd, {}, parts);
    }
    else if (sub == "note") sendAction(net::ActionKind::CompanyNote, {}, {m_playerName, arg}); // your own
    else if (sub == "setnote")
    {
        const auto at = arg.find(' ');
        sendAction(net::ActionKind::CompanyNote, {}, {arg.substr(0, at), at == std::string::npos ? std::string() : trimmed(arg.substr(at + 1))});
    }
    else if (sub == "disband")
        openMenu("Disband your company for good?", {{"Disband it", [this]
        { sendAction(net::ActionKind::CompanyDisband); }},
                                                       {"Keep it", [] {}}});
    else if (sub == "deposit" || sub == "pay")
    {
        if (arg.empty() || arg.size() > 10 || !std::all_of(arg.begin(), arg.end(), [](char ch)
        { return ch >= '0' && ch <= '9'; }))
            return line("/company deposit gold: put some of your gold in the company purse");
        sendAction(net::ActionKind::CompanyDeposit, {static_cast<i32>(std::min<long long>(std::stoll(arg), 0x7FFFFFFF))});
    }
    else if (sub == "release")
    {
        if (m_game.company.hall.empty()) return line("Your company has no hall.");
        openMenu(std::format("Give up {}? The down payment and rent paid aren't returned.", m_game.company.hall), {{"Give it up", [this]
        { sendAction(net::ActionKind::CompanyRelease); }},
                                                                                                                      {"Keep it", [] {}}});
    }
    else if (sub == "accept" || sub == "join")
    {
        if (!m_game.companyInvite) return line("No company invite to answer.");
        sendAction(net::ActionKind::CompanyRespond, {1});
        m_game.companyInvite.reset();
    }
    else if (sub == "decline")
    {
        if (!m_game.companyInvite) return line("No company invite to answer.");
        sendAction(net::ActionKind::CompanyRespond, {0});
        m_game.companyInvite.reset();
    }
    else if (sub.empty() || sub == "list" || sub == "roster")
    {
        const auto& c = m_game.company;
        if (c.id == 0) return line("You're not in a company. A guildmaster can charter one.");
        const auto online = std::count_if(c.members.begin(), c.members.end(), [](const auto& m)
        { return m.online; });
        line(std::format("{} <{}>: {} member{}, {} online. You are {}.", c.name, c.tag, c.members.size(), c.members.size() == 1 ? "" : "s", online,
            net::nameOf(c.rank)));
        if (!c.motd.empty()) line("Message of the day: " + c.motd);
        line(c.hall.empty() ? std::format("Purse: {} gold. No hall.", c.gold) :
                              std::format("Purse: {} gold. {}: {} gold rent due in {} days.", c.gold, c.hall, c.rentDue, c.rentDays));
        for (const auto& m : c.members)
            line(std::format("  {} ({}){}{}", m.name, net::nameOf(m.rank), m.online ? std::format(", level {}", m.level) : std::string(", offline"),
                m.note.empty() ? std::string() : ": " + m.note));
    }
    else
        line("/company [invite name | kick name | promote name | demote name | lead name | note text | setnote name text | motd text | deposit gold | release | leave | disband | accept | decline]");
}

} // namespace bq::client
