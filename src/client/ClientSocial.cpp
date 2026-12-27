// Stage 6A social and economy on the client (docs/SOCIAL.md): social messages, chat and its slash
// commands, trade offers, merchants and the duel ring. The screens are the game UI
// (ui/SocialScreens.cpp). Presentation only: the server checks and runs everything.
#include "ClientApp.h"

#include "bq/core/Log.h"

#include <imgui.h>

#include <glm/geometric.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <sstream>

#include <SDL3/SDL.h>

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
        case net::ChatChannel::Company: return IM_COL32(130, 220, 140, 255);
        case net::ChatChannel::Raid: return IM_COL32(255, 127, 80, 255);
    }
    return IM_COL32_WHITE;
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

void ClientApp::addChatLine(net::ChatChannel ch, std::string from, std::string to, std::string text, std::string tag, bool gm)
{
    m_game.chat.push_back({ch, std::move(from), std::move(to), std::move(text), std::move(tag), gm});
    while (m_game.chat.size() > kChatHistory) m_game.chat.pop_front();
    m_game.chatScroll = true;
    m_game.chatActiveAt = m_frameTime; // a new line opens the chat again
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
                if (m->channel == net::ChatChannel::Whisper && m->from != me)
                {
                    g.replyTo = m->from;
                    sfx("chat.whisper");
                }
                // Say: a speech bubble over the speaker too (if we can see them).
                if (m->channel == net::ChatChannel::Say && m->fromEntity && m_remotes.entities().contains(m->fromEntity))
                {
                    g.yells.push_back({m->fromEntity, m->text, m_frameTime + 6.0});
                    while (g.yells.size() > 6) g.yells.pop_front();
                }
                // The server's own lines may name a key ({key:character}); players' lines are left as typed.
                addChatLine(m->channel, m->from, m->to, m->channel == net::ChatChannel::System ? keyText(m->text) : m->text, m->tag, m->gm);
            }
            return true;
        case net::MessageType::PartyState:
            if (auto m = net::decodePartyState(p))
            {
                if (m->members.empty()) g.party.reset();
                else g.party = std::move(*m);
            }
            return true;
        case net::MessageType::CompanyState: // Stage 12 (docs/SOCIAL.md#companies)
            if (auto m = net::decodeCompanyState(p))
            {
                if (m->registrar != g.company.registrar) g.charterHidden = 0; // a new form opens
                if (m->clerk != g.company.clerk) g.hallHidden = 0;            // a new hall ledger
                g.company = std::move(*m);
            }
            return true;
        case net::MessageType::CompanyVault: // milestone 10 (ui/VaultUi.cpp)
            if (auto m = net::decodeCompanyVault(p))
            {
                if (m->open)
                {
                    if (!g.vault) g.vaultTab = 0;
                    g.vault = std::move(*m);
                }
                else
                    g.vault.reset();
            }
            return true;
        case net::MessageType::CompanyInvite:
            if (auto m = net::decodeCompanyInvite(p))
            {
                addChatLine(net::ChatChannel::System, {}, {}, std::format("{} invites you to join {} <{}>.", m->from, m->company, m->tag));
                g.companyInvite = std::move(*m);
                g.companyInviteAt = m_frameTime;
                sfx("ui.notify");
            }
            return true;
        case net::MessageType::PartyInvite:
            if (auto m = net::decodePartyInvite(p))
            {
                g.partyInvite = m->from;
                g.partyInviteRaid = m->raid;
                g.partyInviteAt = m_frameTime;
                sfx("ui.notify");
                addChatLine(net::ChatChannel::System, {}, {}, m->from + (m->raid ? " invites your party to their raid." : " invites you to a party."));
            }
            return true;
        case net::MessageType::RaidState: // Stage 15 (docs/SOCIAL.md#raids)
            if (auto m = net::decodeRaidState(p))
            {
                if (m->raidId == 0)
                {
                    g.raid.reset();
                    if (g.chatChannel == 4) g.chatChannel = 1;
                }
                else g.raid = std::move(*m);
            }
            return true;
        case net::MessageType::ReadyCheckState:
            if (auto m = net::decodeReadyCheckState(p))
            {
                if (m->from.empty()) g.readyCheck.reset();
                else
                {
                    if (!g.readyCheck || g.readyCheck->done) sfx("ui.notify");
                    g.readyCheck = std::move(*m);
                    g.readyCheckAt = m_frameTime;
                }
            }
            return true;
        case net::MessageType::MarkerState:
            if (auto m = net::decodeMarkerState(p)) g.markers = std::move(m->marks);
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
        case net::MessageType::MapState: // Stage 10: what the world map may show
            if (auto m = net::decodeMapState(p)) g.worldMap.apply(*m);
            return true;
        case net::MessageType::SkillState: // Stage 10: skills (docs/SKILLS.md)
            if (auto m = net::decodeSkillState(p))
            {
                const SkillDatabase& db = m_content.skills;
                if (m->full) g.skills.clear();
                for (const auto& s : m->skills)
                {
                    const int before = g.skills.level(db, s.skill);
                    g.skills.set(s.skill, s.xp);
                    const SkillDef* d = db.find(s.skill);
                    if (!m->full && g.haveSkills && d && g.skills.level(db, s.skill) > before)
                        toast(std::format("{} {}", d->name, g.skills.level(db, s.skill)), false);
                }
                g.haveSkills = true;
            }
            return true;
        case net::MessageType::RecipeState: // Stage 10: learned recipes (docs/SKILLS.md#known-recipes)
            if (auto m = net::decodeRecipeState(p))
            {
                if (m->full) g.recipes.clear();
                g.recipes.insert(m->recipes.begin(), m->recipes.end());
            }
            return true;
        case net::MessageType::MailState: // Stage 12 (docs/SOCIAL.md#mail)
            if (auto m = net::decodeMailState(p)) g.mail = std::move(*m);
            return true;
        case net::MessageType::WhoList: // Stage 12: /who and the Social window (docs/SOCIAL.md#who)
            if (auto m = net::decodeWhoList(p))
            {
                if (g.whoToChat)
                {
                    for (const auto& r : m->rows)
                    {
                        const ClassDef* c = m_content.combat.cls(r.cls);
                        addChatLine(net::ChatChannel::System, {}, {}, std::format("{}{}  level {} {}  {}", r.tag.empty() ? "" : "<" + r.tag + "> ", r.name, r.level, c ? c->name : std::string("adventurer"), r.where));
                    }
                    addChatLine(net::ChatChannel::System, {}, {}, m->total > m->rows.size() ? std::format("{} players found (showing {}).", m->total, m->rows.size()) : std::format("{} player{} found.", m->total, m->total == 1 ? "" : "s"));
                }
                g.who = std::move(*m);
                g.whoToChat = false;
            }
            return true;
        case net::MessageType::FriendsState: // Stage 12: friends and ignore list (docs/SOCIAL.md#friends-and-ignore)
            if (auto m = net::decodeFriendsState(p)) g.friends = std::move(*m);
            return true;
        case net::MessageType::RepState: // Stage 11: standing with factions (docs/FACTIONS.md#reputation)
            if (auto m = net::decodeRepState(p))
            {
                if (m->full) g.reputation.clear();
                for (const auto& s : m->standings)
                    if (s.standing == 0) g.reputation.erase(s.faction);
                    else g.reputation[s.faction] = s.standing;
            }
            return true;
        case net::MessageType::AchievementState: // Stage 15 (docs/ACHIEVEMENTS.md)
            if (auto m = net::decodeAchievementState(p))
            {
                if (m->full) g.achievements.clear();
                for (auto& e : m->entries) g.achievements[e.id] = e;
                g.title = m->title;
            }
            return true;
        case net::MessageType::CaravanState: // Stage 10 (ui/TravelUi.cpp)
            if (auto m = net::decodeCaravanState(p))
            {
                if (m->master == 0) g.caravan.reset();
                else
                {
                    g.caravan = std::move(*m);
                    setMouseLook(false);
                }
            }
            return true;
        case net::MessageType::BankState: // Stage 9 (ui/BankUi.cpp)
            if (auto m = net::decodeBankState(p))
            {
                if (m->banker == 0) g.bank.reset();
                else
                {
                    if (!g.bank || g.bank->banker != m->banker) g.bankTab = 0; // newly opened: first tab
                    g.bank = std::move(*m);
                    g.showInventory = true; // the bag sits next to it for dragging
                    setMouseLook(false);
                }
            }
            return true;
        case net::MessageType::MarketState: // Stage 13: the Broker window
            if (auto m = net::decodeMarketState(p))
            {
                if (m->broker == 0) g.market.reset();
                else
                {
                    if (!g.market || g.market->broker != m->broker) g.broker = {}; // a fresh window opens on Browse
                    g.market = std::move(*m);
                    g.vendor.reset();
                    g.questOffer.reset(); // one window at a time with the Broker
                    setMouseLook(false);
                }
            }
            return true;
        case net::MessageType::ConsignState: // milestone 9: the Consigner's window
            if (auto m = net::decodeConsignState(p))
            {
                if (m->npc == 0) g.consign.reset();
                else
                {
                    if (!g.consign || g.consign->npc != m->npc) g.consignUi = {};
                    g.consign = std::move(*m);
                    g.vendor.reset();
                    g.market.reset();
                    g.bazaar.reset();
                    g.questOffer.reset(); // one window at a time
                    setMouseLook(false);
                }
            }
            return true;
        case net::MessageType::StallShow: // milestone 8: rented stalls near you, for their signs and counters
            if (auto m = net::decodeStallShow(p)) g.stallShow = std::move(m->stalls);
            return true;
        case net::MessageType::BazaarState: // milestone 7: a Steward's or a stall's window
            if (auto m = net::decodeBazaarState(p))
            {
                if (m->npc == 0) g.bazaar.reset();
                else
                {
                    if (!g.bazaar || g.bazaar->npc != m->npc) g.bazaarUi.stockSlot = -1;
                    g.bazaar = std::move(*m);
                    g.consign.reset();
                    g.vendor.reset();
                    g.market.reset();
                    g.questOffer.reset(); // one window at a time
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
        case net::MessageType::WorldTime:
            if (auto m = net::decodeWorldTime(p))
            { // the server's clock (docs/TOWNS.md)
                m_dayHour = m->hour;
                m_dayClock.minutes = m->dayMinutes;
                m_dayAt = m_frameTime;
            }
            return true;
        case net::MessageType::DuelState:
            if (auto m = net::decodeDuelState(p))
            {
                g.duel = *m;
                g.duelAt = m_frameTime;
            }
            return true;
        case net::MessageType::QuestLogState:
            if (auto m = net::decodeQuestLogState(p))
            {
                QuestLog log;
                for (const auto& a : m->active)
                {
                    ActiveQuest aq{a.id, {}, {}, a.timeLeft, a.hasGiverPos, a.giverX, a.giverZ};
                    for (u16 v : a.progress) aq.progress.push_back(v);
                    // An objective moved on: say so (the tracker shows it too).
                    if (const ActiveQuest* old = g.quests.find(a.id))
                        if (const QuestDef* q = m_content.quests.find(a.id))
                            for (size_t i = 0; i < aq.progress.size() && i < q->objectives.size(); ++i)
                                if (i < old->progress.size() && aq.progress[i] > old->progress[i])
                                    toast(objectiveText(q->objectives[i], &m_content.items, &m_content.combat) + ": " +
                                        std::to_string(aq.progress[i]) + " / " + std::to_string(q->objectives[i].count));
                    log.active.push_back(std::move(aq));
                }
                log.done = std::move(m->done);
                std::sort(log.done.begin(), log.done.end());
                log.heard = std::move(m->heard); // Stage 11: rumors (leads)
                std::sort(log.heard.begin(), log.heard.end());
                for (const auto& d : log.done)
                    if (!g.quests.isDone(d) && g.quests.find(d)) sfx("quest.complete");
                // Stage 17: with none tracked, the quest just taken is (the map and minimap mark its way).
                if (g.questsAt > 0.0 && (g.trackedQuest.empty() || !log.find(g.trackedQuest)))
                {
                    const auto fresh = std::find_if(log.active.begin(), log.active.end(), [&](const ActiveQuest& a)
                    { return !g.quests.find(a.id); });
                    if (fresh != log.active.end())
                    {
                        g.trackedQuest = fresh->id;
                        saveUiLayout();
                    }
                }
                g.quests = std::move(log);
                g.questsAt = m_frameTime;
                if (!g.questSel.empty() && !g.quests.find(g.questSel)) g.questSel.clear();
            }
            return true;
        case net::MessageType::LootState:
            if (auto m = net::decodeLootState(p))
            {
                if (m->source == net::LootSource::None) g.loot.reset();
                else
                {
                    if (!g.loot) sfx("ui.open");
                    g.loot = std::move(*m);
                    setMouseLook(false);
                }
            }
            return true;
        case net::MessageType::GroupLootState: // Stage 15 (docs/SOCIAL.md#the-group-loot-box)
            if (auto m = net::decodeGroupLootState(p))
            {
                if (m->boxes.size() > g.groupLoot.size()) sfx("ui.open");
                g.groupLoot = std::move(m->boxes);
                g.groupLootAt = m_frameTime;
                if (!g.groupLoot.empty()) setMouseLook(false);
            }
            return true;
        case net::MessageType::DialogueState: // Stage 11: an npc's dialogue (docs/DIALOGUE.md)
            if (auto m = net::decodeDialogueState(p))
            {
                if (m->entity == 0) g.dialogue.reset();
                else
                {
                    if (!g.dialogue || g.dialogue->entity != m->entity) sfx("quest.offer");
                    g.dialogue = std::move(*m);
                    g.questOffer.reset(); // one window at a time with the npc
                    g.vendor.reset();
                    setMouseLook(false);
                }
            }
            return true;
        case net::MessageType::QuestOffer:
            if (auto m = net::decodeQuestOffer(p))
            {
                if (!m->entries.empty() || m->shop || m->bind || m->caravan || m->heals) g.dialogue.reset();
                if (m->entries.empty() && !m->shop && !m->bind && !m->caravan && !m->heals) g.questOffer.reset(); // an empty offer closes the dialog
                else
                {
                    g.questPick = m->entries.empty() ? std::string() : m->entries.front().quest; // Stage 10: a binder may have no quests
                    g.questReward = -1;
                    g.questOffer = std::move(*m);
                    g.questOfferAt = static_cast<double>(SDL_GetTicks()) / 1000.0; // Stage 11: the priest's wait counts from here
                    g.vendor.reset(); // one window at a time with the giver
                    sfx("quest.offer");
                    setMouseLook(false);
                }
            }
            return true;
        default: return false;
    }
}

