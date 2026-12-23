// Social screens in the game UI (Stage 6B): chat, party frame and invites, the selected player's
// panel, trades (with part stacks, v9), merchants and duels. The duel ring stays in the world
// layer (ImGui background); everything else is here.
#include "ClientApp.h"

#include "ui/UiHelpers.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>

namespace bq::client
{

namespace
{
const char* const kChannels[] = {"Say", "Party", "World", "Company", "Raid"};

ui::Color channelColor(net::ChatChannel c)
{
    switch (c)
    {
        case net::ChatChannel::Say: return 0xEBEBEBFF;
        case net::ChatChannel::Party: return 0x78BEFFFF;
        case net::ChatChannel::Whisper: return 0xF08CE6FF;
        case net::ChatChannel::World: return 0xFFC878FF;
        case net::ChatChannel::System: return 0xFFEB6EFF;
        case net::ChatChannel::Company: return 0x82DC8CFF;
        case net::ChatChannel::Raid: return 0xFF7F50FF;
    }
    return 0xFFFFFFFF;
}
constexpr double kChatIdleSeconds = 20.0; // the chat collapses this long after it was last used
constexpr float kChatSlideSeconds = 0.25f;
} // namespace

// Stage 9: what "Repair all" costs at a smith (equipment and bag).
u32 ClientApp::repairAllCost(double rate) const
{
    u32 total = 0;
    for (int ref = 0; ref < kInventorySlots; ++ref)
        if (const GearInstance* g = m_game.inv.gearAt(ref)) total += repairCost(m_content.items, *g, rate);
    for (int i = 0; i < kEquipSlots; ++i)
        if (const GearInstance* g = m_game.inv.gearAt(kEquipBase + i)) total += repairCost(m_content.items, *g, rate);
    return total;
}

void ClientApp::bindSocialUi()
{
    if (ui::Node* r = m_ui.screen("chat"))
    {
        if (ui::Node* in = r->find("chat.input"))
            in->onSubmit = [this, in](const std::string& text)
            {
                runChatLine(text);
                in->edit.setText("");
                m_ui.setFocus(nullptr);
            };
        if (ui::Node* ch = r->find("chat.channel")) ch->onClick = [this]
        { m_game.chatChannel = (m_game.chatChannel + 1) % (m_game.raid ? 5 : 4); }; // Stage 15: Raid while in one
        if (ui::Node* lines = r->find("chat.lines"))
        {
            lines->userText.clear();
            m_uiCache.chatLinesH = lines->size.y;
        }
        m_uiCache.chatOpen = 1.0f;
        m_game.chatActiveAt = m_frameTime;
        m_uiCache.chatLines = ~size_t(0);
    }
    if (ui::Node* r = m_ui.screen("party"))
    {
        if (ui::Node* b = r->find("party.leave")) b->onClick = [this]
        { sendAction(net::ActionKind::PartyLeave); };
        if (ui::Node* b = r->find("party.check")) b->onClick = [this]
        { sendAction(net::ActionKind::ReadyCheck); };
        if (ui::Node* m = r->find("party.members")) m->userText.clear();
        if (ui::Node* b = r->find("party.loot")) b->onClick = [this]
        { // Stage 15: the leader cycles Group -> Personal -> Free for all
            if (!m_game.party) return;
            const auto next = m_game.party->lootMode == net::LootMode::Group ? net::LootMode::Personal :
                m_game.party->lootMode == net::LootMode::Personal                ? net::LootMode::FreeForAll :
                                                                                  net::LootMode::Group;
            sendAction(net::ActionKind::PartyLootMode, {static_cast<i32>(next)});
        };
    }
    if (ui::Node* r = m_ui.screen("raid")) // Stage 15 (docs/SOCIAL.md#raids)
    {
        if (ui::Node* b = r->find("raid.check")) b->onClick = [this]
        { sendAction(net::ActionKind::ReadyCheck); };
        if (ui::Node* b = r->find("raid.leave")) b->onClick = [this]
        { sendAction(net::ActionKind::RaidLeave); };
        if (ui::Node* m = r->find("raid.parties")) m->userText.clear();
    }
    if (ui::Node* r = m_ui.screen("readycheck"))
    {
        if (ui::Node* b = r->find("rc.ready")) b->onClick = [this]
        { sendAction(net::ActionKind::ReadyAnswer, {1}); };
        if (ui::Node* b = r->find("rc.not")) b->onClick = [this]
        { sendAction(net::ActionKind::ReadyAnswer, {0}); };
    }
    if (ui::Node* r = m_ui.screen("party_invite"))
    {
        if (ui::Node* b = r->find("invite.accept")) b->onClick = [this]
        { sendAction(m_game.partyInviteRaid ? net::ActionKind::RaidRespond : net::ActionKind::PartyRespond, {1}); m_game.partyInvite.clear(); };
        if (ui::Node* b = r->find("invite.decline")) b->onClick = [this]
        { sendAction(m_game.partyInviteRaid ? net::ActionKind::RaidRespond : net::ActionKind::PartyRespond, {0}); m_game.partyInvite.clear(); };
    }
    if (ui::Node* r = m_ui.screen("player"))
    {
        auto target = [this]() -> std::string
        {
            const auto it = m_remotes.entities().find(m_game.currentTarget);
            return it == m_remotes.entities().end() ? std::string() : it->second.name;
        };
        if (ui::Node* b = r->find("pp.invite")) b->onClick = [this, target]
        { sendAction(net::ActionKind::PartyInvite, {}, {target()}); };
        if (ui::Node* b = r->find("pp.trade")) b->onClick = [this, target]
        { sendAction(net::ActionKind::TradeRequest, {}, {target()}); };
        if (ui::Node* b = r->find("pp.duel")) b->onClick = [this, target]
        { sendAction(net::ActionKind::DuelRequest, {}, {target()}); };
        if (ui::Node* b = r->find("pp.whisper")) b->onClick = [this, target]
        { openChat("/w " + target() + " "); };
    }
    if (ui::Node* r = m_ui.screen("trade"))
    {
        auto cancel = [this]
        { sendAction(net::ActionKind::TradeCancel); };
        if (ui::Node* b = r->find("trade.close")) b->onClick = cancel;
        if (ui::Node* b = r->find("trade.cancel")) b->onClick = cancel;
        if (ui::Node* b = r->find("trade.accept")) b->onClick = [this]
        { sendAction(net::ActionKind::TradeAccept); };
        if (ui::Node* b = r->find("trade.respond.yes")) b->onClick = [this]
        { sendAction(net::ActionKind::TradeRespond, {1}); };
        if (ui::Node* b = r->find("trade.respond.no")) b->onClick = [this]
        { sendAction(net::ActionKind::TradeRespond, {0}); };
        if (ui::Node* g = r->find("trade.gold"))
            g->onSubmit = [this, g](const std::string& text)
            {
                long long v = 0;
                std::from_chars(text.data(), text.data() + text.size(), v);
                const u64 have = m_game.character ? m_game.character->gold : 0;
                m_game.tradeGold = static_cast<int>(std::clamp<long long>(v, 0, static_cast<long long>(std::min<u64>(have, 0x7FFFFFFF))));
                g->edit.setText(std::to_string(m_game.tradeGold));
                m_ui.setFocus(nullptr);
                sendTradeOffer();
            };
        for (const char* id : {"trade.mine", "trade.theirs", "trade.bag"})
            if (ui::Node* n = r->find(id)) n->userText.clear();
    }
    if (ui::Node* r = m_ui.screen("vendor"))
    {
        if (ui::Node* b = r->find("vendor.close")) b->onClick = [this]
        { m_game.vendor.reset(); };
        const char* tabs[] = {"vtab.buy", "vtab.sell", "vtab.buyback"};
        for (int i = 0; i < 3; ++i)
            if (ui::Node* b = r->find(tabs[i])) b->onClick = [this, i]
            { m_game.vendorTab = i; };
        if (ui::Node* l = r->find("vendor.list")) l->userText.clear();
    }
    if (ui::Node* r = m_ui.screen("duel"))
    {
        if (ui::Node* b = r->find("duel.fight")) b->onClick = [this]
        { sendAction(net::ActionKind::DuelRespond, {1}); };
        if (ui::Node* b = r->find("duel.decline")) b->onClick = [this]
        { sendAction(net::ActionKind::DuelRespond, {0}); };
    }
}

void ClientApp::updateSocialUi(const FrameView&, double)
{
    auto& g = m_game;
    const ItemDatabase& db = m_content.items;

    // ---- chat ----
    if (ui::Node* r = m_ui.screen("chat"))
    {
        if (ui::Node* ch = r->find("chat.channel")) ch->text = kChannels[std::clamp(g.chatChannel, 0, 4)];
        // Idle chat collapses to its input row: no new line, no typing and no cursor over it for
        // kChatIdleSeconds. Any of those opens it again.
        bool busy = m_ui.focus() && m_ui.focus()->id == "chat.input";
        for (const ui::Node* n = m_ui.hovered(); n && !busy; n = n->parent) busy = n == r;
        if (busy) g.chatActiveAt = m_frameTime;
        const bool open = m_frameTime - g.chatActiveAt < kChatIdleSeconds;
        const float dt = static_cast<float>(std::clamp(m_frameTime - m_uiCache.chatTickAt, 0.0, 0.1));
        m_uiCache.chatTickAt = m_frameTime;
        const float step = dt / kChatSlideSeconds;
        m_uiCache.chatOpen = std::clamp(m_uiCache.chatOpen + (open ? step : -step), 0.0f, 1.0f);
        if (ui::Node* lines = r->find("chat.lines"); lines && m_uiCache.chatLinesH > 0.0f)
        {
            const float t = m_uiCache.chatOpen;
            lines->size.y = std::round(m_uiCache.chatLinesH * t * t * (3.0f - 2.0f * t));
            lines->visible = lines->size.y >= 1.0f;
            if (lines->visible && !open) lines->scrollY = 1e9f; // shrinking keeps the newest lines in view
        }
        if (ui::Node* lines = r->find("chat.lines"); lines && m_uiCache.chatLines != g.chat.size() + (g.chat.empty() ? 0 : g.chat.back().text.size() * 1000003))
        {
            m_uiCache.chatLines = g.chat.size() + (g.chat.empty() ? 0 : g.chat.back().text.size() * 1000003);
            lines->clearChildren();
            for (const auto& l : g.chat)
            {
                std::string text;
                const std::string who = (l.gm ? "[GM] " : "") + (l.tag.empty() ? "" : "<" + l.tag + "> ") + l.from; // Stage 12: company tags
                switch (l.ch)
                {
                    case net::ChatChannel::Say: text = who + ": " + l.text; break;
                    case net::ChatChannel::Party: text = "[Party] " + who + ": " + l.text; break;
                    case net::ChatChannel::World: text = "[World] " + who + ": " + l.text; break;
                    case net::ChatChannel::Whisper: text = (l.from == m_playerName ? "To " + l.to : who + " whispers") + ": " + l.text; break;
                    case net::ChatChannel::System: text = l.text; break;
                    case net::ChatChannel::Company: text = "[Company] " + (l.from.empty() ? l.text : who + ": " + l.text); break;
                    case net::ChatChannel::Raid: text = "[Raid] " + who + ": " + l.text; break;
                }
                auto line = uih::wrapped(text, 402, "small");
                if (const int size = m_settings.index(Opt::ChatText)) line->fontOverride = size == 1 ? "body" : "large";
                line->color = channelColor(l.ch);
                if (l.ch != net::ChatChannel::System && l.from != m_playerName && !l.from.empty())
                    line->onRightClick = [this, from = l.from]
                    {
                        openMenu(from, {{"Whisper", [this, from]
                        { openChat("/w " + from + " "); }},
                                           {"Invite to party", [this, from]
                        { sendAction(net::ActionKind::PartyInvite, {}, {from}); }},
                                           {"Trade", [this, from]
                        { sendAction(net::ActionKind::TradeRequest, {}, {from}); }}});
                    };
                lines->add(std::move(line));
            }
            lines->scrollY = 1e9f; // to the newest (clamped by layout)
        }
    }

    // ---- party ----
    m_ui.show("party", g.party.has_value());
    if (g.party)
        if (ui::Node* r = m_ui.screen("party"); r && r->find("party.members"))
        {
            ui::Node& list = *r->find("party.members");
            bool iLead = false;
            for (const auto& m : g.party->members) iLead |= m.leader && m.name == m_playerName;
            std::string key = iLead ? "L" : "M";
            for (const auto& m : g.party->members) key += m.name + (m.online ? "1" : "0") + (m.leader ? "L" : "") + (m.looter ? "T" : "") + (m.inDungeon ? "D" : "") + std::to_string(m.level) + ";";
            // Stage 15: ready check answers beside the names.
            auto readyOf = [&](const std::string& name) -> int
            {
                if (!g.readyCheck) return -1;
                for (const auto& a : g.readyCheck->answers)
                    if (a.name == name) return static_cast<int>(a.answer);
                return -1;
            };
            for (const auto& m : g.party->members) key += std::to_string(readyOf(m.name));
            if (ui::Node* lb = r->find("party.loot"))
            {
                lb->text = net::nameOf(g.party->lootMode);
                lb->enabled = iLead;
            }
            if (uih::changed(list, key))
                for (const auto& m : g.party->members)
                {
                    auto box = uih::column(2);
                    auto head = uih::row(5);
                    if (m.leader)
                    {
                        auto crown = uih::node(ui::NodeType::Icon);
                        crown->icon = "crown";
                        crown->color = 0xD4AF37FF;
                        crown->fontOverride = "icons";
                        crown->size = {18, 18};
                        head->add(std::move(crown));
                    }
                    const ClassDef* cls = m.cls ? m_content.combat.classByHash(m.cls) : nullptr;
                    auto name = uih::label(std::format("{}  {}{}", m.name, m.level, cls ? " " + cls->name : std::string()), "bold", m.online ? 0xEDE3CFFF : 0x808080FF);
                    if (iLead && m.name != m_playerName)
                        name->onRightClick = [this, n = m.name, online = m.online]
                        {
                            openMenu(n, {{"Make leader", online ? std::function<void()>([this, n]
                            { sendAction(net::ActionKind::PartyPromote, {}, {n}); }) :
                                                                  nullptr},
                                            {"Make looter", online ? std::function<void()>([this, n]
                            { sendAction(net::ActionKind::PartyLootMode, {static_cast<i32>(net::LootMode::Group)}, {n}); }) :
                                                                  nullptr},
                                            {"Remove from party", [this, n]
                            { sendAction(net::ActionKind::PartyKick, {}, {n}); }}});
                        };
                    else if (iLead && m.looter == false && g.party->lootMode == net::LootMode::Group)
                        name->onRightClick = [this, n = m.name]
                        {
                            openMenu(n, {{"Loot for the group yourself", [this, n]
                            { sendAction(net::ActionKind::PartyLootMode, {static_cast<i32>(net::LootMode::Group)}, {n}); }}});
                        };
                    head->add(std::move(name));
                    if (m.looter) head->add(uih::label("(looter)", "small", 0xE6C775FF));
                    if (const int rd = readyOf(m.name); rd >= 0)
                        head->add(uih::label(rd == 1 ? "ready" : rd == 2 ? "not ready" : "...", "small", rd == 1 ? 0x6CC36CFF : rd == 2 ? 0xE05A4FFF : 0xA0A0A0FF));
                    if (m.inDungeon) head->add(uih::label("(dungeon)", "small"));
                    if (!m.online) head->add(uih::label("(offline)", "small"));
                    box->add(std::move(head));
                    if (m.online)
                    {
                        auto hp = uih::bar(static_cast<float>(m.health) / 255.0f, 0xB8312FFF, "", {220, 9});
                        hp->id = "party.hp." + m.name;
                        box->add(std::move(hp));
                    }
                    if (m.inDungeon && !g.inDungeon && m.name != m_playerName)
                        box->add(uih::button("Join in dungeon", [this, n = m.name]
                        { sendAction(net::ActionKind::JoinInstance, {}, {n}); }, "tab"));
                    list.add(std::move(box));
                }
            // Health changes without a rebuild.
            for (const auto& m : g.party->members)
                if (ui::Node* hp = list.find("party.hp." + m.name)) hp->value = static_cast<float>(m.health) / 255.0f;
        }

    // ---- raid (Stage 15; docs/SOCIAL.md#raids) ----
    m_ui.show("raid", g.raid.has_value());
    if (g.raid)
        if (ui::Node* r = m_ui.screen("raid"); r && r->find("raid.parties"))
        {
            ui::Node& cols = *r->find("raid.parties");
            const bool iLead = g.raid->leader == m_playerName;
            size_t count = 0;
            for (const auto& ps : g.raid->parties) count += ps.members.size();
            if (ui::Node* t = r->find("raid.title")) t->text = std::format("Raid  ({}/{})", count, net::kMaxRaidSize);
            std::string key = g.raid->leader + (iLead ? "L" : "M");
            for (const auto& ps : g.raid->parties)
            {
                key += std::format("|{}:", ps.partyId);
                for (const auto& m : ps.members) key += m.name + (m.online ? "1" : "0") + (m.leader ? "L" : "") + (m.assistant ? "A" : "") + std::to_string(m.level) + ";";
            }
            if (uih::changed(cols, key))
            {
                int n = 1;
                for (const auto& ps : g.raid->parties)
                {
                    auto col = uih::column(3);
                    col->add(uih::label(std::format("Party {}", n++), "small", 0xFF9F70FF));
                    for (const auto& m : ps.members)
                    {
                        auto head = uih::row(4);
                        const bool raidLead = m.name == g.raid->leader;
                        auto name = uih::label(std::format("{}{} {}", raidLead ? "* " : "", m.name, m.level), "small", m.online ? 0xEDE3CFFF : 0x808080FF);
                        if (iLead && m.name != m_playerName && m.online)
                            name->onRightClick = [this, nm = m.name, assist = m.assistant]
                            {
                                openMenu(nm, {{"Make raid leader", [this, nm]
                                { sendAction(net::ActionKind::RaidPromote, {}, {nm}); }},
                                                 {assist ? "Remove assistant" : "Make assistant", [this, nm, assist]
                                { sendAction(net::ActionKind::RaidAssist, {assist ? 0 : 1}, {nm}); }}});
                            };
                        head->add(std::move(name));
                        if (m.assistant) head->add(uih::label("(assist)", "small", 0xC8A0FFFF));
                        col->add(std::move(head));
                        if (m.online)
                        {
                            auto hp = uih::bar(static_cast<float>(m.health) / 255.0f, 0xB8312FFF, "", {110, 6});
                            hp->id = "raid.hp." + m.name;
                            col->add(std::move(hp));
                        }
                    }
                    cols.add(std::move(col));
                }
            }
            for (const auto& ps : g.raid->parties)
                for (const auto& m : ps.members)
                    if (ui::Node* hp = cols.find("raid.hp." + m.name)) hp->value = static_cast<float>(m.health) / 255.0f;
        }

    // ---- ready check: asked until you answer; the answers stay 6 s after it ends ----
    if (g.readyCheck && g.readyCheck->done && m_frameTime - g.readyCheckAt > 6.0) g.readyCheck.reset();
    bool asked = false;
    if (g.readyCheck && !g.readyCheck->done)
        for (const auto& a : g.readyCheck->answers) asked |= a.name == m_playerName && a.answer == net::ReadyAnswer::Waiting;
    m_ui.show("readycheck", asked);
    if (asked)
        if (ui::Node* r = m_ui.screen("readycheck"))
        {
            if (ui::Node* t = r->find("rc.text")) t->text = g.readyCheck->from + " asks: are you ready?";
            if (ui::Node* t = r->find("rc.time"))
                t->text = std::format("{} s", static_cast<int>(std::ceil(std::max(0.0, g.readyCheck->timeLeft - (m_frameTime - g.readyCheckAt)))));
        }

    // ---- party invite ----
    if (!g.partyInvite.empty() && m_frameTime - g.partyInviteAt > 60.0) g.partyInvite.clear();
    m_ui.show("party_invite", !g.partyInvite.empty());
    if (ui::Node* r = m_ui.screen("party_invite"))
        if (ui::Node* t = r->find("invite.text")) t->text = g.partyInvite + (g.partyInviteRaid ? " invites your party to their raid." : " invites you to a party.");

    // ---- the selected player ----
    const auto sel = m_remotes.entities().find(g.currentTarget);
    const bool playerSelected = sel != m_remotes.entities().end() && sel->second.kind == net::EntityKind::Player;
    m_ui.show("player", playerSelected);
    if (playerSelected)
        if (ui::Node* r = m_ui.screen("player"))
            if (ui::Node* n = r->find("pp.name")) n->text = sel->second.name;

    // ---- trade ----
    m_ui.show("trade", g.trade.has_value());
    if (g.trade)
        if (ui::Node* r = m_ui.screen("trade"))
        {
            const auto& t = *g.trade;
            const bool open = t.phase == net::TradePhase::Open;
            if (ui::Node* n = r->find("trade.title")) n->text = "Trade with " + t.partner;
            if (ui::Node* n = r->find("trade.prompt"))
            {
                n->visible = !open;
                if (ui::Node* p = n->find("trade.prompt.text"))
                    p->text = t.phase == net::TradePhase::Incoming ? t.partner + " wants to trade with you." : "Waiting for " + t.partner + " to answer...";
                for (const char* id : {"trade.respond.yes", "trade.respond.no"})
                    if (ui::Node* b = n->find(id)) b->visible = t.phase == net::TradePhase::Incoming;
            }
            if (ui::Node* n = r->find("trade.open")) n->visible = open;
            if (open)
            {
                const u64 have = g.character ? g.character->gold : 0;
                if (ui::Node* n = r->find("trade.have")) n->text = std::format("of {} g", have);
                if (ui::Node* n = r->find("trade.gold"); n && m_ui.focus() != n) n->edit.setText(std::to_string(t.mine.gold));
                if (ui::Node* n = r->find("trade.theirs.gold")) n->text = std::to_string(t.theirs.gold);
                if (ui::Node* n = r->find("trade.theirs.title")) n->text = t.partner + " offers";
                if (ui::Node* n = r->find("trade.mine.state"))
                {
                    n->text = t.mine.accepted ? "You accepted" : "Not accepted yet";
                    n->color = t.mine.accepted ? 0x6CC36CFF : 0;
                }
                if (ui::Node* n = r->find("trade.theirs.state"))
                {
                    n->text = t.theirs.accepted ? "They accepted" : "Not accepted yet";
                    n->color = t.theirs.accepted ? 0x6CC36CFF : 0;
                }
                if (ui::Node* b = r->find("trade.accept")) b->text = t.mine.accepted ? "Accepted" : "Accept trade";
                auto itemRow = [&](const SlotContent& c, std::function<void()> remove, std::function<void(int)> step)
                {
                    auto row = uih::row(6);
                    auto s = uih::node(ui::NodeType::Slot, "slot");
                    s->size = {36, 36};
                    fillSlot(*s, c);
                    row->add(std::move(s));
                    const auto d = describeSlot(c);
                    auto name = uih::label(d.empty() ? "?" : d.front(), "small");
                    name->size.x = remove ? 150.0f : 230.0f;
                    row->add(std::move(name));
                    if (step)
                    {
                        row->add(uih::button("-", [step]
                        { step(-1); }, "tab"));
                        row->add(uih::button("+", [step]
                        { step(1); }, "tab"));
                    }
                    if (remove) row->add(uih::button("x", std::move(remove), "tab"));
                    return row;
                };
                if (ui::Node* mine = r->find("trade.mine"))
                {
                    std::string key;
                    for (size_t i = 0; i < t.mine.slots.size(); ++i) key += std::format("{}:{};", t.mine.slots[i], i < t.mine.counts.size() ? t.mine.counts[i] : 0);
                    if (uih::changed(*mine, key))
                        for (size_t i = 0; i < t.mine.items.size() && i < t.mine.slots.size(); ++i)
                        {
                            const int slot = t.mine.slots[i];
                            auto remove = [this, slot]
                            {
                                const auto at = std::find(m_game.tradeSlots.begin(), m_game.tradeSlots.end(), slot) - m_game.tradeSlots.begin();
                                if (static_cast<size_t>(at) >= m_game.tradeSlots.size()) return;
                                m_game.tradeSlots.erase(m_game.tradeSlots.begin() + at);
                                if (static_cast<size_t>(at) < m_game.tradeCounts.size()) m_game.tradeCounts.erase(m_game.tradeCounts.begin() + at);
                                sendTradeOffer();
                            };
                            std::function<void(int)> step;
                            if (const auto* st = std::get_if<ItemStack>(&m_game.inv.at(slot)); st && st->count > 1)
                                step = [this, slot, full = st->count](int d)
                                {
                                    const auto at = std::find(m_game.tradeSlots.begin(), m_game.tradeSlots.end(), slot) - m_game.tradeSlots.begin();
                                    if (static_cast<size_t>(at) >= m_game.tradeSlots.size()) return;
                                    m_game.tradeCounts.resize(m_game.tradeSlots.size(), 0);
                                    u32& c = m_game.tradeCounts[static_cast<size_t>(at)];
                                    const int cur = c == 0 ? static_cast<int>(full) : static_cast<int>(c);
                                    const int next = std::clamp(cur + d * ((SDL_GetModState() & SDL_KMOD_SHIFT) ? 10 : 1), 1, static_cast<int>(full));
                                    c = next >= static_cast<int>(full) ? 0u : static_cast<u32>(next);
                                    sendTradeOffer();
                                };
                            mine->add(itemRow(t.mine.items[i], remove, step));
                        }
                }
                if (ui::Node* theirs = r->find("trade.theirs"))
                {
                    std::string key;
                    for (const auto& c : t.theirs.items) key += describeSlot(c).empty() ? "?" : describeSlot(c).front() + ";";
                    if (uih::changed(*theirs, key))
                        for (const auto& c : t.theirs.items) theirs->add(itemRow(c, nullptr, nullptr));
                }
                if (ui::Node* bag = r->find("trade.bag"))
                {
                    std::string key;
                    for (int s = 0; s < kInventorySlots; ++s)
                    {
                        const bool offered = std::find(g.tradeSlots.begin(), g.tradeSlots.end(), s) != g.tradeSlots.end();
                        if (const auto* st = std::get_if<ItemStack>(&g.inv.at(s))) key += st->item + std::to_string(st->count) + (offered ? "*" : "") + ";";
                        else key += std::holds_alternative<GearInstance>(g.inv.at(s)) ? (offered ? "G*;" : "G;") : "-;";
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
                            const bool offered = std::find(g.tradeSlots.begin(), g.tradeSlots.end(), s) != g.tradeSlots.end();
                            slot->checked = offered;
                            slot->enabled = !std::holds_alternative<std::monostate>(g.inv.at(s)) && !offered;
                            auto offer = [this, s](u32 count)
                            {
                                if (m_game.tradeSlots.size() >= net::kMaxTradeSlots) return toast("At most 8 items in a trade", true);
                                m_game.tradeSlots.push_back(s);
                                m_game.tradeCounts.resize(m_game.tradeSlots.size() - 1, 0);
                                m_game.tradeCounts.push_back(count);
                                sendTradeOffer();
                            };
                            slot->onClick = [offer]
                            { offer(0); };
                            if (const auto* st = std::get_if<ItemStack>(&g.inv.at(s)); st && st->count > 1)
                                slot->onRightClick = [this, offer, n = st->count]
                                {
                                    openMenu("Offer how many?", {{"1", [offer]
                                    { offer(1); }},
                                                                    {std::format("Half ({})", n / 2), [offer, n]
                                    { offer(std::max<u32>(1, n / 2)); }},
                                                                    {std::format("All ({})", n), [offer]
                                    { offer(0); }}});
                                };
                            row->add(std::move(slot));
                        }
                        if (row) bag->add(std::move(row));
                    }
                }
            }
        }

