// GameServer, Stage 6A social systems: chat, parties and opt-in duels, plus the hostility rule.
// See docs/SOCIAL.md.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"
#include "bq/persist/IoThread.h"
#include "bq/script/ScriptHost.h"
#include "bq/worldgen/TownPlanner.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <ctime>
#include <format>

namespace bq::sim
{

namespace
{

constexpr double kChatWindow = 5.0;     // seconds
constexpr size_t kChatBurst = 5;        // messages per window
constexpr double kChatMute = 10.0;      // seconds muted after spamming
constexpr float kSayRange = 30.0f;      // metres
constexpr double kInviteTimeout = 60.0;
constexpr double kWhoInterval = 1.0;  // Stage 12: one /who a second per player
// Milestone 13: lists that change because someone came or went go out at most this often, and
// invites and letters share an allowance of kSocialBurst that refills one per kSocialRefill seconds.
constexpr double kPresenceInterval = 2.0;
constexpr double kSocialBurst = 10.0;
constexpr double kSocialRefill = 3.0;
constexpr float kWhoTownRange = 64.0f; // /who says a town within this of its centre (as visiting it does)
constexpr float kPartyXpRange = 40.0f;
constexpr double kDuelCountdown = 3.0;
constexpr float kDuelRadius = 40.0f;
constexpr double kDuelTimeLimit = 180.0;
constexpr float kDuelRequestRange = 30.0f;

net::ActionResult fail(const net::PlayerAction& a, std::string msg) { return {a.requestId, false, std::move(msg)}; }
net::ActionResult done(const net::PlayerAction& a, std::string msg = {}) { return {a.requestId, true, std::move(msg)}; }

} // namespace

// ---- hostility --------------------------------------------------------------------------------

// Who fights whom (Stage 11, docs/FACTIONS.md). npcs stay out of every fight, except guards.
// Players fight each other only in a duel. A guard and a player: only when the player's standing
// with the guard's faction is at a tier with no service (Hostile). A creature and a player: its
// faction's attitude to players (a creature with no faction fights players, as before factions).
// Two creatures (a guard among them): the faction matrix.
bool GameServer::hostile(const Combatant& a, const Combatant& b) const
{
    if ((a.npc && !a.guard) || (b.npc && !b.guard)) return false;
    if (a.isPlayer && b.isPlayer) return dueling(a.id, b.id);
    if ((a.guard && b.isPlayer) || (b.guard && a.isPlayer))
    {
        const Combatant& guard = a.guard ? a : b;
        const Combatant& pc = a.guard ? b : a;
        const FactionDef* f = m_content.factions.at(guard.faction);
        if (!f || !f->reputation) return false;
        auto ie = m_byEntity.find(pc.id);
        if (ie == m_byEntity.end()) return false;
        auto ip = m_players.find(ie->second);
        return ip != m_players.end() && !m_content.factions.tierAt(standing(ip->second, f->id)).service;
    }
    if (a.isPlayer != b.isPlayer)
    {
        const Combatant& creature = a.isPlayer ? b : a;
        return creature.faction == FactionDatabase::kNone || m_content.factions.hostileToPlayers(creature.faction);
    }
    return m_content.factions.enemies(a.faction, b.faction);
}

bool GameServer::dueling(net::NetId a, net::NetId b) const
{
    auto ia = m_byEntity.find(a), ib = m_byEntity.find(b);
    if (ia == m_byEntity.end() || ib == m_byEntity.end()) return false;
    auto pa = m_players.find(ia->second);
    return pa != m_players.end() && pa->second.duel.phase == net::DuelPhase::Active && pa->second.duel.opponent == ib->second;
}

// ---- lookups ----------------------------------------------------------------------------------

GameServer::Player* GameServer::playerByName(std::string_view name)
{
    const auto it = m_byAccount.find(persist::foldName(name));
    if (it == m_byAccount.end()) return nullptr;
    const auto p = m_players.find(it->second);
    return p == m_players.end() ? nullptr : &p->second;
}

bool GameServer::socialAllowance(Player& p)
{
    if (p.socialTokens < 0.0) p.socialTokens = kSocialBurst;
    else p.socialTokens = std::min(kSocialBurst, p.socialTokens + (m_now - p.socialAt) / kSocialRefill);
    p.socialAt = m_now;
    return p.socialTokens >= 1.0;
}

GameServer::Party* GameServer::partyOf(const Player& p)
{
    if (!p.party) return nullptr;
    auto it = m_parties.find(p.party);
    return it == m_parties.end() ? nullptr : &it->second;
}

std::vector<GameServer::Player*> GameServer::partyMembersNear(const Player& p, float radius)
{
    std::vector<Player*> out;
    if (!p.party) return out;
    for (auto& [_, o] : m_players)
        if (o.party == p.party && o.clientId != p.clientId && o.realm == p.realm && glm::length(o.sim.state.position - p.sim.state.position) <= radius)
            out.push_back(&o);
    return out;
}

// ---- chat -------------------------------------------------------------------------------------

void GameServer::sendChat(Player& to, net::ChatChannel ch, const std::string& from, const std::string& text, net::NetId fromEntity,
    const std::string& whisperTo)
{
    // Stage 12: a player's company tag rides along (fromEntity names them; system lines have none).
    std::string tag;
    bool gm = false; // Stage 16: a moderator with /gm on
    if (fromEntity)
        if (const Player* sender = playerByEntity(fromEntity))
        {
            if (const persist::CompanyRecord* c = companyOf(sender->account)) tag = c->tag;
            gm = sender->gm;
        }
    m_host.send(to.clientId, net::Channel::Control, net::encode(net::ChatMessage{ch, from, whisperTo, fromEntity, text, tag, gm}), true);
}

void GameServer::handleChat(Player& p, const net::ChatSend& m)
{
    std::string text = net::sanitizeChat(m.text);
    if (text.empty()) return;
    if (const std::string muted = mutedText(p); !muted.empty()) // Stage 16: by a moderator
    {
        systemChat(p, muted);
        return;
    }
    if (m_now < p.mutedUntil)
    {
        systemChat(p, std::format("You're muted for {:.0f} more seconds.", std::ceil(p.mutedUntil - m_now)));
        return;
    }
    std::erase_if(p.chatTimes, [&](double t)
    {
        return m_now - t > kChatWindow;
    });
    if (p.chatTimes.size() >= kChatBurst)
    {
        p.mutedUntil = m_now + kChatMute;
        p.chatTimes.clear();
        systemChat(p, "You're sending messages too fast: muted for 10 seconds.");
        return;
    }
    p.chatTimes.push_back(m_now);

    // Lua may rewrite or drop a message (OnChat, called right away so its answer counts).
    if (m_scripts && m_scripts->handlerCount("OnChat") > 0)
    {
        script::ScriptTable payload{{"player", static_cast<double>(p.id)}, {"channel", std::string(net::nameOf(m.channel))},
            {"text", text}, {"drop", false}};
        m_scripts->dispatch("OnChat", payload);
        if (const bool* drop = std::get_if<bool>(&payload["drop"]); drop && *drop) return;
        if (const auto* t = std::get_if<std::string>(&payload["text"])) text = net::sanitizeChat(*t);
        if (text.empty()) return;
    }

    switch (m.channel)
    {
        case net::ChatChannel::Say:
            for (auto& [_, o] : m_players)
                if (o.realm == p.realm && glm::length(o.sim.state.position - p.sim.state.position) <= kSayRange && !ignoring(o, p.account))
                    sendChat(o, net::ChatChannel::Say, p.name, text, p.id);
            break;
        case net::ChatChannel::Party:
        {
            if (!p.party)
            {
                systemChat(p, "You're not in a party.");
                return;
            }
            for (auto& [_, o] : m_players)
                if (o.party == p.party && !ignoring(o, p.account)) sendChat(o, net::ChatChannel::Party, p.name, text, p.id);
            break;
        }
        case net::ChatChannel::Raid: // Stage 15: everyone in the raid
        {
            const Raid* raid = raidOf(p);
            if (!raid)
            {
                systemChat(p, "You're not in a raid.");
                return;
            }
            for (Player* o : raidMembers(*raid))
                if (!ignoring(*o, p.account)) sendChat(*o, net::ChatChannel::Raid, p.name, text, p.id);
            break;
        }
        case net::ChatChannel::Company:
        {
            const persist::CompanyRecord* c = companyOf(p.account);
            if (!c)
            {
                systemChat(p, "You're not in a company.");
                return;
            }
            for (const auto& mb : c->members)
                if (Player* o = playerByName(mb.account); o && !ignoring(*o, p.account)) sendChat(*o, net::ChatChannel::Company, p.name, text, p.id);
            break;
        }
        case net::ChatChannel::Whisper:
        {
            Player* to = playerByName(m.target);
            if (!to)
            {
                systemChat(p, m.target.empty() ? "Whisper to whom?" : m.target + " is not online.");
                return;
            }
            if (ignoring(*to, p.account))
            {
                systemChat(p, to->name + " isn't accepting whispers.");
                return;
            }
            sendChat(*to, net::ChatChannel::Whisper, p.name, text, p.id, to->name);
            if (to != &p) sendChat(p, net::ChatChannel::Whisper, p.name, text, p.id, to->name);
            to->lastWhisperFrom = p.name;
            break;
        }
        case net::ChatChannel::World:
            for (auto& [_, o] : m_players)
                if (!ignoring(o, p.account)) sendChat(o, net::ChatChannel::World, p.name, text, p.id);
            break;
        case net::ChatChannel::System:
            return; // clients can't send these (the decoder refuses them too)
    }
    BQ_LOG_DEBUG("chat", "[{}] {}: {}", net::nameOf(m.channel), p.name, text);
}

// ---- parties ----------------------------------------------------------------------------------

void GameServer::onSocialJoin(Player& p)
{
    // Stage 12: whoever has this player as a friend hears they're online, and their list updates.
    p.friendsDirty = true;
    p.mailDirty = true;
    p.companyDirty = true;
    for (const auto& [_, box] : m_lootBoxes) // Stage 15: back in time to vote
        if (std::find(box.voters.begin(), box.voters.end(), p.account) != box.voters.end())
        {
            sendGroupLoot(p.account);
            break;
        }
    if (p.cameBack) // Stage 17: it never left, so there is nothing to announce
    {
        for (const auto& [id, party] : m_parties)
            if (std::find(party.members.begin(), party.members.end(), p.account) != party.members.end()) p.party = id;
        return;
    }
    if (m_cfg.communityLoad && !p.account.empty() && !companyOf(p.account)) loadTestJoin(p);
    if (m_cfg.marketLoad && !p.account.empty() && p.gold < 5000) giveGold(p, 5000 - p.gold, "dev"); // Stage 13 milestone 13: gold to buy with
    if (const persist::CompanyRecord* c = companyOf(p.account)) // their roster shows them online
        for (const auto& mb : c->members)
            if (Player* o = playerByName(mb.account); o && o->clientId != p.clientId) o->companyStale = true;
    size_t unread = 0, returned = 0;
    for (const auto& [_, m] : m_mail)
        if (m.to == p.account && !m.read) (m.returned ? returned : unread)++;
    if (unread) systemChat(p, std::format("You have {} unread letter{} at the mailbox.", unread, unread == 1 ? "" : "s"));
    if (returned) systemChat(p, std::format("{} letter{} came back to you unclaimed.", returned, returned == 1 ? "" : "s"));
    for (auto& [_, o] : m_players)
        if (o.clientId != p.clientId && std::find(o.friends.begin(), o.friends.end(), p.account) != o.friends.end())
        {
            systemChat(o, p.name + " is online.");
            o.friendsStale = true;
            m_events.emit(GameEvent::OnFriendOnline, {{"player", static_cast<double>(o.id)}, {"friend", static_cast<double>(p.id)}, {"name", p.name}});
        }
    if (const persist::CompanyRecord* c = companyOf(p.account))
    {
        // Stage 12: the message of the day, and a notice for members (friends heard it already).
        if (!c->motd.empty()) systemChat(p, std::format("<{}> Message of the day: {}", c->tag, c->motd));
        for (const auto& mb : c->members)
            if (Player* o = playerByName(mb.account); o && o->clientId != p.clientId && std::find(o->friends.begin(), o->friends.end(), p.account) == o->friends.end())
                sendChat(*o, net::ChatChannel::Company, {}, p.name + " is online.");
    }
    for (auto& [id, party] : m_parties)
        if (std::find(party.members.begin(), party.members.end(), p.account) != party.members.end())
        {
            p.party = id;
            party.offlineSince.erase(p.account);
            party.restored = false;
            party.names[p.account] = p.name;
            ++party.version;
            for (auto& [_, o] : m_players)
                if (o.party == id && o.clientId != p.clientId) systemChat(o, p.name + " is back.");
            break;
        }
}

void GameServer::endTradeAndDuel(Player& p)
{
    if (p.trade.partner) closeTrade(p, p.name + " left");
    if (p.duel.phase == net::DuelPhase::None) return;
    if (auto it = m_players.find(p.duel.opponent); it != m_players.end()) endDuel(it->second, it->second.name, p.name + " left");
    p.duel = {};
}

void GameServer::onSocialLeave(Player& p)
{
    if (const persist::CompanyRecord* c = companyOf(p.account)) // sent from tickSocial, once they're gone
        for (const auto& mb : c->members)
            if (Player* o = playerByName(mb.account); o && o->clientId != p.clientId) o->companyStale = true;
    for (auto& [_, o] : m_players)
        if (o.clientId != p.clientId && std::find(o.friends.begin(), o.friends.end(), p.account) != o.friends.end())
        {
            systemChat(o, p.name + " has gone offline.");
            o.friendsStale = true; // sent from tickSocial, once they're gone from m_players
        }
    endTradeAndDuel(p);
    if (Party* party = partyOf(p))
    {
        party->offlineSince[p.account] = m_now;
        if (party->leader == p.account)
            for (const auto& acc : party->members)
                if (!party->offlineSince.contains(acc))
                {
                    party->leader = acc;
                    break;
                }
        ++party->version;
    }
}

void GameServer::leaveParty(Player& p, const char* why)
{
    Party* party = partyOf(p);
    p.party = 0;
    p.partySent = ~0u;
    if (!party) return;
    const u32 id = party->id;
    std::erase(party->members, p.account);
    party->offlineSince.erase(p.account);
    for (auto& [_, o] : m_players)
        if (o.party == id) systemChat(o, p.name + " " + why + " the party.");
    // Two people make a party: one left alone disbands it.
    size_t online = 0;
    for (const auto& acc : party->members) online += party->offlineSince.contains(acc) ? 0u : 1u;
    if (party->members.size() <= 1 || online == 0)
    {
        for (auto& [_, o] : m_players)
            if (o.party == id)
            {
                o.party = 0;
                o.partySent = ~0u;
                systemChat(o, "Your party has disbanded.");
            }
        removePartyFromRaid(id); // Stage 15
        m_parties.erase(id);
        return;
    }
    if (party->leader == p.account)
        for (const auto& acc : party->members)
            if (!party->offlineSince.contains(acc))
            {
                party->leader = acc;
                break;
            }
    ++party->version;
}

net::PartyState GameServer::partyStateOf(const Party& party_)
{
    const Party* party = &party_;
    net::PartyState st;
    st.partyId = party->id;
        st.lootMode = party->lootMode;
        const std::string looter = partyLooter(*party);
        for (const auto& acc : party->members)
        {
            net::PartyMember m;
            auto nameIt = party->names.find(acc);
            m.name = nameIt != party->names.end() ? nameIt->second : acc;
            m.leader = party->leader == acc;
            m.looter = party->lootMode == net::LootMode::Group && looter == acc;
            m.online = !party->offlineSince.contains(acc);
            if (const Player* o = m.online ? playerByName(acc) : nullptr)
            {
                m.entity = o->id;
                m.level = static_cast<u8>(std::clamp(o->level, 1, 255));
                m.cls = ItemDatabase::hashId(o->spec.empty() ? o->cls : o->spec);
                m.inDungeon = o->realm != kOverworld;
                if (const Combatant* c = combatantOf(o->id)) m.health = c->healthByte();
            }
            st.members.push_back(std::move(m));
        }
    return st;
}

void GameServer::sendPartyStates()
{
    for (auto& [_, p] : m_players)
    {
        const Party* party = partyOf(p);
        if (!party)
        {
            if (p.partySent != 0) m_host.send(p.clientId, net::Channel::Control, net::encode(net::PartyState{}), true);
            p.partySent = 0;
            continue;
        }
        m_host.send(p.clientId, net::Channel::Control, net::encode(partyStateOf(*party)), true);
        p.partySent = party->version;
    }
}

// ---- duels ------------------------------------------------------------------------------------

void GameServer::endDuel(Player& p, const std::string& winner, const std::string& why)
{
    auto clear = [&](Player& x)
    {
        x.duel = {};
        x.duel.dirty = true;
        // Harmful statuses from the fight go with it.
        if (Combatant* c = combatantOf(x.id)) purgeStatuses(*c, true, "removed");
    };
    Player* other = nullptr;
    if (auto it = m_players.find(p.duel.opponent); it != m_players.end()) other = &it->second;
    const bool wasFight = p.duel.phase == net::DuelPhase::Active || p.duel.phase == net::DuelPhase::Countdown;
    const std::string text = winner.empty() ? "The duel is over: " + why : winner + " wins the duel (" + why + ")";
    if (wasFight)
    {
        systemChat(p, text);
        if (other) systemChat(*other, text);
        m_events.emit(GameEvent::OnDuelEnd, {{"winner", winner}, {"reason", why}, {"a", p.name}, {"b", other ? other->name : std::string()}});
    }
    if (other && other->duel.opponent == p.clientId) clear(*other);
    clear(p);
}

// ---- actions ----------------------------------------------------------------------------------

net::ActionResult GameServer::runSocialAction(Player& p, const net::PlayerAction& a)
{
    switch (a.kind)
    {
        case net::ActionKind::PartyInvite:
        {
            Player* t = playerByName(a.strAt(0));
            if (!t) return fail(a, a.strAt(0) + " is not online");
            if (t == &p) return fail(a, "You can't invite yourself");
            if (t->party) return fail(a, t->name + " is already in a party");
            if (ignoring(*t, p.account)) // Stage 12: as if declined
            {
                systemChat(p, t->name + " declined your invite.");
                return done(a, "Invited " + t->name);
            }
            if (const Party* party = partyOf(p))
            {
                if (party->leader != p.account) return fail(a, "Only the party leader can invite");
                if (party->members.size() >= net::kMaxPartySize) return fail(a, "Your party is full");
            }
            t->partyInviteFrom = p.account;
            t->partyInviteAt = m_now;
            m_host.send(t->clientId, net::Channel::Control, net::encode(net::PartyInvite{p.name}), true);
            return done(a, "Invited " + t->name);
        }
        case net::ActionKind::PartyRespond:
        {
            if (p.partyInviteFrom.empty() || m_now - p.partyInviteAt > kInviteTimeout) return fail(a, "No party invite to answer");
            Player* inviter = playerByName(p.partyInviteFrom);
            p.partyInviteFrom.clear();
            if (!inviter) return fail(a, "They're no longer online");
            if (a.intAt(0) == 0)
            {
                systemChat(*inviter, p.name + " declined your invite.");
                return done(a);
            }
            if (p.party) return fail(a, "Leave your party first");
            Party* party = partyOf(*inviter);
            if (!party)
            {
                const u32 id = m_nextParty++;
                Party np;
                np.id = id;
                np.members = {inviter->account};
                np.names[inviter->account] = inviter->name;
                np.leader = inviter->account;
                party = &m_parties.emplace(id, std::move(np)).first->second;
                inviter->party = id;
            }
            else if (party->leader != inviter->account || party->members.size() >= net::kMaxPartySize)
            {
                return fail(a, "That invite is no longer valid");
            }
            party->members.push_back(p.account);
            party->names[p.account] = p.name;
            ++party->version;
            p.party = party->id;
            for (auto& [_, o] : m_players)
                if (o.party == party->id) systemChat(o, p.name + " joined the party.");
            return done(a);
        }
        case net::ActionKind::PartyLeave:
            if (!p.party) return fail(a, "You're not in a party");
            leaveParty(p, "left");
            return done(a);
        case net::ActionKind::PartyKick:
        case net::ActionKind::PartyPromote:
        {
            Party* party = partyOf(p);
            if (!party) return fail(a, "You're not in a party");
            if (party->leader != p.account) return fail(a, "Only the party leader can do that");
            const std::string key = persist::foldName(a.strAt(0));
            if (key == p.account || std::find(party->members.begin(), party->members.end(), key) == party->members.end())
                return fail(a, a.strAt(0) + " isn't in your party");
            if (a.kind == net::ActionKind::PartyPromote)
            {
                if (party->offlineSince.contains(key)) return fail(a, a.strAt(0) + " is offline");
                party->leader = key;
                ++party->version;
                for (auto& [_, o] : m_players)
                    if (o.party == party->id) systemChat(o, party->names[key] + " now leads the party.");
                return done(a);
            }
            if (Player* t = playerByName(key))
            {
                leaveParty(*t, "was removed from");
            }
            else
            {
                // Kicking someone offline: drop their slot directly.
                const std::string name = party->names[key];
                std::erase(party->members, key);
                party->offlineSince.erase(key);
                ++party->version;
                for (auto& [_, o] : m_players)
                    if (o.party == party->id) systemChat(o, name + " was removed from the party.");
                if (party->members.size() <= 1) leaveParty(p, "left");
            }
            return done(a);
        }
        case net::ActionKind::DuelRequest:
        {
            Player* t = playerByName(a.strAt(0));
            if (!t || t == &p) return fail(a, t ? "You can't duel yourself" : a.strAt(0) + " is not online");
            if (p.realm != kOverworld || t->realm != p.realm) return fail(a, "Duels are only allowed in the open world");
            if (glm::length(t->sim.state.position - p.sim.state.position) > kDuelRequestRange) return fail(a, t->name + " is too far away");
            if (p.duel.phase != net::DuelPhase::None || t->duel.phase != net::DuelPhase::None) return fail(a, "One of you is already in a duel");
            const Combatant* me = combatantOf(p.id);
            const Combatant* them = combatantOf(t->id);
            if (!me || !them || !me->alive() || !them->alive()) return fail(a, "Not while dead");
            if (ignoring(*t, p.account)) // Stage 12: as if declined
            {
                systemChat(p, t->name + " declined the duel.");
                return done(a, "Challenged " + t->name);
            }
            p.duel = {t->clientId, net::DuelPhase::Outgoing, m_now, 0.0, 0.0, {}, true};
            t->duel = {p.clientId, net::DuelPhase::Incoming, m_now, 0.0, 0.0, {}, true};
            systemChat(*t, p.name + " challenges you to a duel.");
            return done(a, "Challenged " + t->name);
        }
        case net::ActionKind::DuelRespond:
        {
            if (p.duel.phase != net::DuelPhase::Incoming) return fail(a, "No duel to answer");
            auto it = m_players.find(p.duel.opponent);
            if (it == m_players.end())
            {
                p.duel = {};
                p.duel.dirty = true;
                return fail(a, "They're no longer online");
            }
            Player& t = it->second;
            if (a.intAt(0) == 0)
            {
                systemChat(t, p.name + " declined the duel.");
                t.duel = {};
                t.duel.dirty = true;
                p.duel = {};
                p.duel.dirty = true;
                return done(a);
            }
            if (t.realm != p.realm || glm::length(t.sim.state.position - p.sim.state.position) > kDuelRequestRange) return fail(a, t.name + " is too far away");
            const glm::vec3 centre = (p.sim.state.position + t.sim.state.position) * 0.5f;
            for (Player* x : {&p, &t})
            {
                x->duel.phase = net::DuelPhase::Countdown;
                x->duel.startsAt = m_now + kDuelCountdown;
                x->duel.endsAt = x->duel.startsAt + kDuelTimeLimit;
                x->duel.centre = centre;
                x->duel.dirty = true;
                systemChat(*x, "Duel in 3 seconds. Stay inside the ring.");
            }
            return done(a);
        }
        case net::ActionKind::DuelForfeit:
        {
            if (p.duel.phase == net::DuelPhase::None) return fail(a, "You're not in a duel");
            auto it = m_players.find(p.duel.opponent);
            if (p.duel.phase == net::DuelPhase::Active || p.duel.phase == net::DuelPhase::Countdown)
                endDuel(p, it != m_players.end() ? it->second.name : std::string(), p.name + " forfeited");
            else
                endDuel(p, {}, "cancelled");
            return done(a);
        }
        default: break;
    }
    return fail(a, "unknown action");
}

// ---- per tick ---------------------------------------------------------------------------------

void GameServer::tickSocial(double now)
{
    for (auto& [_, p] : m_players)
    {
        if ((p.friendsStale || p.companyStale) && now - p.presenceAt >= kPresenceInterval)
        {
            p.friendsDirty |= p.friendsStale;
            p.companyDirty |= p.companyStale;
            p.friendsStale = p.companyStale = false;
            p.presenceAt = now;
        }
        if (p.friendsDirty) sendFriendsState(p);
        if (p.mailDirty) sendMailState(p);
        if (p.respecNpc && !respecNear(p)) // walked away from the Guildmaster's resets (Stage 14)
        {
            p.respecNpc = 0;
            p.characterSent = false;
        }
        if (p.registrar && !registrarNear(p)) // walked away from the charter form
        {
            p.registrar = 0;
            p.companyDirty = true;
        }
        if (p.hallClerk && !hallClerkNear(p)) // walked away from the hall ledger
        {
            p.hallClerk = 0;
            p.hallKey.clear();
            p.companyDirty = true;
        }
        if (p.companyDirty) sendCompanyState(p);
        if (p.companyInvite && now - p.companyInviteAt > 60.0) p.companyInvite = 0;
    }
    tickMarket(now); // Stage 13: listings past their time go back; windows left behind close
    if (now >= m_mailSweepAt) // Stage 12: letters past their time go back, or away
    {
        m_mailSweepAt = now + 60.0;
        sweepMail();
    }
    if (now >= m_rentSweepAt) // Stage 12: company hall rent
    {
        m_rentSweepAt = now + 60.0;
        sweepHallRent(static_cast<i64>(std::time(nullptr)));
    }
    // Invites and duel challenges expire.
    for (auto& [_, p] : m_players)
    {
        if (!p.partyInviteFrom.empty() && now - p.partyInviteAt > kInviteTimeout) p.partyInviteFrom.clear();
        if ((p.duel.phase == net::DuelPhase::Incoming || p.duel.phase == net::DuelPhase::Outgoing) && now - p.duel.requestedAt > kInviteTimeout)
            endDuel(p, {}, "the challenge expired");
    }
    // Disconnected members lose their slot after a while.
    for (auto it = m_parties.begin(); it != m_parties.end();)
    {
        Party& party = it->second;
        for (auto o = party.offlineSince.begin(); o != party.offlineSince.end();)
        {
            if (now - o->second > kOfflinePartyKeep)
            {
                std::erase(party.members, o->first);
                o = party.offlineSince.erase(o);
                ++party.version;
            }
            else
            {
                ++o;
            }
        }
        // Stage 16: a restored party's leader who never came back.
        if (!party.members.empty() && std::find(party.members.begin(), party.members.end(), party.leader) == party.members.end())
        {
            const auto online = std::find_if(party.members.begin(), party.members.end(), [&](const std::string& acc)
            { return !party.offlineSince.contains(acc); });
            party.leader = online != party.members.end() ? *online : party.members.front();
            ++party.version;
        }
        // A party everyone has left disbands once their slots expire (offline members keep theirs
        // for kOfflinePartyKeep, or kRestoredPartyKeep after a restart).
        if (party.members.size() <= 1)
        {
            for (auto& [_, p] : m_players)
                if (p.party == party.id)
                {
                    p.party = 0;
                    systemChat(p, "Your party has disbanded.");
                }
            removePartyFromRaid(party.id); // Stage 15
            it = m_parties.erase(it);
        }
        else
        {
            ++it;
        }
    }
    // Duels: countdown, ring, time limit.
    for (auto& [_, p] : m_players)
    {
        auto& d = p.duel;
        if (d.phase == net::DuelPhase::Countdown && now >= d.startsAt)
        {
            d.phase = net::DuelPhase::Active;
            d.dirty = true;
            systemChat(p, "Fight!");
        }
        if (d.phase == net::DuelPhase::Active || d.phase == net::DuelPhase::Countdown)
        {
            auto it = m_players.find(d.opponent);
            if (it == m_players.end())
            {
                endDuel(p, p.name, "the opponent left");
                continue;
            }
            Player& o = it->second;
            const glm::vec3 off = p.sim.state.position - d.centre;
            if (p.realm != kOverworld || glm::length(glm::vec2(off.x, off.z)) > kDuelRadius) endDuel(p, o.name, p.name + " left the ring");
            else if (now >= d.endsAt) endDuel(p, {}, "time ran out");
        }
    }
    // Party frames: on changes, and twice a second for health.
    static constexpr double kPartyRefresh = 0.5;
    if (now - m_lastPartyRefresh >= kPartyRefresh)
    {
        m_lastPartyRefresh = now;
        for (auto& [_, p] : m_players) p.partySent = ~0u;
    }
    bool any = false;
    for (auto& [_, p] : m_players)
    {
        const Party* party = partyOf(p);
        any |= party ? p.partySent != party->version : p.partySent != 0;
    }
    if (any) sendPartyStates();
    for (auto& [_, p] : m_players)
        if (p.duel.dirty)
        {
            p.duel.dirty = false;
            net::DuelState st;
            st.phase = p.duel.phase;
            if (auto it = m_players.find(p.duel.opponent); it != m_players.end() && st.phase != net::DuelPhase::None)
            {
                st.opponent = it->second.name;
                st.opponentEntity = it->second.id;
            }
            st.centre = p.duel.centre;
            st.radius = kDuelRadius;
            st.timeLeft = static_cast<f32>(std::max(0.0, (st.phase == net::DuelPhase::Countdown ? p.duel.startsAt : p.duel.endsAt) - now));
            m_host.send(p.clientId, net::Channel::Control, net::encode(st), true);
        }
    // Parties and raids are saved whenever they change (Stage 6B, Stage 16).
    if (m_io)
    {
        std::string sig;
        std::vector<persist::SavedParty> rows;
        for (const auto& [id, party] : m_parties)
        {
            persist::SavedParty sp{id, party.leader, {}};
            sig += std::to_string(id) + ":" + party.leader + ":";
            for (const auto& acc : party.members)
            {
                auto it = party.names.find(acc);
                sp.members.emplace_back(acc, it != party.names.end() ? it->second : acc);
                sig += acc + ",";
            }
            sig += ";";
            rows.push_back(std::move(sp));
        }
        std::vector<persist::SavedRaid> raids;
        for (const auto& [id, raid] : m_raids)
        {
            raids.push_back({id, raid.leader, raid.parties, {raid.assistants.begin(), raid.assistants.end()}});
            sig += std::format("raid {}:{}:", id, raid.leader);
            for (const u32 pid : raid.parties) sig += std::to_string(pid) + ",";
            for (const auto& acc : raid.assistants) sig += acc + ",";
        }
        if (sig != m_partiesSaved)
        {
            m_partiesSaved = sig;
            m_io->post([rows = std::move(rows), raids = std::move(raids)](persist::Database& db)
            {
                if (!persist::store::saveParties(db, rows, raids)) BQ_LOG_ERROR("db", "saving parties and raids failed");
            });
        }
    }
}

// ---- friends and ignore (Stage 12) ---------------------------------------------------------------

bool GameServer::ignoring(const Player& who, std::string_view account)
{
    return std::find(who.ignores.begin(), who.ignores.end(), account) != who.ignores.end();
}

std::string GameServer::displayNameOf(std::string_view account) const
{
    if (auto it = m_accounts.find(std::string(account)); it != m_accounts.end() && !it->second.display.empty()) return it->second.display;
    return std::string(account);
}

void GameServer::sendFriendsState(Player& p)
{
    net::FriendsState m;
    for (const auto& acc : p.friends)
    {
        const Player* o = playerByName(acc);
        m.friends.push_back({displayNameOf(acc), o != nullptr, o ? static_cast<u8>(std::clamp(o->level, 1, 255)) : u8{0}});
    }
    for (const auto& acc : p.ignores) m.ignores.push_back(displayNameOf(acc));
    const auto bytes = net::encode(m);
    m_socialBytes += bytes.size(); // milestone 13: the load test reports it
    m_host.send(p.clientId, net::Channel::Control, bytes, true);
    p.friendsDirty = false;
}

net::ActionResult GameServer::runFriendAction(Player& p, const net::PlayerAction& a)
{
    const bool friends = a.kind == net::ActionKind::FriendAdd || a.kind == net::ActionKind::FriendRemove;
    const bool add = a.kind == net::ActionKind::FriendAdd || a.kind == net::ActionKind::IgnoreAdd;
    auto& list = friends ? p.friends : p.ignores;
    const std::string key = persist::foldName(a.strAt(0));
    if (key.empty()) return fail(a, "Whose name?");
    auto it = std::find(list.begin(), list.end(), key);
    if (!add)
    {
        if (it == list.end()) return fail(a, a.strAt(0) + (friends ? " isn't on your friends list" : " isn't ignored"));
        const std::string name = displayNameOf(key);
        list.erase(it);
        p.friendsDirty = true;
        p.saveDirty = true;
        return done(a, friends ? name + " is no longer on your friends list" : "You are no longer ignoring " + name);
    }
    if (key == p.account) return fail(a, friends ? "You can't add yourself" : "You can't ignore yourself");
    if (!m_accounts.contains(key)) return fail(a, "Nobody called " + a.strAt(0) + " plays here");
    const std::string name = displayNameOf(key);
    if (it != list.end()) return fail(a, name + (friends ? " is already your friend" : " is already ignored"));
    if (list.size() >= (friends ? net::kMaxFriends : net::kMaxIgnores))
        return fail(a, std::format("Your {} list is full ({})", friends ? "friends" : "ignore", friends ? net::kMaxFriends : net::kMaxIgnores));
    list.push_back(key);
    std::erase(friends ? p.ignores : p.friends, key); // a friend isn't ignored, and the other way round
    p.friendsDirty = true;
    p.saveDirty = true; // written at the next flush, not only at logout
    if (!friends) return done(a, "You are now ignoring " + name);
    const Player* o = playerByName(key);
    return done(a, name + " is now your friend" + (o ? " (online)" : ""));
}

// ---- who (Stage 12) ------------------------------------------------------------------------------

std::string GameServer::whereIs(const Player& p) const
{
    if (p.realm != kOverworld)
    {
        if (auto it = m_realms.find(p.realm); it != m_realms.end())
            if (const DungeonDef* d = m_content.dungeons.find(it->second->dungeonId)) return d->name;
        return "a dungeon";
    }
    const glm::vec3 pos = p.sim.state.position;
    if (m_generator)
    {
        if (m_generator->placer().towns().enabled())
        {
            const i32 x = floorToInt(pos.x), z = floorToInt(pos.z);
            const i32 r = static_cast<i32>(kWhoTownRange);
            for (const auto& plan : m_generator->placer().towns().plansTouching(x - r, z - r, x + r, z + r))
                if (plan && plan->ok() && glm::length(glm::vec2{pos.x - static_cast<float>(plan->site.centerX), pos.z - static_cast<float>(plan->site.centerZ)}) <= kWhoTownRange)
                    return plan->site.name;
        }
        const int b = m_generator->biomeAt(floorToInt(pos.x), floorToInt(pos.z));
        if (b >= 0 && static_cast<size_t>(b) < m_content.worldgen.biomes.size())
        {
            std::string name = m_content.worldgen.biomes[static_cast<size_t>(b)].name;
            if (!name.empty()) name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
            return name;
        }
    }
    return "the wilds";
}

net::ActionResult GameServer::runWhoQuery(Player& p, const net::PlayerAction& a)
{
    if (m_now - p.whoAt < kWhoInterval) return fail(a, "Wait a moment before asking again");
    p.whoAt = m_now;
    const std::string name = persist::foldName(a.strAt(0));
    const std::string cls = persist::foldName(a.strAt(1));
    const std::string tag = persist::foldName(a.strAt(2)); // Stage 12: a company tag
    const i32 lo = std::max(0, a.intAt(0)), hi = a.intAt(1) > 0 ? a.intAt(1) : 1000;
    std::vector<const Player*> found;
    for (const auto& [_, o] : m_players)
    {
        if (!name.empty() && o.account.find(name) == std::string::npos) continue;
        if (!cls.empty() && persist::foldName(o.cls) != cls)
        {
            const ClassDef* def = m_content.combat.cls(o.cls);
            if (!def || persist::foldName(def->name) != cls) continue;
        }
        if (o.level < lo || o.level > hi) continue;
        if (!tag.empty())
        {
            const persist::CompanyRecord* c = companyOf(o.account);
            if (!c || persist::foldName(c->tag) != tag) continue;
        }
        found.push_back(&o);
    }
    std::sort(found.begin(), found.end(), [](const Player* x, const Player* y)
    { return x->account < y->account; });
    net::WhoList m;
    m.total = static_cast<u16>(std::min<size_t>(found.size(), 65535));
    for (const Player* o : found)
    {
        if (m.rows.size() >= net::kMaxWhoRows) break;
        const persist::CompanyRecord* c = companyOf(o->account);
        m.rows.push_back({o->name, static_cast<u8>(std::clamp(o->level, 1, 255)), o->cls, whereIs(*o), c ? c->tag : std::string()});
    }
    const auto bytes = net::encode(m);
    m_socialBytes += bytes.size(); // milestone 13: the load test reports it
    m_host.send(p.clientId, net::Channel::Control, bytes, true);
    return done(a);
}

} // namespace bq::sim