// ---- chat -------------------------------------------------------------------------------------

void ClientApp::openChat(const std::string& prefill)
{
    if (!m_uiReady) return;
    if (ui::Node* chat = m_ui.screen("chat"))
        if (ui::Node* in = chat->find("chat.input"))
        {
            in->edit.setText(prefill);
            m_ui.setFocus(in);
            setMouseLook(false);
        }
}

// Stage 16 (docs/MODERATION.md): a moderator's commands go to the server as typed; it checks the
// role again. For everyone else /kick stays the party's.
bool ClientApp::modCommand(const std::string& cmd, const std::string& line)
{
    static constexpr std::string_view kMod[] = {"kick", "mute", "unmute", "ban", "unban", "announce", "tp", "summon", "inspect", "audit", "gm"};
    static constexpr std::string_view kAdmin[] = {"role", "reload", "restore"};
    const bool admin = std::find(std::begin(kAdmin), std::end(kAdmin), cmd) != std::end(kAdmin);
    if (!admin && std::find(std::begin(kMod), std::end(kMod), cmd) == std::end(kMod)) return false;
    const u8 flags = m_game.character ? m_game.character->flags : u8{0};
    if (!(flags & (admin ? net::kCharAdmin : net::kCharMod)))
    {
        if (cmd == "kick") return false;
        addChatLine(net::ChatChannel::System, {}, {}, admin ? "Only admins can do that." : "Only moderators can do that.");
        return true;
    }
    m_net.send(net::Channel::Control, net::encode(net::ModCommand{m_game.nextRequest++, line}), true);
    return true;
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
        static constexpr net::ChatChannel kDefault[] = {net::ChatChannel::Say, net::ChatChannel::Party, net::ChatChannel::World, net::ChatChannel::Company, net::ChatChannel::Raid};
        say(kDefault[std::clamp(m_game.chatChannel, 0, 4)], line);
        return;
    }
    auto [cmd, rest] = splitFirst(line.substr(1));
    std::transform(cmd.begin(), cmd.end(), cmd.begin(), [](unsigned char c)
    {
        return static_cast<char>(std::tolower(c));
    });
    const auto [arg, tail] = splitFirst(rest);
    if (modCommand(cmd, line.substr(1))) return;
    if (cmd == "s" || cmd == "say") say(net::ChatChannel::Say, rest);
    else if (cmd == "p" || cmd == "party") say(net::ChatChannel::Party, rest);
    else if (cmd == "c") say(net::ChatChannel::Company, rest); // Stage 12 (/g waits for Stage 13)
    else if (cmd == "ra" || cmd == "raid") say(net::ChatChannel::Raid, rest); // Stage 15 (docs/SOCIAL.md#raids)
    else if (cmd == "raidform") sendAction(net::ActionKind::RaidForm);
    else if (cmd == "rinvite" || cmd == "raidinvite") sendAction(net::ActionKind::RaidInvite, {}, {arg});
    else if (cmd == "raidleave") sendAction(net::ActionKind::RaidLeave);
    else if (cmd == "raidpromote") sendAction(net::ActionKind::RaidPromote, {}, {arg});
    else if (cmd == "raidassist") sendAction(net::ActionKind::RaidAssist, {tail == "off" ? 0 : 1}, {arg});
    else if (cmd == "rc" || cmd == "readycheck") sendAction(net::ActionKind::ReadyCheck);
    else if (cmd == "mark")
    {
        const auto m = net::targetMarkerFromString(arg.empty() ? "skull" : arg);
        if (!m) addChatLine(net::ChatChannel::System, {}, {}, "Markers: skull, cross, star, moon, square, diamond, or clear.");
        else if (!m_game.currentTarget) addChatLine(net::ChatChannel::System, {}, {}, "Select a creature to mark first.");
        else sendAction(net::ActionKind::SetMarker, {static_cast<i32>(m_game.currentTarget), static_cast<i32>(*m)});
    }
    else if (cmd == "y" || cmd == "world") say(net::ChatChannel::World, rest);
    else if (cmd == "w" || cmd == "whisper" || cmd == "tell") say(net::ChatChannel::Whisper, tail, arg);
    else if (cmd == "r" || cmd == "reply")
    {
        if (m_game.replyTo.empty()) addChatLine(net::ChatChannel::System, {}, {}, "Nobody has whispered to you yet.");
        else say(net::ChatChannel::Whisper, rest, m_game.replyTo);
    }
    else if (cmd == "invite") sendAction(net::ActionKind::PartyInvite, {}, {arg});
    else if (cmd == "leave") sendAction(net::ActionKind::PartyLeave);
    else if (cmd == "kick" || cmd == "partykick") sendAction(net::ActionKind::PartyKick, {}, {arg});
    else if (cmd == "promote") sendAction(net::ActionKind::PartyPromote, {}, {arg});
    else if (cmd == "accept" && !m_game.partyInvite.empty())
    {
        sendAction(m_game.partyInviteRaid ? net::ActionKind::RaidRespond : net::ActionKind::PartyRespond, {1});
        m_game.partyInvite.clear();
    }
    else if (cmd == "trade") sendAction(net::ActionKind::TradeRequest, {}, {arg});
    else if (cmd == "duel") sendAction(net::ActionKind::DuelRequest, {}, {arg});
    else if (cmd == "forfeit" || cmd == "yield") sendAction(net::ActionKind::DuelForfeit);
    else if (cmd == "join") sendAction(net::ActionKind::JoinInstance, {}, {arg});
    // Stage 12: friends and ignore (docs/SOCIAL.md#friends-and-ignore).
    else if (cmd == "who") sendWhoQuery(rest, true);
    else if (cmd == "mail") // Stage 12: the mailbox in chat (the mail window opens at a mailbox)
    {
        if (m_game.mail.letters.empty()) addChatLine(net::ChatChannel::System, {}, {}, "Your mailbox is empty.");
        for (const auto& l : m_game.mail.letters)
        {
            std::string carried;
            if (l.gold) carried = std::format("{} gold", l.gold);
            if (!l.items.empty()) carried += std::format("{}{} item{}", carried.empty() ? "" : ", ", l.items.size(), l.items.size() == 1 ? "" : "s");
            addChatLine(net::ChatChannel::System, {}, {}, std::format("{}{} from {}: {}{}  ({} days left)", (l.flags & net::MailState::kRead) ? "" : "* ", (l.flags & net::MailState::kReturned) ? "Returned" : "Letter", l.from.empty() ? std::string("the post") : l.from, l.subject, carried.empty() ? "" : "  [" + carried + "]", (l.expiresIn + 86399) / 86400));
        }
    }
    else if (cmd == "company" || cmd == "co") companyCommand(rest); // Stage 12
    else if (cmd == "market" && rest == "tick") sendAction(net::ActionKind::DevMarketTick); // Stage 13 milestone 10 (Dev servers)
    else if (cmd == "economy") sendAction(net::ActionKind::DevEconomy); // Stage 13 milestone 11 (Dev servers)
    else if (cmd == "friend") sendAction(net::ActionKind::FriendAdd, {}, {arg});
    else if (cmd == "unfriend") sendAction(net::ActionKind::FriendRemove, {}, {arg});
    else if (cmd == "ignore") sendAction(net::ActionKind::IgnoreAdd, {}, {arg});
    else if (cmd == "unignore") sendAction(net::ActionKind::IgnoreRemove, {}, {arg});
    else if (cmd == "friends")
    {
        const auto& fs = m_game.friends.friends;
        if (fs.empty()) addChatLine(net::ChatChannel::System, {}, {}, "No friends yet: /friend name adds one.");
        else
        {
            std::string online, offline;
            for (const auto& f : fs)
            {
                std::string& to = f.online ? online : offline;
                to += (to.empty() ? "" : ", ") + f.name + (f.online ? std::format(" ({})", f.level) : "");
            }
            addChatLine(net::ChatChannel::System, {}, {}, std::format("Friends online: {}", online.empty() ? "none" : online));
            if (!offline.empty()) addChatLine(net::ChatChannel::System, {}, {}, "Offline: " + offline);
        }
    }
    else if (cmd == "ignores" || cmd == "ignored")
    {
        std::string list;
        for (const auto& n : m_game.friends.ignores) list += (list.empty() ? "" : ", ") + n;
        addChatLine(net::ChatChannel::System, {}, {}, list.empty() ? "You aren't ignoring anyone." : "Ignoring: " + list);
    }
    else if (cmd == "logout") // Stage 16: back to Select Character (endOnlineSession)
        leaveWorld();
    else if (cmd == "settings" || cmd == "options") // Stage 17
        openSettings();
    else if (cmd == "help" || cmd == "?")
    {
        for (const char* h : {"Chat: {key:chat} to type. Plain text goes to the channel picked beside the box.   /logout: back to your characters   /settings",
                 "/s say (30 m)   /p party   /y world   /c company   /w name text   /r reply",
                 "/invite name   /leave   /partykick name (or /kick)   /promote name   /join name (into their dungeon)",
                 "/rinvite name (their party joins your raid)   /raidleave   /raidpromote name   /raidassist name [off]   /ra raid chat",
                 "/rc ready check   /mark skull|cross|star|moon|square|diamond|clear (your target; or right-click the target frame)",
                 "/trade name (within 5 m)   /duel name   /forfeit",
                 "/friend name   /unfriend name   /friends   /ignore name   /unignore name   /ignores",
                 "/who [name part] [class] [level or 10-15] [<TAG>]   {key:social}: the Social window   /mail: your mailbox",
                 "/company (your roster)   /company invite name   /company leave   /company kick name   /company disband",
                 "/company promote name   /company demote name   /company lead name   /company note text   /company setnote name text",
                 "/company motd text (the message of the day; no text clears it)",
                 "Dev servers: /market tick (the NPC market runs now)   /economy (gold made and sunk)"})
            addChatLine(net::ChatChannel::System, {}, {}, keyText(h));
        const u8 flags = m_game.character ? m_game.character->flags : u8{0};
        if (flags & net::kCharMod) // Stage 16 (docs/MODERATION.md)
            for (const char* h : {"Moderators: /kick name [reason]   /mute name minutes [reason]   /unmute name   /ban name days [reason]   /unban name",
                     "/announce text   /tp name   /summon name   /inspect name   /audit name [kind] [days]   /gm on|off (the [GM] tag)"})
                addChatLine(net::ChatChannel::System, {}, {}, h);
        if (flags & net::kCharAdmin)
            addChatLine(net::ChatChannel::System, {}, {}, "Admins: /ban name perm [reason]   /role name player|mod|admin   /restore name (a deleted character)   /reload (scripts)");
    }
    else addChatLine(net::ChatChannel::System, {}, {}, "Unknown command /" + cmd + " (try /help)");
}