    // ---- merchant ----
    m_ui.show("vendor", g.vendor.has_value());
    if (g.vendor)
        if (ui::Node* r = m_ui.screen("vendor"))
        {
            const auto& v = *g.vendor;
            const u64 have = g.character ? g.character->gold : 0;
            const i32 vid = static_cast<i32>(v.vendor);
            if (ui::Node* n = r->find("vendor.name")) n->text = v.name;
            if (ui::Node* n = r->find("vendor.gold")) n->text = std::format("{} g", have);
            if (ui::Node* n = r->find("vendor.repair"))
            { // Stage 9: smiths repair everything worn and in the bag
                const u32 cost = repairAllCost(v.repairRate);
                n->visible = v.repairRate > 0.0f;
                n->text = cost ? std::format("Repair all ({} g)", cost) : std::string("Repair all");
                n->enabled = cost > 0 && have >= cost;
                n->tooltip = cost == 0 ? "Nothing needs repairing" : have >= cost ? "Repairs what you wear and carry" :
                                                                                    std::format("You need {} gold", cost);
                n->onClick = [this, vid]
                { sendAction(net::ActionKind::VendorRepair, {vid, -1}); };
            }
            const char* tabs[] = {"vtab.buy", "vtab.sell", "vtab.buyback"};
            for (int i = 0; i < 3; ++i)
                if (ui::Node* b = r->find(tabs[i])) b->style = g.vendorTab == i ? "tab_active" : "tab";
            std::string cats;
            for (const auto& c : v.buys) cats += (cats.empty() ? "" : ", ") + c;
            if (ui::Node* n = r->find("vendor.hint"))
            {
                std::string text = g.vendorTab == 0 ? (v.discount ? std::format("Click Buy (shift: five at once). Your standing: {}% off.", v.discount) : std::string("Click Buy (shift: five at once).")) :
                    g.vendorTab == 1                ? "Buys: " + (cats.empty() ? std::string("nothing") : cats) :
                                                      "Your last sales, at what you were paid.";
                if (v.bulkPer && g.vendorTab == 0) // Stage 13: the wholesaler
                    text += std::format(" Bulk: {:.0f}% off per {} past the first, up to {:.0f}%.", v.bulkStep * 100.0f, v.bulkPer, v.bulkMost * 100.0f);
                else if (v.bulkRate > 0.0f && g.vendorTab == 1)
                    text += std::format(" Pays more for bigger stacks: {:.0f}% of value for a full one.", v.bulkRate * 100.0f);
                if (v.payBonus && g.vendorTab == 1) // Stage 13 milestone 4: the Artificer
                    text += std::format(" Your standing: {}% of value more.", v.payBonus);
                n->text = std::move(text);
            }
            if (ui::Node* list = r->find("vendor.list"))
            {
                std::string key = std::format("{}:{}:{}:", g.vendorTab, have, v.vendor);
                for (const auto& it : v.items) key += std::to_string(it.stock) + "/" + std::to_string(it.price) + it.locked + ",";
                for (const auto& b : v.buyback) key += std::to_string(b.price) + ",";
                for (int s = 0; s < kInventorySlots; ++s)
                    if (const auto* st = std::get_if<ItemStack>(&g.inv.at(s))) key += st->item + std::to_string(st->count) + ";";
                    else key += std::holds_alternative<GearInstance>(g.inv.at(s)) ? "G;" : "-;";
                if (uih::changed(*list, key))
                {
                    auto line = [&](const SlotContent& c, const std::string& price, const std::string& extra, std::unique_ptr<ui::Node> button,
                                    const std::string& hint = {})
                    {
                        auto row = uih::row(8);
                        auto s = uih::node(ui::NodeType::Slot, "slot");
                        s->size = {36, 36};
                        fillSlot(*s, c);
                        row->add(std::move(s));
                        const auto d = describeSlot(c);
                        auto name = uih::label(d.empty() ? "?" : d.front(), "small");
                        name->size.x = 230;
                        if (hint.empty()) row->add(std::move(name));
                        else
                        { // Stage 13: where it would fetch more, under the name
                            auto col = uih::column(0);
                            col->add(std::move(name));
                            auto h = uih::label(hint, "small", 0x9CCB86FF);
                            h->size.x = 230;
                            col->add(std::move(h));
                            row->add(std::move(col));
                        }
                        auto p = uih::label(price, "bold", 0xF2D27AFF);
                        p->size.x = 70;
                        p->textAlign = ui::Align::End;
                        row->add(std::move(p));
                        row->add(std::move(button));
                        if (!extra.empty())
                        {
                            const bool lock = extra.starts_with("Requires "); // Stage 11: a tier lock, in red, without "with <faction>"
                            auto l = uih::label(lock ? extra.substr(0, extra.find(" with ")) : extra, "small", lock ? 0xE06A5AFF : 0);
                            if (lock) l->tooltip = extra;
                            row->add(std::move(l));
                        }
                        list->add(std::move(row));
                    };
                    if (g.vendorTab == 0)
                        for (size_t i = 0; i < v.items.size(); ++i)
                        {
                            const auto& it = v.items[i];
                            // The price as shown goes too: the pawn shop's resale shelf (Stage 13) can change under you.
                            auto b = uih::button("Buy", [this, vid, i, price = it.price]
                            { sendAction(net::ActionKind::VendorBuy, {vid, static_cast<i32>(i), (SDL_GetModState() & SDL_KMOD_SHIFT) ? 5 : 1, static_cast<i32>(price)}); }, "tab");
                            b->enabled = have >= it.price && it.stock != 0 && it.locked.empty();
                            if (!it.locked.empty()) b->tooltip = it.locked; // Stage 11: a standing tier first
                            std::string extra = it.stock >= 0 ? std::format("{} left", it.stock) : "";
                            if (const auto* st = std::get_if<ItemStack>(&it.item); st && v.bulkPer)
                                if (const double off = bulkDiscount(st->count, v.bulkPer, v.bulkStep, v.bulkMost); off > 0.0) // Stage 13: priced with it
                                    extra = std::format("{:.0f}% off", off * 100.0) + (extra.empty() ? "" : ", " + extra);
                            if (!it.locked.empty()) extra = it.locked;
                            line(it.item, std::format("{} g", it.price), extra, std::move(b));
                        }
                    else if (g.vendorTab == 1)
                    {
                        int shown = 0;
                        for (int s = 0; s < kInventorySlots; ++s)
                        {
                            const SlotContent& c = g.inv.at(s);
                            if (std::holds_alternative<std::monostate>(c)) continue;
                            auto rate = merchantRate(db, c, v.buys, v.sellRate, v.prefers, v.preferRate);
                            if (!rate) continue;
                            const u32 n = std::holds_alternative<ItemStack>(c) ? std::get<ItemStack>(c).count : 1;
                            if (v.bulkRate > 0.0f && std::holds_alternative<ItemStack>(c)) // Stage 13: the whole stack at a wholesaler's bulk rate
                                rate = bulkSellRate(*rate, v.bulkRate, n, db.maxStack(std::get<ItemStack>(c).item));
                            if (v.payBonus) rate = std::min(1.0, *rate + v.payBonus / 100.0); // the Artificer: more for standing
                            const u32 each = sellPriceEach(db, c, *rate);
                            auto b = uih::button("Sell", [this, vid, s]
                            { sendAction(net::ActionKind::VendorSell, {vid, s, (SDL_GetModState() & SDL_KMOD_SHIFT) ? 1 : 0}); }, "tab");
                            b->tooltip = "Sells the whole stack (shift: just one)";
                            // Stage 13: where it would fetch more (docs/SOCIAL.md#merchants).
                            std::string more;
                            double bestRate = 0.0;
                            if (const VendorDef* best = bestMerchantFor(db, c, &bestRate); best && best->name != v.name && sellPriceEach(db, c, bestRate) > each)
                                more = std::format("{} pays {} g", best->name, sellPriceEach(db, c, bestRate) * n);
                            line(c, std::format("{} g", each * n), n > 1 ? std::format("{} each", each) : "", std::move(b), more);
                            ++shown;
                        }
                        if (!shown) list->add(uih::label("Nothing in your bag that this merchant buys.", "small"));
                    }
                    else
                    {
                        if (v.buyback.empty()) list->add(uih::label("Nothing sold yet.", "small"));
                        for (size_t i = 0; i < v.buyback.size(); ++i)
                        {
                            auto b = uih::button("Buy back", [this, vid, i]
                            { sendAction(net::ActionKind::VendorBuyback, {vid, static_cast<i32>(i)}); }, "tab");
                            b->enabled = have >= v.buyback[i].price;
                            line(v.buyback[i].item, std::format("{} g", v.buyback[i].price), "", std::move(b));
                        }
                    }
                }
            }
        }

