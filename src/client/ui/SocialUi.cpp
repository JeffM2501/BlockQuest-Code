// The Social window (Stage 12; docs/SOCIAL.md#the-social-window): O opens it. Three tabs:
// - Who: who is online (WhoQuery / WhoList), filtered like /who; Whisper and Invite on each row.
// - Friends: your friends, online ones first with their level and where they are if the last
//   Who list has them; Whisper, Invite and Remove; the box adds one.
// - Ignore: who you ignore; Unignore; the box adds one.
#include "ClientApp.h"

#include "ui/UiHelpers.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>
#include <sstream>

namespace bq::client
{

void ClientApp::sendWhoQuery(const std::string& filter, bool toChat)
{
    // Words: "12" is a level, "10-15" a range, a class's id or name filters by class, anything
    // else is part of a name; "<TAG>" (Stage 12) a company's tag.
    std::string name, cls, tag;
    i32 lo = 0, hi = 0;
    std::istringstream in(filter);
    for (std::string w; in >> w;)
    {
        std::string lower = w;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c)
        { return static_cast<char>(std::tolower(c)); });
        const auto dash = lower.find('-');
        auto number = [](std::string_view s, i32& out)
        { return !s.empty() && std::from_chars(s.data(), s.data() + s.size(), out).ec == std::errc{}; };
        i32 a = 0, b = 0;
        if (lower.size() >= 3 && lower.front() == '<' && lower.back() == '>')
        {
            tag = lower.substr(1, lower.size() - 2);
            continue;
        }
        if (dash != std::string::npos && number(std::string_view(lower).substr(0, dash), a) && number(std::string_view(lower).substr(dash + 1), b))
        {
            lo = std::min(a, b);
            hi = std::max(a, b);
            continue;
        }
        if (number(lower, a) && std::to_string(a) == lower)
        {
            lo = hi = a;
            continue;
        }
        bool isClass = false;
        for (const auto& c : m_content.combat.classes())
        {
            std::string n = c.name;
            std::transform(n.begin(), n.end(), n.begin(), [](unsigned char ch)
            { return static_cast<char>(std::tolower(ch)); });
            if (c.id == lower || n == lower)
            {
                cls = c.id;
                isClass = true;
            }
        }
        if (!isClass) name = w;
    }
    m_game.whoToChat = toChat;
    sendAction(net::ActionKind::WhoQuery, {lo, hi}, {name, cls, tag});
}

void ClientApp::bindSocialWindow()
{
    ui::Node* r = m_ui.screen("social");
    if (!r) return;
    if (ui::Node* b = r->find("social.close")) b->onClick = [this]
    { m_game.showSocial = false; };
    for (const char* t : {"who", "friends", "ignore"})
        if (ui::Node* b = r->find(std::string("social.tab.") + t)) b->onClick = [this, t]
        {
            m_game.socialTab = t;
            if (m_game.socialTab == "who") sendWhoQuery({}, false);
        };
    auto submit = [this, r]
    {
        ui::Node* in = r->find("social.input");
        if (!in) return;
        const std::string text = in->edit.text();
        if (m_game.socialTab == "who") sendWhoQuery(text, false);
        else if (!text.empty())
        {
            sendAction(m_game.socialTab == "friends" ? net::ActionKind::FriendAdd : net::ActionKind::IgnoreAdd, {}, {text});
            in->edit.setText("");
        }
        m_ui.setFocus(nullptr);
    };
    if (ui::Node* in = r->find("social.input")) in->onSubmit = [submit](const std::string&)
    { submit(); };
    if (ui::Node* b = r->find("social.go")) b->onClick = submit;
    if (ui::Node* n = r->find("social.list")) n->userText.clear();
}

