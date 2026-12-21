// Stage 15 milestone 6: party loot modes and the group loot box (docs/SOCIAL.md#loot-modes).
//   Free for all  the killer's party loots the corpse, first come first served (as before).
//   Personal      each member near the kill gets their own roll: a pool on the corpse only they see.
//   Group         only the designated looter loots; gold is split at once among the members near;
//                 the better items go to a loot box that every member near votes on (Need, Greed
//                 or Pass), and the server rolls 1-100 among the Need voters, else the Greed voters.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"
#include "bq/items/ItemData.h"
#include "bq/persist/CharacterStore.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <ctime>
#include <format>

namespace bq::sim
{

namespace
{

constexpr float kGroupLootRange = 60.0f; // members this near a kill share it (and vote on its box)
constexpr u32 kGroupLootMinValue = 25;   // a stack worth this much gold (each) goes to the box

std::string itemNameIn(const ItemDatabase& db, const SlotContent& c)
{
    if (const auto* st = std::get_if<ItemStack>(&c))
        return st->count > 1 ? std::format("{} x {}", st->count, db.displayName(st->item, st->variant)) : db.displayName(st->item, st->variant);
    if (const auto* g = std::get_if<GearInstance>(&c))
    {
        const GearDef* gd = db.gear(g->gear);
        return gd ? gd->name : g->gear;
    }
    return "nothing";
}

const char* voteName(net::LootVote v)
{
    switch (v)
    {
        case net::LootVote::Need: return "Need";
        case net::LootVote::Greed: return "Greed";
        case net::LootVote::Pass: return "Pass";
        case net::LootVote::None: break;
    }
    return "-";
}

} // namespace

void GameServer::debugFillBag(net::NetId player, const std::string& item)
{
    if (Player* p = playerByEntity(player))
        while (p->inv.add({item, {}, 1000}, m_content.items) == 0)
        {
        }
}

std::vector<SlotContent> GameServer::debugMailedItems(std::string_view name) const
{
    std::vector<SlotContent> out;
    const std::string account = persist::foldName(name);
    for (const auto& [_, m] : m_mail)
        if (m.to == account) out.insert(out.end(), m.items.begin(), m.items.end());
    return out;
}

std::string GameServer::lootName(const SlotContent& c) const
{
    return itemNameIn(m_content.items, c);
}

LootPool* GameServer::corpsePool(const Player& p, Creature& cr)
{
    if (cr.personal.empty()) return &cr.loot;
    const auto it = cr.personal.find(p.id);
    return it == cr.personal.end() ? nullptr : &it->second;
}

bool GameServer::groupLootWorthy(const SlotContent& c) const
{
    if (std::holds_alternative<GearInstance>(c)) return true;
    const auto* st = std::get_if<ItemStack>(&c);
    if (!st) return false;
    const StackItemDef* def = m_content.items.item(st->item);
    if (!def) return false; // parts and the like stay common
    return !def->affix.empty() || !def->teaches.empty() || def->value >= kGroupLootMinValue;
}

std::string GameServer::partyLooter(const Party& party) const
{
    if (!party.looter.empty() && std::find(party.members.begin(), party.members.end(), party.looter) != party.members.end() &&
        !party.offlineSince.contains(party.looter))
        return party.looter;
    return party.leader;
}

void GameServer::partyNotice(u32 partyId, const std::string& text)
{
    for (auto& [_, o] : m_players)
        if (o.party == partyId) sendChat(o, net::ChatChannel::Party, "Loot", text);
}

void GameServer::partyLoot(Creature& cr, const LootTable* table, net::NetId credit, u32 realmId, const glm::vec3& at)
{
    Player* killer = playerByEntity(credit);
    Party* party = killer ? partyOf(*killer) : nullptr;
    if (!party || party->lootMode == net::LootMode::FreeForAll) return;
    // The members near the kill, the killer first.
    std::vector<Player*> near{killer};
    for (auto& [_, o] : m_players)
        if (&o != killer && o.party == party->id && o.realm == realmId && glm::length(o.sim.state.position - at) <= kGroupLootRange) near.push_back(&o);
    if (near.size() < 2) return; // alone: as free for all

    if (party->lootMode == net::LootMode::Personal)
    {
        // The killer keeps what was rolled (a rare's unique included); the others roll their own.
        cr.personal[killer->id] = std::move(cr.loot);
        cr.loot = {};
        for (size_t i = 1; i < near.size(); ++i)
            if (table) cr.personal[near[i]->id] = rollLootPool(*table);
        std::erase_if(cr.personal, [](const auto& kv)
        { return kv.second.empty(); });
        return;
    }

    // Group: the looter owns the corpse; gold is split now; the better items go to the box.
    Player* looter = playerByName(partyLooter(*party));
    if (!looter || std::find(near.begin(), near.end(), looter) == near.end()) looter = killer;
    cr.lootOwner = looter->id;
    if (cr.loot.gold > 0)
    {
        const u32 each = cr.loot.gold / static_cast<u32>(near.size());
        const u32 rest = cr.loot.gold - each * static_cast<u32>(near.size());
        for (Player* m : near)
        {
            const u32 share = each + (m == looter ? rest : 0u);
            if (share == 0) continue;
            giveGold(*m, share, "loot");
            message(*m, std::format("Your share of the loot: {} gold", share));
        }
        cr.loot.gold = 0;
    }
    LootBox box;
    for (auto it = cr.loot.items.begin(); it != cr.loot.items.end();)
    {
        if (groupLootWorthy(it->content))
        {
            box.items.push_back({*it, {}});
            box.items.back().item.id = static_cast<u32>(box.items.size());
            it = cr.loot.items.erase(it);
        }
        else ++it;
    }
    if (box.items.empty()) return;
    // Room for a new box: the oldest of this party's closes early (rolled now) when there are too many.
    size_t mine = 0;
    u32 oldest = 0;
    for (const auto& [id, b] : m_lootBoxes)
        if (b.party == party->id && ++mine == 1) oldest = id;
    if (mine >= net::kMaxGroupLootBoxes) resolveGroupLoot(oldest);
    box.id = m_nextLootBox++;
    box.party = party->id;
    box.title = cr.def ? cr.def->name : "Loot";
    box.closesAt = m_now + m_cfg.groupLootSeconds;
    box.looter = looter->account;
    for (Player* m : near) box.voters.push_back(m->account);
    const u32 id = box.id;
    std::string list;
    for (const auto& e : box.items) list += (list.empty() ? "" : ", ") + lootName(e.item.content);
    const size_t count = box.items.size();
    m_lootBoxes[id] = std::move(box);
    partyNotice(party->id, std::format("{} dropped {}: Need, Greed or Pass", m_lootBoxes[id].title, list));
    m_events.emit(GameEvent::OnLootBoxOpened, {{"box", static_cast<double>(id)}, {"party", static_cast<double>(party->id)}, {"creature", cr.def ? cr.def->id : std::string()}, {"items", static_cast<double>(count)}});
    for (const auto& acc : m_lootBoxes[id].voters) sendGroupLoot(acc);
}

net::ActionResult GameServer::runPartyLootAction(Player& p, const net::PlayerAction& a)
{
    auto fail = [&](std::string why)
    { return net::ActionResult{a.requestId, false, std::move(why)}; };
    if (a.kind == net::ActionKind::PartyLootMode)
    {
        Party* party = partyOf(p);
        if (!party) return fail("You're not in a party");
        if (party->leader != p.account) return fail("Only the party leader can do that");
        const i32 mode = a.intAt(0, -1);
        if (mode < 0 || mode > static_cast<i32>(net::LootMode::Group)) return fail("No such loot mode");
        std::string looter;
        if (!a.strAt(0).empty())
        {
            looter = persist::foldName(a.strAt(0));
            if (std::find(party->members.begin(), party->members.end(), looter) == party->members.end()) return fail(a.strAt(0) + " isn't in your party");
        }
        const auto m = static_cast<net::LootMode>(mode);
        const bool modeChanged = m != party->lootMode;
        const bool looterChanged = m == net::LootMode::Group && looter != party->looter;
        party->lootMode = m;
        if (m == net::LootMode::Group) party->looter = looter == party->leader ? std::string() : looter;
        ++party->version;
        if (modeChanged) partyNotice(party->id, std::format("Loot mode: {}", net::nameOf(m)));
        if (looterChanged && m == net::LootMode::Group)
        {
            const std::string who = partyLooter(*party);
            const auto n = party->names.find(who);
            partyNotice(party->id, std::format("{} loots for the group", n != party->names.end() ? n->second : who));
        }
        return {a.requestId, true, {}};
    }
    // LootVote
    const auto it = m_lootBoxes.find(static_cast<u32>(a.intAt(0)));
    if (it == m_lootBoxes.end()) return fail("That loot has been rolled");
    LootBox& box = it->second;
    if (std::find(box.voters.begin(), box.voters.end(), p.account) == box.voters.end()) return fail("You weren't there");
    const i32 vote = a.intAt(2);
    if (vote < static_cast<i32>(net::LootVote::Pass) || vote > static_cast<i32>(net::LootVote::Need)) return fail("Need, Greed or Pass");
    const auto e = std::find_if(box.items.begin(), box.items.end(), [id = static_cast<u32>(a.intAt(1))](const LootBox::Entry& x)
    { return x.item.id == id; });
    if (e == box.items.end()) return fail("No such item");
    e->votes[p.account] = static_cast<net::LootVote>(vote); // a vote may change until the box closes
    // Everyone has voted on everything: roll now.
    bool all = true;
    for (const auto& x : box.items)
        for (const auto& v : box.voters) all = all && x.votes.contains(v);
    const u32 id = box.id;
    if (all) resolveGroupLoot(id);
    else
        for (const auto& acc : box.voters) sendGroupLoot(acc);
    return {a.requestId, true, {}};
}

void GameServer::tickGroupLoot(double now)
{
    std::vector<u32> due;
    for (const auto& [id, box] : m_lootBoxes)
        if (now >= box.closesAt) due.push_back(id);
    for (u32 id : due) resolveGroupLoot(id);
}

void GameServer::resolveGroupLoot(u32 boxId)
{
    const auto it = m_lootBoxes.find(boxId);
    if (it == m_lootBoxes.end()) return;
    LootBox box = std::move(it->second);
    m_lootBoxes.erase(it);
    auto nameOfAccount = [&](const std::string& acc)
    {
        if (const auto p = m_parties.find(box.party); p != m_parties.end())
            if (const auto n = p->second.names.find(acc); n != p->second.names.end()) return n->second;
        return displayNameOf(acc);
    };
    for (auto& e : box.items)
    {
        const std::string what = lootName(e.item.content);
        std::vector<std::string> pool;
        net::LootVote kind = net::LootVote::Need;
        for (net::LootVote k : {net::LootVote::Need, net::LootVote::Greed})
        {
            for (const auto& acc : box.voters) // voter order: the killer first
                if (const auto v = e.votes.find(acc); v != e.votes.end() && v->second == k) pool.push_back(acc);
            if (!pool.empty())
            {
                kind = k;
                break;
            }
        }
        std::string winner;
        u32 best = 0;
        if (pool.empty())
        {
            winner = box.looter;
            partyNotice(box.party, std::format("Everyone passed on {}: it goes to {}", what, nameOfAccount(winner)));
        }
        else
        {
            std::string rolls;
            for (const auto& acc : pool)
            {
                const u32 roll = rollCount(1, 100);
                rolls += std::format("{}{} {}", rolls.empty() ? "" : ", ", nameOfAccount(acc), roll);
                if (roll > best) // ties: the first to roll it
                {
                    best = roll;
                    winner = acc;
                }
            }
            partyNotice(box.party, std::format("{} rolls for {}: {}. {} wins it.", voteName(kind), what, rolls, nameOfAccount(winner)));
        }
        BQ_LOG_INFO("loot", "group loot {}: {} -> {}", box.id, what, winner);
        { // Stage 15 milestone 12: scripts
            std::string itemId;
            if (const auto* st = std::get_if<ItemStack>(&e.item.content)) itemId = st->item;
            else if (const auto* g = std::get_if<GearInstance>(&e.item.content)) itemId = g->gear;
            const Player* w = playerByName(winner);
            m_events.emit(GameEvent::OnLootRolled, {{"box", static_cast<double>(box.id)}, {"party", static_cast<double>(box.party)}, {"item", itemId},
                {"winner", static_cast<double>(w ? w->id : 0)}, {"winner_name", nameOfAccount(winner)},
                {"vote", std::string(pool.empty() ? "pass" : kind == net::LootVote::Need ? "need" : "greed")}, {"roll", static_cast<double>(best)}});
        }
        giveOrMail(winner, std::move(e.item.content), "Group loot: " + what);
    }
    for (const auto& acc : box.voters) sendGroupLoot(acc);
}

void GameServer::sendGroupLoot(const std::string& account)
{
    Player* p = playerByName(account);
    if (!p) return;
    net::GroupLootState st;
    for (const auto& [id, box] : m_lootBoxes)
    {
        if (std::find(box.voters.begin(), box.voters.end(), account) == box.voters.end()) continue;
        net::GroupLootBox b;
        b.id = id;
        b.title = box.title;
        b.timeLeft = static_cast<f32>(std::max(0.0, box.closesAt - m_now));
        b.voters = static_cast<u8>(box.voters.size());
        for (const auto& e : box.items)
        {
            net::GroupLootEntry ge;
            ge.id = e.item.id;
            ge.content = e.item.content;
            if (const auto v = e.votes.find(account); v != e.votes.end()) ge.mine = v->second;
            ge.votes = static_cast<u8>(e.votes.size());
            b.items.push_back(std::move(ge));
        }
        st.boxes.push_back(std::move(b));
    }
    m_host.send(p->clientId, net::Channel::Control, net::encode(st), true);
}

void GameServer::giveOrMail(const std::string& account, SlotContent item, const std::string& subject)
{
    if (Player* p = playerByName(account))
    {
        bool fits = false;
        if (auto* st = std::get_if<ItemStack>(&item))
        {
            const u32 left = p->inv.add(*st, m_content.items);
            fits = left == 0;
            st->count = left;
        }
        else if (const auto* g = std::get_if<GearInstance>(&item))
            fits = p->inv.addGear(*g);
        if (fits)
        {
            message(*p, "You receive: " + subject.substr(subject.find(':') + 2));
            return;
        }
    }
    persist::MailRecord letter;
    letter.id = m_nextMailId++;
    letter.to = account;
    letter.fromName = "Group loot";
    letter.subject = subject;
    letter.body = "Your bag was full, so it came by mail.";
    letter.items.push_back(std::move(item));
    letter.sentAt = static_cast<i64>(std::time(nullptr));
    if (Player* o = playerByName(account)) systemChat(*o, "Your bag is full: " + subject.substr(subject.find(':') + 2) + " is in your mail.");
    const persist::MailRecord sent = letter;
    putMail(std::move(letter));
    mailArrived(sent);
}

} // namespace bq::sim
