// The mail window (Stage 12; docs/SOCIAL.md#the-mail-window): E on a mailbox opens it, and it
// closes when you walk more than 6 blocks away (the server checks the same reach). Two tabs:
// - Inbox: letters newest first, unread ones marked; the open one on parchment with what it
//   carries, Take all, Return to sender and Delete. Opening an unread letter marks it read.
// - Send: to, subject, message, gold and up to 6 attachments picked from the bag below; postage
//   is 2 gold a letter and 1 an item.
#include "ClientApp.h"

#include "bq/net/SocialMessages.h"
#include "ui/UiHelpers.h"

#include <algorithm>
#include <charconv>
#include <format>

namespace bq::client
{

namespace
{
constexpr i32 kMailboxReach = 6;          // blocks; matches the server
constexpr ui::Color kInk = 0x3A2A18FF;      // text on parchment
constexpr ui::Color kInkFaint = 0x6B5A44FF;

std::string carried(u32 gold, size_t items)
{
    std::string s;
    if (gold > 0) s = std::format("{} gold", gold);
    if (items > 0) s += (s.empty() ? "" : ", ") + std::format("{} item{}", items, items == 1 ? "" : "s");
    return s;
}

std::string timeLeft(u32 seconds, bool returned)
{
    const u32 days = seconds / 86400;
    const char* then = returned ? "deleted" : "returned";
    if (days == 0) return std::format("{} within a day", then);
    return std::format("{} in {} day{}", then, days, days == 1 ? "" : "s");
}

std::string trimmed(std::string s)
{
    const auto a = s.find_first_not_of(" \t");
    if (a == std::string::npos) return {};
    return s.substr(a, s.find_last_not_of(" \t") - a + 1);
}

std::string shortened(const std::string& s, size_t n) { return s.size() <= n ? s : s.substr(0, n - 3) + "..."; }

u32 typedGold(const ui::Node* n)
{
    if (!n) return 0;
    const std::string& t = n->edit.text();
    long long v = 0;
    std::from_chars(t.data(), t.data() + t.size(), v);
    return static_cast<u32>(std::clamp<long long>(v, 0, net::kMailGoldMax));
}
} // namespace

void ClientApp::openMailbox(const glm::ivec3& cell)
{
    m_game.showMail = true;
    m_game.mailboxAt = cell;
    m_game.mailSending = false;
}

void ClientApp::closeMailWindow()
{
    if (!m_game.showMail) return;
    m_game.showMail = false;
    m_game.mailboxAt.reset();
    m_ui.setFocus(nullptr);
}

void ClientApp::onMailSent()
{
    m_game.mailSendRequest = 0;
    m_game.mailSlots.clear();
    m_game.mailCounts.clear();
    if (ui::Node* r = m_ui.screen("mail"))
    {
        for (const char* id : {"mail.subject", "mail.body"})
            if (ui::Node* n = r->find(id)) n->edit.setText("");
        if (ui::Node* n = r->find("mail.gold")) n->edit.setText("0");
    }
}

void ClientApp::bindMailWindow()
{
    ui::Node* r = m_ui.screen("mail");
    if (!r) return;
    if (ui::Node* b = r->find("mail.close")) b->onClick = [this]
    { closeMailWindow(); };
    if (ui::Node* b = r->find("mail.tab.inbox")) b->onClick = [this]
    { m_game.mailSending = false; };
    if (ui::Node* b = r->find("mail.tab.send")) b->onClick = [this]
    { m_game.mailSending = true; };
    if (ui::Node* g = r->find("mail.gold")) g->onSubmit = [this, g](const std::string&)
    {
        g->edit.setText(std::to_string(typedGold(g)));
        m_ui.setFocus(nullptr);
    };
    auto send = [this, r]
    {
        auto text = [r](const char* id)
        {
            const ui::Node* n = r->find(id);
            return n ? n->edit.text() : std::string();
        };
        net::MailSend m;
        m.to = trimmed(text("mail.to"));
        if (m.to.empty()) return toast("Who is it to?", true);
        m.subject = trimmed(text("mail.subject"));
        m.body = text("mail.body");
        m.gold = typedGold(r->find("mail.gold"));
        for (size_t i = 0; i < m_game.mailSlots.size(); ++i)
            m.items.emplace_back(static_cast<u8>(m_game.mailSlots[i]), i < m_game.mailCounts.size() ? m_game.mailCounts[i] : 0u);
        if (!m_online) return toast("Connect to a server to send mail", true);
        m.requestId = m_game.nextRequest++;
        m_game.mailSendRequest = m.requestId;
        m_net.send(net::Channel::Control, net::encode(m), true);
        m_ui.setFocus(nullptr);
    };
    if (ui::Node* b = r->find("mail.go")) b->onClick = send;
    for (const char* id : {"mail.list", "mail.letter", "mail.attached", "mail.bag"})
        if (ui::Node* n = r->find(id)) n->userText.clear();
}

void ClientApp::updateMailWindow()
{
    auto& g = m_game;
    if (g.showMail && g.mailboxAt && m_world)
    { // walked away, or the mailbox is gone
        const glm::vec3 c = m_player.position + glm::vec3(0.0f, 1.0f, 0.0f);
        const glm::ivec3 at = *g.mailboxAt;
        const glm::ivec3 d = at - glm::ivec3(floorToInt(c.x), floorToInt(c.y), floorToInt(c.z));
        const auto box = m_content.blockRegistry.find("mailbox");
        if (std::max({std::abs(d.x), std::abs(d.y), std::abs(d.z)}) > kMailboxReach || !box || m_world->voxelAt(at.x, at.y, at.z).material() != *box)
            closeMailWindow();
    }
    m_ui.show("mail", g.showMail);
    ui::Node* r = m_ui.screen("mail");
    if (!r || !g.showMail) return;
    if (ui::Node* b = r->find("mail.tab.inbox")) b->style = g.mailSending ? "tab" : "tab_active";
    if (ui::Node* b = r->find("mail.tab.send")) b->style = g.mailSending ? "tab_active" : "tab";
    if (ui::Node* n = r->find("mail.inbox")) n->visible = !g.mailSending;
    if (ui::Node* n = r->find("mail.send")) n->visible = g.mailSending;
    const auto& letters = g.mail.letters;
    const auto unread = std::count_if(letters.begin(), letters.end(), [](const auto& l)
    { return !(l.flags & net::MailState::kRead); });
    if (ui::Node* n = r->find("mail.count"))
        n->text = letters.empty() ? std::string() : std::format("{} letter{}, {} unread", letters.size(), letters.size() == 1 ? "" : "s", unread);

    if (!g.mailSending)
    {
        const net::MailState::Letter* open = nullptr;
        for (const auto& l : letters)
            if (l.id == g.mailOpen) open = &l;
        if (ui::Node* list = r->find("mail.list"))
        {
            std::string key = std::to_string(g.mailOpen);
            for (const auto& l : letters) key += std::format("|{}:{}:{}:{}", l.id, l.flags, l.gold, l.items.size());
            if (uih::changed(*list, key))
            {
                if (letters.empty()) list->add(uih::label("Your mailbox is empty.", "small"));
                for (const auto& l : letters)
                {
                    const bool isUnread = !(l.flags & net::MailState::kRead);
                    const std::string from = l.from.empty() ? std::string("The post") : l.from;
                    const std::string what = carried(l.gold, l.items.size());
                    auto b = uih::button(std::format("{}{}: {}{}", isUnread ? "* " : "", from, shortened(l.subject, 26), what.empty() ? "" : "  +"),
                        [this, id = l.id, isUnread]
                    {
                        m_game.mailOpen = id;
                        if (isUnread) sendAction(net::ActionKind::MailRead, {static_cast<i32>(id)});
                    },
                        l.id == g.mailOpen ? "choice_on" : "choice");
                    b->textAlign = ui::Align::Start;
                    b->size.x = 290.0f;
                    b->fontOverride = isUnread ? "bold" : "";
                    b->tooltip = (l.flags & net::MailState::kReturned ? "Returned unclaimed" : "From " + from) + (what.empty() ? "" : " with " + what) + "; " +
                        timeLeft(l.expiresIn, l.flags & net::MailState::kReturned);
                    list->add(std::move(b));
                }
            }
        }
        if (ui::Node* body = r->find("mail.letter"))
        {
            const std::string key = open ? std::format("{}:{}:{}:{}:{}", open->id, open->flags, open->gold, open->items.size(), open->expiresIn / 86400) : "none" + std::to_string(letters.size());
            if (uih::changed(*body, key))
            {
                if (!open)
                {
                    body->add(uih::label(letters.empty() ? "No letters. Send one from the Send tab." : "Pick a letter on the left.", "", kInkFaint));
                    return;
                }
                const bool returned = open->flags & net::MailState::kReturned;
                body->add(uih::label(open->subject, "heading", kInk));
                body->add(uih::label(returned ? "Came back from " + open->from + ", unclaimed" : "From " + (open->from.empty() ? std::string("the post") : open->from), "small", kInkFaint));
                auto text = uih::wrapped(open->body.empty() ? std::string("(no message)") : open->body, 368.0f);
                text->color = kInk;
                body->add(std::move(text));
                if (open->gold > 0)
                {
                    auto row = uih::row(6);
                    auto icon = uih::node(ui::NodeType::Icon);
                    icon->icon = "coins";
                    icon->color = 0xD4AF37FF;
                    row->add(std::move(icon));
                    row->add(uih::label(std::format("{} gold", open->gold), "bold", kInk));
                    body->add(std::move(row));
                }
                if (!open->items.empty())
                {
                    auto row = uih::row(4);
                    for (const auto& c : open->items)
                    {
                        auto s = uih::node(ui::NodeType::Slot, "slot");
                        s->size = {40, 40};
                        fillSlot(*s, c);
                        row->add(std::move(s));
                    }
                    body->add(std::move(row));
                }
                body->add(uih::label(timeLeft(open->expiresIn, returned), "small", kInkFaint));
                auto spacer = uih::node(ui::NodeType::Spacer);
                spacer->fillH = true;
                body->add(std::move(spacer));
                auto buttons = uih::row(8);
                const i32 id = static_cast<i32>(open->id);
                const bool carries = open->gold > 0 || !open->items.empty();
                auto take = uih::button("Take all", [this, id]
                { sendAction(net::ActionKind::MailTake, {id}); });
                take->enabled = carries;
                take->size.x = 100;
                buttons->add(std::move(take));
                auto back = uih::button("Return", [this, id]
                { sendAction(net::ActionKind::MailReturn, {id}); });
                back->enabled = !returned && !open->from.empty();
                back->tooltip = returned ? "It has already come back once" : "Send it back to " + open->from + ", unopened";
                back->size.x = 90;
                buttons->add(std::move(back));
                auto del = uih::button("Delete", [this, id]
                {
                    m_game.mailOpen = 0;
                    sendAction(net::ActionKind::MailDelete, {id});
                });
                del->enabled = !carries;
                del->tooltip = carries ? "Take what it carries first" : "";
                del->size.x = 90;
                buttons->add(std::move(del));
                body->add(std::move(buttons));
            }
        }
        return;
    }

    // Send. Attachments follow the bag: a slot emptied or changed since drops off.
    for (size_t i = 0; i < g.mailSlots.size();)
    {
        const SlotContent& c = g.inv.at(g.mailSlots[i]);
        const auto* st = std::get_if<ItemStack>(&c);
        if (std::holds_alternative<std::monostate>(c) || (st && i < g.mailCounts.size() && g.mailCounts[i] >= st->count))
        {
            g.mailSlots.erase(g.mailSlots.begin() + static_cast<std::ptrdiff_t>(i));
            if (i < g.mailCounts.size()) g.mailCounts.erase(g.mailCounts.begin() + static_cast<std::ptrdiff_t>(i));
        }
        else ++i;
    }
    g.mailCounts.resize(g.mailSlots.size(), 0);
    if (ui::Node* n = r->find("mail.to")) n->text = "A player's name";
    if (ui::Node* n = r->find("mail.subject")) n->text = "What it's about";
    if (ui::Node* n = r->find("mail.body")) n->text = "Your message (up to 500 letters)";
    const u64 have = g.character ? g.character->gold : 0;
    if (ui::Node* n = r->find("mail.have")) n->text = std::format("You have {}", have);
    const u32 gold = typedGold(r->find("mail.gold"));
    const u64 postage = net::kMailPostage + net::kMailPostagePerItem * g.mailSlots.size();
    if (ui::Node* n = r->find("mail.postage"))
    {
        n->text = std::format("Postage {} gold ({} a letter, {} an item). Total {} gold.", postage, net::kMailPostage, net::kMailPostagePerItem, gold + postage);
        n->color = have < gold + postage ? 0xE07A5FFFu : 0u;
    }
    if (ui::Node* b = r->find("mail.go"))
    {
        b->enabled = g.mailSendRequest == 0 || !m_online;
        b->tooltip = have < gold + postage ? std::format("You need {} gold", gold + postage) : "";
    }
    if (ui::Node* list = r->find("mail.attached"))
    {
        std::string key;
        for (size_t i = 0; i < g.mailSlots.size(); ++i)
        {
            const auto d = describeSlot(g.inv.at(g.mailSlots[i]));
            key += std::format("{}:{}:{};", g.mailSlots[i], g.mailCounts[i], d.empty() ? "" : d.front());
        }
        if (uih::changed(*list, key))
        {
            if (g.mailSlots.empty()) list->add(uih::label("Nothing attached.", "small"));
            for (size_t i = 0; i < g.mailSlots.size(); ++i)
            {
                const int slot = g.mailSlots[i];
                SlotContent c = g.inv.at(slot);
                if (auto* st = std::get_if<ItemStack>(&c); st && g.mailCounts[i] > 0) st->count = g.mailCounts[i];
                auto row = uih::row(6);
                auto s = uih::node(ui::NodeType::Slot, "slot");
                s->size = {32, 32};
                fillSlot(*s, c);
                row->add(std::move(s));
                const auto d = describeSlot(c);
                auto name = uih::label(d.empty() ? "?" : d.front(), "small");
                name->size.x = 600;
                row->add(std::move(name));
                row->add(uih::button("x", [this, slot]
                {
                    const auto at = std::find(m_game.mailSlots.begin(), m_game.mailSlots.end(), slot) - m_game.mailSlots.begin();
                    if (static_cast<size_t>(at) >= m_game.mailSlots.size()) return;
                    m_game.mailSlots.erase(m_game.mailSlots.begin() + at);
                    if (static_cast<size_t>(at) < m_game.mailCounts.size()) m_game.mailCounts.erase(m_game.mailCounts.begin() + at);
                }, "tab"));
                list->add(std::move(row));
            }
        }
    }
    if (ui::Node* bag = r->find("mail.bag"))
    {
        std::string key;
        for (int s = 0; s < kInventorySlots; ++s)
        {
            const bool on = std::find(g.mailSlots.begin(), g.mailSlots.end(), s) != g.mailSlots.end();
            if (const auto* st = std::get_if<ItemStack>(&g.inv.at(s))) key += st->item + std::to_string(st->count) + (on ? "*" : "") + ";";
            else key += std::holds_alternative<GearInstance>(g.inv.at(s)) ? (on ? "G*;" : "G;") : "-;";
        }
        if (uih::changed(*bag, key))
        {
            std::unique_ptr<ui::Node> row;
            for (int s = 0; s < kInventorySlots; ++s)
            {
                if (s % 12 == 0)
                {
                    if (row) bag->add(std::move(row));
                    row = uih::row(3);
                }
                auto slot = uih::node(ui::NodeType::Slot, "slot");
                slot->size = {38, 38};
                fillSlot(*slot, g.inv.at(s));
                const bool on = std::find(g.mailSlots.begin(), g.mailSlots.end(), s) != g.mailSlots.end();
                slot->checked = on;
                slot->enabled = !std::holds_alternative<std::monostate>(g.inv.at(s)) && !on;
                auto attach = [this, s](u32 count)
                {
                    if (m_game.mailSlots.size() >= net::kMailItemsMax) return toast(std::format("At most {} items in a letter", net::kMailItemsMax), true);
                    m_game.mailSlots.push_back(s);
                    m_game.mailCounts.resize(m_game.mailSlots.size() - 1, 0);
                    m_game.mailCounts.push_back(count);
                };
                slot->onClick = [attach]
                { attach(0); };
                if (const auto* st = std::get_if<ItemStack>(&g.inv.at(s)); st && st->count > 1)
                    slot->onRightClick = [this, attach, n = st->count]
                    {
                        openMenu("Attach how many?", {{"1", [attach]
                        { attach(1); }},
                                                         {std::format("Half ({})", n / 2), [attach, n]
                        { attach(std::max<u32>(1, n / 2)); }},
                                                         {std::format("All ({})", n), [attach]
                        { attach(0); }}});
                    };
                row->add(std::move(slot));
            }
            if (row) bag->add(std::move(row));
        }
    }
}

} // namespace bq::client