void ClientApp::updateSocialWindow()
{
    const auto& g = m_game;
    m_ui.show("social", g.showSocial);
    ui::Node* r = m_ui.screen("social");
    if (!r || !g.showSocial) return;
    for (const char* t : {"who", "friends", "ignore"})
        if (ui::Node* b = r->find(std::string("social.tab.") + t)) b->style = g.socialTab == t ? "tab_active" : "tab";
    const bool who = g.socialTab == "who", friends = g.socialTab == "friends";
    if (ui::Node* b = r->find("social.go")) b->text = who ? "Search" : friends ? "Add friend" :
                                                                                 "Ignore";
    if (ui::Node* in = r->find("social.input")) in->text = who ? "Name, class or level (10-15)" : "A player's name";

    auto classOf = [this](const std::string& id)
    {
        const ClassDef* c = m_content.combat.cls(id);
        return c ? c->name : std::string("Adventurer");
    };
    auto whoRow = [&g](const std::string& name) -> const net::WhoList::Row*
    {
        if (!g.who) return nullptr;
        for (const auto& row : g.who->rows)
            if (row.name == name) return &row;
        return nullptr;
    };
    auto actions = [this](ui::Node& row, const std::string& name)
    {
        auto w = uih::button("Whisper", [this, name]
        { openChat("/w " + name + " "); });
        w->size.x = 76;
        row.add(std::move(w));
        auto inv = uih::button("Invite", [this, name]
        { sendAction(net::ActionKind::PartyInvite, {}, {name}); });
        inv->size.x = 64;
        inv->tooltip = "Invite to your party";
        row.add(std::move(inv));
    };

    const std::string self = g.character ? m_playerName : std::string();
    ui::Node* hint = r->find("social.hint");
    ui::Node* list = r->find("social.list");
    if (!list) return;
    std::string key = g.socialTab;
    if (who && g.who)
        for (const auto& row : g.who->rows) key += std::format("|{}{}{}{}", row.name, row.level, row.cls, row.where);
    for (const auto& f : g.friends.friends) key += std::format("|f{}{}{}", f.name, f.online, f.level);
    for (const auto& n : g.friends.ignores) key += "|i" + n;
    if (!uih::changed(*list, key)) return;

    if (who)
    {
        if (hint)
            hint->text = !g.who                   ? "Asking who is online..." :
                g.who->total > g.who->rows.size() ? std::format("{} online match; the first {} by name.", g.who->total, g.who->rows.size()) :
                                                    std::format("{} online.", g.who->total);
        if (!g.who) return;
        for (const auto& w : g.who->rows)
        {
            auto row = uih::row(8);
            auto name = uih::label((w.tag.empty() ? "" : "<" + w.tag + "> ") + w.name, "bold");
            name->size.x = 130;
            row->add(std::move(name));
            auto lvl = uih::label(std::format("{} {}", w.level, classOf(w.cls)), "small");
            lvl->size.x = 100;
            row->add(std::move(lvl));
            auto where = uih::label(w.where, "small", 0xC8C0A8FFu);
            where->size.x = 115;
            row->add(std::move(where));
            if (w.name != self) actions(*row, w.name);
            list->add(std::move(row));
        }
        return;
    }
    if (friends)
    {
        std::vector<const net::FriendsState::Friend*> fs;
        for (const auto& f : g.friends.friends) fs.push_back(&f);
        std::stable_sort(fs.begin(), fs.end(), [](const auto* a, const auto* b)
        { return a->online && !b->online; });
        const auto online = std::count_if(fs.begin(), fs.end(), [](const auto* f)
        { return f->online; });
        if (hint) hint->text = fs.empty() ? "No friends yet. Type a name and Add friend (or /friend name)." :
                                            std::format("{} of {} online. They hear when you log in or out.", online, fs.size());
        for (const auto* f : fs)
        {
            auto row = uih::row(8);
            auto name = uih::label(f->name, "bold", f->online ? 0u : 0x9A9488FFu);
            name->size.x = 130;
            row->add(std::move(name));
            const auto* seen = whoRow(f->name);
            auto state = uih::label(f->online ? std::format("level {}", f->level) : "offline", "small", f->online ? 0x8CD47EFFu : 0x9A9488FFu);
            state->size.x = 70;
            row->add(std::move(state));
            auto where = uih::label(f->online && seen ? seen->where : "", "small", 0xC8C0A8FFu);
            where->size.x = 115;
            row->add(std::move(where));
            if (f->online) actions(*row, f->name);
            else
            {
                auto gap = uih::label(""); // keeps Remove in line with the online rows
                gap->size.x = 148.0f;      // Whisper (76) + spacing (8) + Invite (64)
                row->add(std::move(gap));
            }
            const std::string n = f->name;
            auto rm = uih::button("Remove", [this, n]
            { sendAction(net::ActionKind::FriendRemove, {}, {n}); });
            rm->size.x = 72;
            row->add(std::move(rm));
            list->add(std::move(row));
        }
        return;
    }
    if (hint) hint->text = g.friends.ignores.empty() ? "You aren't ignoring anyone." : "Their chat, whispers and invites don't reach you.";
    for (const auto& n : g.friends.ignores)
    {
        auto row = uih::row(8);
        auto name = uih::label(n, "bold");
        name->size.x = 200;
        row->add(std::move(name));
        auto un = uih::button("Unignore", [this, n]
        { sendAction(net::ActionKind::IgnoreRemove, {}, {n}); });
        un->size.x = 90;
        row->add(std::move(un));
        list->add(std::move(row));
    }
}

} // namespace bq::client
