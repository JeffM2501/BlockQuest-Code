// Companies on the client (Stage 12; docs/SOCIAL.md#companies): the charter form a registrar
// opens (the dialogue's "charter" answer), the invite prompt, and /company in chat. The company
// window (G) comes with milestone 8.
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

void ClientApp::updateCompanyUi()
{
    auto& g = m_game;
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
        for (const auto& m : c.members)
            line(std::format("  {} ({}){}{}", m.name, net::nameOf(m.rank), m.online ? std::format(", level {}", m.level) : std::string(", offline"),
                m.note.empty() ? std::string() : ": " + m.note));
    }
    else
        line("/company [invite name | kick name | promote name | demote name | lead name | note text | setnote name text | motd text | leave | disband | accept | decline]");
}

} // namespace bq::client
