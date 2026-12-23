// Stage 15 milestone 7: raids, ready checks and target markers (docs/SOCIAL.md#raids).
//   Raids         a party leader forms one; its leader or an assistant invites other party
//                 leaders, whose whole party joins. Up to 4 parties (20 players); each keeps its
//                 own members, party chat, loot mode and markers. Raid chat reaches everyone.
//   Ready checks  the party leader (in a raid: the raid leader or an assistant) asks; each member
//                 answers Ready or Not within 30 s.
//   Markers       six symbols over creatures: a raid's (its leader and assistants) and each
//                 party's (its leader). One creature per symbol, one symbol per creature.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"
#include "bq/persist/CharacterStore.h"

#include <algorithm>
#include <format>

namespace bq::sim
{

namespace
{

constexpr double kRaidInviteTimeout = 60.0;
constexpr u64 kRaidKey = 1ull << 32;

} // namespace

u64 GameServer::groupKey(const Player& p) const
{
    if (!p.party) return 0;
    const auto it = m_parties.find(p.party);
    if (it == m_parties.end()) return 0;
    return it->second.raid ? (kRaidKey | it->second.raid) : p.party;
}

GameServer::Raid* GameServer::raidOf(const Player& p)
{
    const Party* party = partyOf(p);
    if (!party || !party->raid) return nullptr;
    const auto it = m_raids.find(party->raid);
    return it == m_raids.end() ? nullptr : &it->second;
}

std::vector<GameServer::Player*> GameServer::raidMembers(const Raid& r)
{
    std::vector<Player*> out;
    for (u32 pid : r.parties)
        if (const auto it = m_parties.find(pid); it != m_parties.end())
            for (const auto& acc : it->second.members)
                if (Player* o = playerByName(acc); o && o->party == pid) out.push_back(o);
    return out;
}

std::string GameServer::raidLeader(Raid& r)
{
    for (u32 pid : r.parties)
        if (const auto it = m_parties.find(pid); it != m_parties.end())
        {
            const auto& m = it->second.members;
            if (std::find(m.begin(), m.end(), r.leader) == m.end()) continue;
            if (!it->second.offlineSince.contains(r.leader))
            {
                r.leaderUntil = 0.0;
                return r.leader;
            }
            // After a restart they get as long as anyone who lost their connection.
            if (r.leaderUntil < 0.0) r.leaderUntil = m_now + kOfflinePartyKeep;
            if (m_now < r.leaderUntil) return r.leader;
        }
    // The leader left or went offline: the first party's leader takes over (one who is online, if any).
    auto next = r.parties.begin();
    for (auto pid = r.parties.begin(); pid != r.parties.end(); ++pid)
        if (const auto it = m_parties.find(*pid); it != m_parties.end() && !it->second.offlineSince.contains(it->second.leader))
        {
            next = pid;
            break;
        }
    if (const auto it = next == r.parties.end() ? m_parties.end() : m_parties.find(*next); it != m_parties.end() && r.leader != it->second.leader)
    {
        r.leader = it->second.leader;
        r.assistants.erase(r.leader);
        m_raidsDirty = true;
    }
    return r.leader;
}

bool GameServer::raidOfficer(const Player& p, Raid& r)
{
    return raidLeader(r) == p.account || r.assistants.contains(p.account);
}

void GameServer::removePartyFromRaid(u32 partyId)
{
    const auto pit = m_parties.find(partyId);
    if (pit == m_parties.end() || !pit->second.raid) return;
    const u32 raidId = pit->second.raid;
    pit->second.raid = 0;
    m_markers.erase(partyId);
    m_readyChecks.erase(partyId);
    m_raidsDirty = true;
    const auto rit = m_raids.find(raidId);
    if (rit == m_raids.end()) return;
    Raid& r = rit->second;
    std::erase(r.parties, partyId);
    for (const auto& acc : pit->second.members) r.assistants.erase(acc);
    for (auto& [_, o] : m_players)
        if (o.party == partyId) systemChat(o, "Your party has left the raid.");
    if (r.parties.size() >= 2)
    {
        const std::string who = displayNameOf(pit->second.leader);
        for (Player* o : raidMembers(r)) systemChat(*o, who + "'s party has left the raid.");
        return;
    }
    // One party left: the raid disbands.
    for (u32 pid : r.parties)
        if (const auto it = m_parties.find(pid); it != m_parties.end())
        {
            it->second.raid = 0;
            for (auto& [_, o] : m_players)
                if (o.party == pid) systemChat(o, "Your raid has disbanded.");
        }
    m_markers.erase(kRaidKey | raidId);
    m_readyChecks.erase(kRaidKey | raidId);
    m_raids.erase(rit);
}

net::ActionResult GameServer::runRaidAction(Player& p, const net::PlayerAction& a)
{
    auto fail = [&](std::string why)
    { return net::ActionResult{a.requestId, false, std::move(why)}; };
    auto ok = [&](std::string msg = {})
    { return net::ActionResult{a.requestId, true, std::move(msg)}; };
    Party* party = partyOf(p);
    Raid* raid = raidOf(p);
    auto formRaid = [&]() -> Raid*
    {
        const u32 id = m_nextRaid++;
        Raid r;
        r.id = id;
        r.parties = {party->id};
        r.leader = p.account;
        party->raid = id;
        m_raidsDirty = true;
        for (auto& [_, o] : m_players)
            if (o.party == party->id) systemChat(o, "Your party is now a raid. " + p.name + " leads it.");
        return &m_raids.emplace(id, std::move(r)).first->second;
    };
    switch (a.kind)
    {
        case net::ActionKind::RaidForm:
            if (!party) return fail("You're not in a party");
            if (raid) return fail("You're already in a raid");
            if (party->leader != p.account) return fail("Only the party leader can do that");
            formRaid();
            return ok();
        case net::ActionKind::RaidInvite:
        {
            if (!party) return fail("You're not in a party");
            if (!raid)
            {
                if (party->leader != p.account) return fail("Only the party leader can do that");
                raid = formRaid();
            }
            if (!raidOfficer(p, *raid)) return fail("Only the raid leader or an assistant can invite");
            Player* t = playerByName(a.strAt(0));
            if (!t) return fail(a.strAt(0) + " is not online");
            const Party* theirs = partyOf(*t);
            if (!theirs || theirs->leader != t->account)
                return fail(t->name + " doesn't lead a party: invite them into one of the raid's parties instead");
            if (theirs->id == party->id || theirs->raid) return fail(t->name + "'s party is already in a raid");
            if (raid->parties.size() >= net::kMaxRaidParties) return fail("The raid is full");
            if (ignoring(*t, p.account)) // as if declined
            {
                systemChat(p, t->name + " declined your raid invite.");
                return ok("Invited " + t->name);
            }
            t->raidInviteFrom = p.account;
            t->raidInviteAt = m_now;
            m_host.send(t->clientId, net::Channel::Control, net::encode(net::PartyInvite{p.name, true}), true);
            return ok("Invited " + t->name + "'s party");
        }
        case net::ActionKind::RaidRespond:
        {
            if (p.raidInviteFrom.empty() || m_now - p.raidInviteAt > kRaidInviteTimeout) return fail("No raid invite to answer");
            Player* inviter = playerByName(p.raidInviteFrom);
            p.raidInviteFrom.clear();
            if (!inviter) return fail("They're no longer online");
            if (a.intAt(0) == 0)
            {
                systemChat(*inviter, p.name + " declined your raid invite.");
                return ok();
            }
            if (!party || party->leader != p.account) return fail("Only a party leader can bring their party into a raid");
            if (raid) return fail("Leave your raid first");
            Raid* theirs = raidOf(*inviter);
            if (!theirs) return fail("That raid has disbanded");
            if (theirs->parties.size() >= net::kMaxRaidParties) return fail("The raid is full");
            theirs->parties.push_back(party->id);
            party->raid = theirs->id;
            m_raidsDirty = true;
            for (Player* o : raidMembers(*theirs)) systemChat(*o, p.name + "'s party has joined the raid.");
            return ok();
        }
        case net::ActionKind::RaidLeave:
            if (!raid) return fail("You're not in a raid");
            if (party->leader != p.account) return fail("Only your party leader can take the party out of the raid");
            removePartyFromRaid(party->id);
            return ok();
        case net::ActionKind::RaidPromote:
        case net::ActionKind::RaidAssist:
        {
            if (!raid) return fail("You're not in a raid");
            if (raidLeader(*raid) != p.account) return fail("Only the raid leader can do that");
            Player* t = playerByName(a.strAt(0));
            Raid* tr = t ? raidOf(*t) : nullptr;
            if (!t || tr != raid) return fail(a.strAt(0) + " isn't in your raid");
            if (t == &p) return fail("That's you");
            if (a.kind == net::ActionKind::RaidPromote)
            {
                raid->leader = t->account;
                raid->assistants.erase(t->account);
                for (Player* o : raidMembers(*raid)) systemChat(*o, t->name + " now leads the raid.");
            }
            else if (a.intAt(0, 1) != 0)
            {
                raid->assistants.insert(t->account);
                for (Player* o : raidMembers(*raid)) systemChat(*o, t->name + " is now a raid assistant.");
            }
            else
            {
                raid->assistants.erase(t->account);
                for (Player* o : raidMembers(*raid)) systemChat(*o, t->name + " is no longer a raid assistant.");
            }
            m_raidsDirty = true;
            return ok();
        }
        case net::ActionKind::ReadyCheck:
        {
            if (!party) return fail("You're not in a party");
            if (raid ? !raidOfficer(p, *raid) : party->leader != p.account)
                return fail(raid ? "Only the raid leader or an assistant can do that" : "Only the party leader can do that");
            const u64 key = groupKey(p);
            if (const auto it = m_readyChecks.find(key); it != m_readyChecks.end() && it->second.doneAt < 0.0) return fail("A ready check is already running");
            ReadyCheck rc;
            rc.party = raid ? 0 : party->id;
            rc.raid = raid ? raid->id : 0;
            rc.from = p.name;
            rc.endsAt = m_now + net::kReadyCheckSeconds;
            std::vector<Player*> who;
            if (raid) who = raidMembers(*raid);
            else
                for (const auto& acc : party->members)
                    if (Player* o = playerByName(acc); o && o->party == party->id) who.push_back(o);
            for (Player* o : who) rc.answers.emplace_back(o->account, o == &p ? net::ReadyAnswer::Ready : net::ReadyAnswer::Waiting);
            m_readyChecks[key] = std::move(rc);
            for (Player* o : who) o->readyCheckOpen = true; // sent this tick (tickRaids)
            return ok();
        }
        case net::ActionKind::ReadyAnswer:
        {
            const auto it = m_readyChecks.find(groupKey(p));
            if (it == m_readyChecks.end() || it->second.doneAt >= 0.0) return fail("No ready check to answer");
            auto ans = std::find_if(it->second.answers.begin(), it->second.answers.end(), [&](const auto& x)
            { return x.first == p.account; });
            if (ans == it->second.answers.end()) return fail("This ready check isn't for you");
            ans->second = a.intAt(0) != 0 ? net::ReadyAnswer::Ready : net::ReadyAnswer::NotReady;
            for (auto& [acc, _] : it->second.answers)
                if (Player* o = playerByName(acc)) o->readyCheckOpen = true;
            return ok();
        }
        case net::ActionKind::SetMarker:
        {
            if (!party) return fail("You're not in a party");
            u64 owner = 0;
            if (raid && raidOfficer(p, *raid)) owner = kRaidKey | raid->id;
            else if (party->leader == p.account) owner = party->id;
            else return fail(raid ? "Only the raid leader, an assistant or a party leader can mark targets" : "Only the party leader can mark targets");
            const auto target = static_cast<net::NetId>(a.intAt(0));
            const i32 mk = a.intAt(1);
            if (mk < 0 || mk > net::kTargetMarkerCount) return fail("No such marker");
            const Combatant* c = combatantOf(target);
            if (!c || c->isPlayer || !c->alive() || c->realm != p.realm) return fail("Mark a living creature");
            auto& marks = m_markers[owner];
            for (auto& e : marks)
                if (e == target) e = 0; // one symbol per creature
            if (mk > 0) marks[static_cast<size_t>(mk)] = target; // and one creature per symbol
            return ok();
        }
        default: break;
    }
    return fail("unknown raid action");
}

void GameServer::tickRaids(double now)
{
    // Ready checks: time up, or everyone has answered.
    for (auto it = m_readyChecks.begin(); it != m_readyChecks.end();)
    {
        ReadyCheck& rc = it->second;
        if (rc.doneAt >= 0.0)
        {
            it = m_readyChecks.erase(it);
            continue;
        }
        const bool all = std::none_of(rc.answers.begin(), rc.answers.end(), [](const auto& x)
        { return x.second == net::ReadyAnswer::Waiting; });
        if (all || now >= rc.endsAt)
        {
            rc.doneAt = now;
            std::string notReady, noAnswer;
            for (const auto& [acc, ans] : rc.answers)
            {
                std::string& list = ans == net::ReadyAnswer::NotReady ? notReady : noAnswer;
                if (ans != net::ReadyAnswer::Ready) list += (list.empty() ? "" : ", ") + displayNameOf(acc);
            }
            std::string summary = "Ready check: ";
            if (notReady.empty() && noAnswer.empty()) summary += "everyone is ready.";
            else
            {
                if (!notReady.empty()) summary += "not ready: " + notReady;
                if (!noAnswer.empty()) summary += std::string(notReady.empty() ? "" : "; ") + "no answer: " + noAnswer;
                summary += ".";
            }
            for (const auto& [acc, _] : rc.answers)
                if (Player* o = playerByName(acc))
                {
                    systemChat(*o, summary);
                    o->readyCheckOpen = true;
                }
        }
        ++it;
    }
    for (auto& [_, p] : m_players)
    {
        if (!p.readyCheckOpen) continue;
        p.readyCheckOpen = false;
        const auto it = m_readyChecks.find(groupKey(p));
        net::ReadyCheckState st;
        if (it != m_readyChecks.end())
        {
            const ReadyCheck& rc = it->second;
            st.from = rc.from;
            st.done = rc.doneAt >= 0.0;
            st.timeLeft = st.done ? 0.0f : static_cast<f32>(std::max(0.0, rc.endsAt - now));
            for (const auto& [acc, ans] : rc.answers) st.answers.push_back({displayNameOf(acc), ans});
        }
        m_host.send(p.clientId, net::Channel::Control, net::encode(st), true);
    }

    // Markers: a creature that died or left loses its symbol.
    for (auto& [_, marks] : m_markers)
        for (auto& e : marks)
            if (e)
                if (const Combatant* c = combatantOf(e); !c || !c->alive()) e = 0;
    for (auto& [_, p] : m_players)
    {
        net::MarkerState st;
        std::vector<net::NetId> seen;
        auto add = [&](u64 key)
        {
            const auto it = m_markers.find(key);
            if (it == m_markers.end()) return;
            for (u8 i = 1; i <= net::kTargetMarkerCount; ++i)
                if (const net::NetId e = it->second[i]; e && std::find(seen.begin(), seen.end(), e) == seen.end())
                {
                    seen.push_back(e);
                    st.marks.push_back({e, static_cast<net::TargetMarker>(i)});
                }
        };
        if (const Party* party = partyOf(p))
        {
            if (party->raid) add(kRaidKey | party->raid); // the raid's first
            add(party->id);
        }
        if (st.marks.size() > net::kTargetMarkerCount) st.marks.resize(net::kTargetMarkerCount);
        const net::Packet pk = net::encode(st);
        const std::string sig = st.marks.empty() ? std::string() : std::string(pk.begin(), pk.end());
        if (sig == p.markersSent) continue;
        p.markersSent = sig;
        m_host.send(p.clientId, net::Channel::Control, pk, true);
    }

    // Raid states: on a change, and health twice a second.
    if (!m_raidsDirty && now < m_raidSendAt) return;
    m_raidsDirty = false;
    m_raidSendAt = now + 0.5;
    for (auto& [_, p] : m_players)
    {
        Raid* raid = raidOf(p);
        if (!raid)
        {
            if (!p.raidSent.empty()) m_host.send(p.clientId, net::Channel::Control, net::encode(net::RaidState{}), true);
            p.raidSent.clear();
            continue;
        }
        net::RaidState st;
        st.raidId = raid->id;
        const std::string leader = raidLeader(*raid);
        st.leader = displayNameOf(leader);
        for (u32 pid : raid->parties)
            if (const auto it = m_parties.find(pid); it != m_parties.end())
            {
                net::PartyState ps = partyStateOf(it->second);
                for (size_t i = 0; i < ps.members.size() && i < it->second.members.size(); ++i)
                    ps.members[i].assistant = raid->assistants.contains(it->second.members[i]);
                st.parties.push_back(std::move(ps));
            }
        const net::Packet pk = net::encode(st);
        std::string sig(pk.begin(), pk.end());
        if (sig == p.raidSent) continue;
        p.raidSent = std::move(sig);
        m_host.send(p.clientId, net::Channel::Control, pk, true);
    }
}

} // namespace bq::sim