    // ---- duel ----
    if (ui::Node* r = m_ui.screen("duel"))
    {
        m_ui.show("duel", true);
        const auto& d = g.duel;
        const float left = std::max(0.0f, d.timeLeft - static_cast<float>(m_frameTime - g.duelAt));
        if (ui::Node* ask = r->find("duel.ask"))
        {
            ask->visible = d.phase == net::DuelPhase::Incoming;
            if (ui::Node* t = ask->find("duel.ask.text")) t->text = d.opponent + " challenges you to a duel.";
        }
        if (ui::Node* banner = r->find("duel.banner"))
        {
            banner->visible = d.phase == net::DuelPhase::Countdown || d.phase == net::DuelPhase::Active || d.phase == net::DuelPhase::Outgoing;
            if (ui::Node* t = banner->find("duel.text"))
                t->text = d.phase == net::DuelPhase::Countdown ? std::format("Duel vs {} in {:.0f}", d.opponent, std::ceil(left)) : d.phase == net::DuelPhase::Active ? std::format("Duel vs {}   {:.0f}:{:02.0f}   (/forfeit)", d.opponent, std::floor(left / 60.0f), std::fmod(std::floor(left), 60.0f)) :
                                                                                                                                                                        "Waiting for " + d.opponent + " to accept the duel";
        }
    }
}

} // namespace bq::client