// ---- party ------------------------------------------------------------------------------------

// ---- trade ------------------------------------------------------------------------------------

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
        sendAction(net::ActionKind::Talk, {static_cast<i32>(id)}); // its quests, else its shop
        return true;
    }
    return false;
}

bool ClientApp::talkToNearest()
{
    if (!m_online) return false;
    const glm::vec2 facing{std::sin(m_yaw), -std::cos(m_yaw)};
    net::NetId best = 0;
    float bestD = kNpcReach;
    for (const auto& [id, e] : m_remotes.entities())
    {
        const CreatureDef* d = e.kind == net::EntityKind::Creature && !(e.state & net::kStateDead) ? m_content.combat.creatureByHash(e.archetype) : nullptr;
        if (!d || !d->npc) continue;
        const glm::vec3 to = e.current.position - m_player.position;
        const float dist = glm::length(to);
        const glm::vec2 flat{to.x, to.z};
        if (dist >= bestD || (glm::length(flat) > 0.5f && glm::dot(glm::normalize(flat), facing) < 0.5f)) continue; // 60 degrees either way
        best = id;
        bestD = dist;
    }
    if (best) sendAction(net::ActionKind::Talk, {static_cast<i32>(best)});
    return best != 0;
}

// ---- HUD --------------------------------------------------------------------------------------

