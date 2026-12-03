// Stage 6A social and economy on the client (docs/SOCIAL.md): chat and its slash commands, the party
// frame and invites, the trade window, merchants, duels, and the actions for a selected player.
// Presentation only: the server checks and runs everything. ImGui until the Stage 6B game UI.
#include "ClientApp.h"

#include "bq/core/Log.h"

#include <imgui.h>

#include <glm/geometric.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <sstream>

namespace bq::client
{

namespace
{

constexpr size_t kChatHistory = 200;
constexpr float kNpcReach = 5.0f;

ImU32 channelColor(net::ChatChannel c)
{
    switch (c)
    {
        case net::ChatChannel::Say: return IM_COL32(235, 235, 235, 255);
        case net::ChatChannel::Party: return IM_COL32(120, 190, 255, 255);
        case net::ChatChannel::Whisper: return IM_COL32(240, 140, 230, 255);
        case net::ChatChannel::World: return IM_COL32(255, 200, 120, 255);
        case net::ChatChannel::System: return IM_COL32(255, 235, 110, 255);
    }
    return IM_COL32_WHITE;
}

std::optional<ImVec2> project(const FrameView& view, const glm::vec3& p, ImVec2 ds)
{
    const glm::vec4 clip = view.viewProj * glm::vec4(p, 1.0f);
    if (clip.w <= 0.1f) return std::nullopt;
    return ImVec2{(clip.x / clip.w * 0.5f + 0.5f) * ds.x, (1.0f - (clip.y / clip.w * 0.5f + 0.5f)) * ds.y};
}

// "word rest of line" splitting for slash commands.
std::pair<std::string, std::string> splitFirst(const std::string& s)
{
    const size_t a = s.find_first_not_of(' ');
    if (a == std::string::npos) return {};
    const size_t b = s.find(' ', a);
    if (b == std::string::npos) return {s.substr(a), {}};
    const size_t c = s.find_first_not_of(' ', b);
    return {s.substr(a, b - a), c == std::string::npos ? std::string() : s.substr(c)};
}

std::string goldText(u64 g) { return std::to_string(g) + " g"; }

} // namespace

// ---- messages ---------------------------------------------------------------------------------

void ClientApp::addChatLine(net::ChatChannel ch, std::string from, std::string to, std::string text)
{
    m_game.chat.push_back({ch, std::move(from), std::move(to), std::move(text)});
    while (m_game.chat.size() > kChatHistory) m_game.chat.pop_front();
    m_game.chatScroll = true;
}

bool ClientApp::handleSocialMessage(net::MessageType type, const net::Packet& p)
{
    auto& g = m_game;
    switch (type)
    {
        case net::MessageType::ChatMessage:
            if (auto m = net::decodeChatMessage(p))
            {
                const std::string me = m_playerName;
                if (m->channel == net::ChatChannel::Whisper && m->from != me) g.replyTo = m->from;
                // Say: a speech bubble over the speaker too (if we can see them).
                if (m->channel == net::ChatChannel::Say && m->fromEntity && m_remotes.entities().contains(m->fromEntity))
                {
                    g.yells.push_back({m->fromEntity, m->text, m_frameTime + 6.0});
                    while (g.yells.size() > 6) g.yells.pop_front();
                }
                addChatLine(m->channel, m->from, m->to, m->text);
            }
            return true;
        case net::MessageType::PartyState:
            if (auto m = net::decodePartyState(p))
            {
                if (m->members.empty()) g.party.reset();
                else g.party = std::move(*m);
            }
            return true;
        case net::MessageType::PartyInvite:
            if (auto m = net::decodePartyInvite(p))
            {
                g.partyInvite = m->from;
                g.partyInviteAt = m_frameTime;
                addChatLine(net::ChatChannel::System, {}, {}, m->from + " invites you to a party.");
            }
            return true;
        case net::MessageType::TradeState:
            if (auto m = net::decodeTradeState(p))
            {
                if (m->phase == net::TradePhase::Closed)
                {
                    if (g.trade && !m->message.empty()) toast(m->message, m->message != "Trade complete");
                    g.trade.reset();
                    g.tradeSlots.clear();
                    g.tradeCounts.clear();
                    g.tradeGold = 0;
                }
                else
                {
                    g.tradeSlots = m->mine.slots;
                    g.tradeCounts = m->mine.counts;
                    g.tradeGold = static_cast<int>(std::min<u64>(m->mine.gold, 0x7FFFFFFF));
                    g.trade = std::move(*m);
                    setMouseLook(false);
                }
            }
            return true;
        case net::MessageType::VendorStock:
            if (auto m = net::decodeVendorStock(p))
            {
                if (m->vendor == 0) g.vendor.reset();
                else
                {
                    g.vendor = std::move(*m);
                    setMouseLook(false);
                }
            }
            return true;
        case net::MessageType::DuelState:
            if (auto m = net::decodeDuelState(p))
            {
                g.duel = *m;
                g.duelAt = m_frameTime;
            }
            return true;
        default: return false;
    }
}

// ---- chat -------------------------------------------------------------------------------------

void ClientApp::openChat(const std::string& prefill)
{
    if (m_uiReady && !m_legacyUi)
        if (ui::Node* chat = m_ui.screen("chat"))
            if (ui::Node* in = chat->find("chat.input"))
            {
                in->edit.setText(prefill);
                m_ui.setFocus(in);
                setMouseLook(false);
                return;
            }
    m_game.chatOpen = true;
    m_game.chatFocusNext = true;
    std::snprintf(m_game.chatInput.data(), m_game.chatInput.size(), "%s", prefill.c_str());
    setMouseLook(false);
}

void ClientApp::runChatLine(const std::string& raw)
{
    const std::string line = raw.substr(0, raw.find_last_not_of(' ') + 1);
    if (line.empty()) return;
    auto say = [&](net::ChatChannel ch, const std::string& text, const std::string& target = {})
    {
        if (!text.empty()) m_net.send(net::Channel::Control, net::encode(net::ChatSend{ch, target, text}), true);
    };
    if (line[0] != '/')
    {
        static constexpr net::ChatChannel kDefault[] = {net::ChatChannel::Say, net::ChatChannel::Party, net::ChatChannel::World};
        say(kDefault[std::clamp(m_game.chatChannel, 0, 2)], line);
        return;
    }
    auto [cmd, rest] = splitFirst(line.substr(1));
    std::transform(cmd.begin(), cmd.end(), cmd.begin(), [](unsigned char c)
    {
        return static_cast<char>(std::tolower(c));
    });
    const auto [arg, tail] = splitFirst(rest);
    if (cmd == "s" || cmd == "say") say(net::ChatChannel::Say, rest);
    else if (cmd == "p" || cmd == "party") say(net::ChatChannel::Party, rest);
    else if (cmd == "y" || cmd == "world") say(net::ChatChannel::World, rest);
    else if (cmd == "w" || cmd == "whisper" || cmd == "tell") say(net::ChatChannel::Whisper, tail, arg);
    else if (cmd == "r" || cmd == "reply")
    {
        if (m_game.replyTo.empty()) addChatLine(net::ChatChannel::System, {}, {}, "Nobody has whispered to you yet.");
        else say(net::ChatChannel::Whisper, rest, m_game.replyTo);
    }
    else if (cmd == "invite") sendAction(net::ActionKind::PartyInvite, {}, {arg});
    else if (cmd == "leave") sendAction(net::ActionKind::PartyLeave);
    else if (cmd == "kick") sendAction(net::ActionKind::PartyKick, {}, {arg});
    else if (cmd == "promote") sendAction(net::ActionKind::PartyPromote, {}, {arg});
    else if (cmd == "accept" && !m_game.partyInvite.empty())
    {
        sendAction(net::ActionKind::PartyRespond, {1});
        m_game.partyInvite.clear();
    }
    else if (cmd == "trade") sendAction(net::ActionKind::TradeRequest, {}, {arg});
    else if (cmd == "duel") sendAction(net::ActionKind::DuelRequest, {}, {arg});
    else if (cmd == "forfeit" || cmd == "yield") sendAction(net::ActionKind::DuelForfeit);
    else if (cmd == "join") sendAction(net::ActionKind::JoinInstance, {}, {arg});
    else if (cmd == "help" || cmd == "?")
    {
        for (const char* h : {"Chat: Enter to type. Plain text goes to the channel picked beside the box.",
                 "/s say (30 m)   /p party   /y world   /w name text   /r reply",
                 "/invite name   /leave   /kick name   /promote name   /join name (into their dungeon)",
                 "/trade name (within 5 m)   /duel name   /forfeit"})
            addChatLine(net::ChatChannel::System, {}, {}, h);
    }
    else addChatLine(net::ChatChannel::System, {}, {}, "Unknown command /" + cmd + " (try /help)");
}

void ClientApp::drawChatWindow()
{
    auto& g = m_game;
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({10.0f, ds.y - 300.0f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({460, 210}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(g.chatOpen ? 0.75f : 0.35f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar | (g.chatOpen ? 0 : ImGuiWindowFlags_NoInputs);
    if (!ImGui::Begin("Chat", nullptr, flags))
    {
        ImGui::End();
        return;
    }
    const float inputH = ImGui::GetFrameHeightWithSpacing();
    ImGui::BeginChild("lines", {0, -inputH}, ImGuiChildFlags_None);
    for (const auto& l : g.chat)
    {
        std::string text;
        switch (l.ch)
        {
            case net::ChatChannel::Say: text = l.from + ": " + l.text; break;
            case net::ChatChannel::Party: text = "[Party] " + l.from + ": " + l.text; break;
            case net::ChatChannel::World: text = "[World] " + l.from + ": " + l.text; break;
            case net::ChatChannel::Whisper: text = (l.from == m_playerName ? "To " + l.to : l.from + " whispers") + ": " + l.text; break;
            case net::ChatChannel::System: text = l.text; break;
        }
        ImGui::PushStyleColor(ImGuiCol_Text, channelColor(l.ch));
        ImGui::TextWrapped("%s", text.c_str());
        ImGui::PopStyleColor();
    }
    if (g.chatScroll)
    {
        ImGui::SetScrollHereY(1.0f);
        g.chatScroll = false;
    }
    ImGui::EndChild();
    if (g.chatOpen)
    {
        static const char* kChannels[] = {"Say", "Party", "World"};
        ImGui::SetNextItemWidth(70);
        ImGui::Combo("##ch", &g.chatChannel, kChannels, 3);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1);
        if (g.chatFocusNext)
        {
            ImGui::SetKeyboardFocusHere();
            g.chatFocusNext = false;
        }
        if (ImGui::InputText("##chat", g.chatInput.data(), g.chatInput.size(), ImGuiInputTextFlags_EnterReturnsTrue))
        {
            runChatLine(g.chatInput.data());
            g.chatInput[0] = '\0';
            g.chatOpen = false;
        }
        if (ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Escape)) g.chatOpen = false;
    }
    else
    {
        ImGui::TextDisabled("Enter to chat, / for commands (/help)");
    }
    ImGui::End();
}

// ---- party ------------------------------------------------------------------------------------

void ClientApp::drawPartyFrame()
{
    auto& g = m_game;
    if (!g.partyInvite.empty())
    {
        if (m_frameTime - g.partyInviteAt > 60.0) g.partyInvite.clear();
        const ImVec2 ds = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos({ds.x * 0.5f, ds.y * 0.3f}, ImGuiCond_Always, {0.5f, 0.5f});
        if (ImGui::Begin("Party invite", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse))
        {
            ImGui::Text("%s invites you to a party.", g.partyInvite.c_str());
            if (ImGui::Button("Accept"))
            {
                sendAction(net::ActionKind::PartyRespond, {1});
                g.partyInvite.clear();
            }
            ImGui::SameLine();
            if (ImGui::Button("Decline"))
            {
                sendAction(net::ActionKind::PartyRespond, {0});
                g.partyInvite.clear();
            }
        }
        ImGui::End();
    }
    if (!g.party) return;
    ImGui::SetNextWindowPos({10.0f, 200.0f}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Party", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse))
    {
        ImGui::End();
        return;
    }
    bool iLead = false;
    for (const auto& m : g.party->members) iLead |= m.leader && m.name == m_playerName;
    for (const auto& m : g.party->members)
    {
        ImGui::PushID(m.name.c_str());
        const ClassDef* cls = m.cls ? m_content.combat.classByHash(m.cls) : nullptr;
        std::string label = (m.leader ? "* " : "  ") + m.name + "  " + std::to_string(m.level) + (cls ? " " + cls->name : std::string());
        if (m.inDungeon) label += "  (dungeon)";
        if (!m.online) label += "  (offline)";
        ImGui::PushStyleColor(ImGuiCol_Text, m.online ? IM_COL32(230, 230, 230, 255) : IM_COL32(130, 130, 130, 255));
        ImGui::Selectable(label.c_str(), false, 0, {220, 0});
        ImGui::PopStyleColor();
        if (iLead && m.name != m_playerName && ImGui::BeginPopupContextItem())
        {
            if (ImGui::MenuItem("Make leader")) sendAction(net::ActionKind::PartyPromote, {}, {m.name});
            if (ImGui::MenuItem("Remove from party")) sendAction(net::ActionKind::PartyKick, {}, {m.name});
            ImGui::EndPopup();
        }
        if (m.online)
        {
            const float frac = static_cast<float>(m.health) / 255.0f;
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, frac > 0.3f ? IM_COL32(70, 190, 90, 255) : IM_COL32(210, 70, 60, 255));
            ImGui::ProgressBar(frac, {220, 6}, "");
            ImGui::PopStyleColor();
        }
        if (m.inDungeon && !g.inDungeon && m.name != m_playerName && ImGui::SmallButton("Join in dungeon")) sendAction(net::ActionKind::JoinInstance, {}, {m.name});
        ImGui::PopID();
    }
    if (ImGui::SmallButton("Leave party")) sendAction(net::ActionKind::PartyLeave);
    ImGui::End();
}

// ---- trade ------------------------------------------------------------------------------------

void ClientApp::drawTradeWindow()
{
    auto& g = m_game;
    if (!g.trade) return;
    auto& t = *g.trade;
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({ds.x * 0.5f, ds.y * 0.4f}, ImGuiCond_FirstUseEver, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({560, 0}, ImGuiCond_FirstUseEver);
    bool open = true;
    if (!ImGui::Begin(("Trade with " + t.partner + "###trade").c_str(), &open, ImGuiWindowFlags_NoCollapse))
    {
        ImGui::End();
        return;
    }
    if (!open) sendAction(net::ActionKind::TradeCancel);
    if (t.phase == net::TradePhase::Incoming)
    {
        ImGui::Text("%s wants to trade with you.", t.partner.c_str());
        if (ImGui::Button("Accept")) sendAction(net::ActionKind::TradeRespond, {1});
        ImGui::SameLine();
        if (ImGui::Button("Decline")) sendAction(net::ActionKind::TradeRespond, {0});
        ImGui::End();
        return;
    }
    if (t.phase == net::TradePhase::Outgoing)
    {
        ImGui::Text("Waiting for %s to answer...", t.partner.c_str());
        if (ImGui::Button("Cancel")) sendAction(net::ActionKind::TradeCancel);
        ImGui::End();
        return;
    }
    auto sendOffer = [&]
    { sendTradeOffer(); };
    if (ImGui::BeginTable("sides", 2, ImGuiTableFlags_BordersInnerV))
    {
        ImGui::TableNextColumn();
        ImGui::TextUnformatted("Your offer");
        ImGui::SetNextItemWidth(140);
        const u64 have = g.character ? g.character->gold : 0;
        if (ImGui::InputInt("gold", &g.tradeGold, 10, 100, ImGuiInputTextFlags_EnterReturnsTrue))
        {
            g.tradeGold = std::clamp<int>(g.tradeGold, 0, static_cast<int>(std::min<u64>(have, 0x7FFFFFFF)));
            sendOffer();
        }
        ImGui::TextDisabled("You have %s", goldText(have).c_str());
        for (int s : t.mine.slots)
        {
            const auto d = describeSlot(m_game.inv.at(s));
            ImGui::PushID(s);
            if (ImGui::SmallButton("x"))
            {
                const auto at = std::find(g.tradeSlots.begin(), g.tradeSlots.end(), s) - g.tradeSlots.begin();
                g.tradeSlots.erase(g.tradeSlots.begin() + at);
                if (static_cast<size_t>(at) < g.tradeCounts.size()) g.tradeCounts.erase(g.tradeCounts.begin() + at);
                sendOffer();
            }
            ImGui::SameLine();
            ImGui::TextUnformatted(d.empty() ? "?" : d.front().c_str());
            ImGui::PopID();
        }
        ImGui::TextColored(t.mine.accepted ? ImVec4(0.4f, 1.0f, 0.4f, 1.0f) : ImVec4(0.7f, 0.7f, 0.7f, 1.0f), t.mine.accepted ? "You accepted" : "Not accepted");
        ImGui::TableNextColumn();
        ImGui::Text("%s offers", t.partner.c_str());
        ImGui::Text("%s", goldText(t.theirs.gold).c_str());
        for (const auto& item : t.theirs.items)
        {
            const auto d = describeSlot(item);
            ImGui::BulletText("%s", d.empty() ? "?" : d.front().c_str());
            if (ImGui::IsItemHovered() && d.size() > 1)
            {
                ImGui::BeginTooltip();
                for (const auto& line : d) ImGui::TextUnformatted(line.c_str());
                ImGui::EndTooltip();
            }
        }
        ImGui::TextColored(t.theirs.accepted ? ImVec4(0.4f, 1.0f, 0.4f, 1.0f) : ImVec4(0.7f, 0.7f, 0.7f, 1.0f), t.theirs.accepted ? "They accepted" : "Not accepted");
        ImGui::EndTable();
    }
    ImGui::Separator();
    ImGui::TextDisabled("Add from your bag:");
    int shown = 0;
    for (int s = 0; s < kInventorySlots; ++s)
    {
        if (std::holds_alternative<std::monostate>(m_game.inv.at(s)) || std::find(g.tradeSlots.begin(), g.tradeSlots.end(), s) != g.tradeSlots.end()) continue;
        const auto d = describeSlot(m_game.inv.at(s));
        ImGui::PushID(1000 + s);
        if (shown++ % 3) ImGui::SameLine();
        if (ImGui::Button(d.empty() ? "?" : d.front().c_str(), {170, 0}) && g.tradeSlots.size() < net::kMaxTradeSlots)
        {
            g.tradeSlots.push_back(s);
            g.tradeCounts.push_back(0);
            sendOffer();
        }
        ImGui::PopID();
    }
    ImGui::Separator();
    if (ImGui::Button(t.mine.accepted ? "Accepted" : "Accept trade")) sendAction(net::ActionKind::TradeAccept);
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) sendAction(net::ActionKind::TradeCancel);
    ImGui::End();
}

void ClientApp::sendTradeOffer()
{
    // Gold, then (bag slot, count) pairs; count 0 offers the whole stack (protocol v9).
    std::vector<i32> ints{std::max(0, m_game.tradeGold)};
    for (size_t i = 0; i < m_game.tradeSlots.size(); ++i)
    {
        ints.push_back(m_game.tradeSlots[i]);
        ints.push_back(static_cast<i32>(i < m_game.tradeCounts.size() ? m_game.tradeCounts[i] : 0));
    }
    sendAction(net::ActionKind::TradeOffer, std::move(ints));
}

// ---- merchants --------------------------------------------------------------------------------

bool ClientApp::interactWithNpc()
{
    if (!m_online) return false;
    for (net::NetId id : {m_game.softTarget, m_game.currentTarget})
    {
        const auto it = m_remotes.entities().find(id);
        if (it == m_remotes.entities().end() || it->second.kind != net::EntityKind::Creature) continue;
        const CreatureDef* d = m_content.combat.creatureByHash(it->second.archetype);
        if (!d || !d->npc || glm::length(it->second.current.position - m_player.position) > kNpcReach) continue;
        sendAction(net::ActionKind::VendorOpen, {static_cast<i32>(id)});
        return true;
    }
    return false;
}

void ClientApp::drawVendorWindow()
{
    auto& g = m_game;
    if (!g.vendor) return;
    auto& v = *g.vendor;
    const ItemDatabase& db = m_content.items;
    ImGui::SetNextWindowPos({ImGui::GetIO().DisplaySize.x * 0.5f, 120.0f}, ImGuiCond_FirstUseEver, {0.5f, 0.0f});
    ImGui::SetNextWindowSize({460, 480}, ImGuiCond_FirstUseEver);
    bool open = true;
    if (!ImGui::Begin((v.name + "###vendor").c_str(), &open, ImGuiWindowFlags_NoCollapse))
    {
        ImGui::End();
        return;
    }
    if (!open)
    {
        g.vendor.reset();
        ImGui::End();
        return;
    }
    const u64 have = g.character ? g.character->gold : 0;
    ImGui::Text("Your gold: %s", goldText(have).c_str());
    const i32 vid = static_cast<i32>(v.vendor);
    if (ImGui::BeginTabBar("vendor"))
    {
        if (ImGui::BeginTabItem("Buy"))
        {
            for (size_t i = 0; i < v.items.size(); ++i)
            {
                const auto& it = v.items[i];
                const auto d = describeSlot(it.item);
                ImGui::PushID(static_cast<int>(i));
                const bool can = have >= it.price && it.stock != 0;
                if (!can) ImGui::BeginDisabled();
                if (ImGui::SmallButton("Buy")) sendAction(net::ActionKind::VendorBuy, {vid, static_cast<i32>(i), 1});
                if (!can) ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::Text("%-28s %6u g%s", d.empty() ? "?" : d.front().c_str(), it.price,
                    it.stock >= 0 ? std::format("   ({} left)", it.stock).c_str() : "");
                if (ImGui::IsItemHovered() && d.size() > 1)
                {
                    ImGui::BeginTooltip();
                    for (const auto& line : d) ImGui::TextUnformatted(line.c_str());
                    ImGui::EndTooltip();
                }
                ImGui::PopID();
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Sell"))
        {
            std::string cats;
            for (const auto& c : v.buys) cats += (cats.empty() ? "" : ", ") + c;
            ImGui::TextDisabled("Buys: %s", cats.empty() ? "nothing" : cats.c_str());
            for (int s = 0; s < kInventorySlots; ++s)
            {
                const SlotContent& c = m_game.inv.at(s);
                if (std::holds_alternative<std::monostate>(c)) continue;
                const std::string cat = tradeCategory(db, c);
                if (std::find(v.buys.begin(), v.buys.end(), cat) == v.buys.end()) continue;
                const u32 unit = itemValue(db, c);
                const u32 each = unit == 0 ? 0 : std::max<u32>(1, static_cast<u32>(std::floor(unit * v.sellRate)));
                const u32 n = std::holds_alternative<ItemStack>(c) ? std::get<ItemStack>(c).count : 1;
                const auto d = describeSlot(c);
                ImGui::PushID(s);
                if (ImGui::SmallButton("Sell")) sendAction(net::ActionKind::VendorSell, {vid, s, 0});
                if (n > 1)
                {
                    ImGui::SameLine();
                    if (ImGui::SmallButton("1")) sendAction(net::ActionKind::VendorSell, {vid, s, 1});
                }
                ImGui::SameLine();
                ImGui::Text("%-30s %u g%s", d.empty() ? "?" : d.front().c_str(), each * n, n > 1 ? std::format(" ({} each)", each).c_str() : "");
                ImGui::PopID();
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Buy back"))
        {
            if (v.buyback.empty()) ImGui::TextDisabled("Nothing sold yet.");
            for (size_t i = 0; i < v.buyback.size(); ++i)
            {
                const auto d = describeSlot(v.buyback[i].item);
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::SmallButton("Buy back")) sendAction(net::ActionKind::VendorBuyback, {vid, static_cast<i32>(i)});
                ImGui::SameLine();
                ImGui::Text("%-30s %u g", d.empty() ? "?" : d.front().c_str(), v.buyback[i].price);
                ImGui::PopID();
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

// ---- the selected player ----------------------------------------------------------------------

void ClientApp::drawTargetActions()
{
    const auto it = m_remotes.entities().find(m_game.currentTarget);
    if (it == m_remotes.entities().end() || it->second.kind != net::EntityKind::Player) return;
    const std::string& name = it->second.name;
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({ds.x * 0.5f + 230.0f, 12.0f}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Player", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse))
    {
        ImGui::End();
        return;
    }
    ImGui::TextUnformatted(name.c_str());
    if (ImGui::Button("Invite")) sendAction(net::ActionKind::PartyInvite, {}, {name});
    ImGui::SameLine();
    if (ImGui::Button("Trade")) sendAction(net::ActionKind::TradeRequest, {}, {name});
    ImGui::SameLine();
    if (ImGui::Button("Duel")) sendAction(net::ActionKind::DuelRequest, {}, {name});
    ImGui::SameLine();
    if (ImGui::Button("Whisper")) openChat("/w " + name + " ");
    ImGui::End();
}

// ---- HUD --------------------------------------------------------------------------------------

void ClientApp::drawSocialHud(const FrameView& view)
{
    if (!m_online) return;
    auto& g = m_game;
    if (m_legacyUi)
    {
        drawChatWindow();
        drawPartyFrame();
        drawTradeWindow();
        drawVendorWindow();
        drawTargetActions();
    }

    // Duels: the challenge, the countdown / timer, and the ring on the ground.
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const auto& d = g.duel;
    const float left = std::max(0.0f, d.timeLeft - static_cast<float>(m_frameTime - g.duelAt));
    if (d.phase == net::DuelPhase::Incoming && m_legacyUi)
    {
        ImGui::SetNextWindowPos({ds.x * 0.5f, ds.y * 0.36f}, ImGuiCond_Always, {0.5f, 0.5f});
        if (ImGui::Begin("Duel", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse))
        {
            ImGui::Text("%s challenges you to a duel.", d.opponent.c_str());
            if (ImGui::Button("Fight")) sendAction(net::ActionKind::DuelRespond, {1});
            ImGui::SameLine();
            if (ImGui::Button("Decline")) sendAction(net::ActionKind::DuelRespond, {0});
        }
        ImGui::End();
    }
    else if (d.phase == net::DuelPhase::Countdown || d.phase == net::DuelPhase::Active)
    {
        const std::string text = d.phase == net::DuelPhase::Countdown ? std::format("Duel vs {} in {:.0f}", d.opponent, std::ceil(left)) : std::format("Duel vs {}   {:.0f}:{:02.0f}   (/forfeit)", d.opponent, std::floor(left / 60.0f), std::fmod(std::floor(left), 60.0f));
        const ImVec2 ts = ImGui::CalcTextSize(text.c_str());
        const ImVec2 at{(ds.x - ts.x) * 0.5f, 70.0f};
        if (m_legacyUi)
        {
            dl->AddRectFilled({at.x - 10, at.y - 5}, {at.x + ts.x + 10, at.y + ts.y + 5}, IM_COL32(40, 10, 10, 200), 5.0f);
            dl->AddText(at, IM_COL32(255, 170, 120, 255), text.c_str());
        }
        // The ring: leaving it loses the duel.
        constexpr int kSegs = 64;
        std::optional<ImVec2> prev;
        for (int i = 0; i <= kSegs; ++i)
        {
            const float a = static_cast<float>(i) / kSegs * 6.2831853f;
            const glm::vec3 p = d.centre + glm::vec3(std::cos(a) * d.radius, 0.3f, std::sin(a) * d.radius);
            const auto cur = project(view, p, ds);
            if (prev && cur) dl->AddLine(*prev, *cur, IM_COL32(255, 120, 60, 200), 2.0f);
            prev = cur;
        }
    }
    else if (d.phase == net::DuelPhase::Outgoing && m_legacyUi)
    {
        const std::string text = "Waiting for " + d.opponent + " to accept the duel";
        const ImVec2 ts = ImGui::CalcTextSize(text.c_str());
        dl->AddText({(ds.x - ts.x) * 0.5f, 70.0f}, IM_COL32(220, 200, 180, 255), text.c_str());
    }

    // Gold, beside the action bar.
    if (g.character && m_legacyUi)
    {
        const std::string text = goldText(g.character->gold);
        const ImVec2 ts = ImGui::CalcTextSize(text.c_str());
        dl->AddText({ds.x - ts.x - 16.0f, ds.y - ts.y - 12.0f}, IM_COL32(255, 215, 90, 255), text.c_str());
    }
}

} // namespace bq::client