void ClientApp::drawSocialHud(const FrameView& view)
{
    if (!m_online) return;
    auto& g = m_game;

    // Duels: the ring on the ground (the game UI shows the challenge and the timer).
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImDrawList* dl = m_marks.list(); // a world mark: hidden by what stands in front (docs/GAME_UI.md)
    const auto& d = g.duel;
    if (d.phase == net::DuelPhase::Countdown || d.phase == net::DuelPhase::Active)
    {
        // The ring: leaving it loses the duel.
        constexpr int kSegs = 64;
        std::optional<WorldMarks::Point> prev;
        for (int i = 0; i <= kSegs; ++i)
        {
            const float a = static_cast<float>(i) / kSegs * 6.2831853f;
            const glm::vec3 p = d.centre + glm::vec3(std::cos(a) * d.radius, 0.3f, std::sin(a) * d.radius);
            const auto cur = WorldMarks::project(view.viewProj, view.cameraPos, p, ds, 0.3f);
            if (prev && cur)
            {
                dl->AddLine(prev->pos, cur->pos, IM_COL32(255, 120, 60, 200), 2.0f);
                const WorldMarks::Point ends[2] = {*prev, *cur};
                m_marks.fillNearest(ends, 2);
            }
            prev = cur;
        }
    }
}

} // namespace bq::client
