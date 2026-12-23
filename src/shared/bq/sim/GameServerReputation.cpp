// GameServer: reputation (Stage 11 milestone 2; docs/FACTIONS.md#reputation). Every character has a
// standing with each faction that tracks reputation (0 = Neutral to start). Killing a creature
// changes the standings its faction's `kill_reputation` names, for everyone who shares the kill;
// quests reward standing too. Crossing into another tier says so. The client gets every standing
// at join and the changed ones after (RepState); character_reputation saves them.
#include "bq/sim/GameServer.h"

#include "bq/net/FactionMessages.h"

#include <algorithm>
#include <format>

namespace bq::sim
{

i32 GameServer::standing(const Player& p, std::string_view faction) const
{
    auto it = p.reputation.standing.find(std::string(faction));
    return it == p.reputation.standing.end() ? 0 : it->second;
}

void GameServer::changeStanding(Player& p, const std::string& faction, i32 delta, bool say)
{
    const FactionDatabase& fdb = m_content.factions;
    const FactionDef* f = fdb.find(faction);
    if (!f || !f->reputation || delta == 0) return;
    const i32 before = standing(p, faction);
    const i32 after = fdb.clampStanding(static_cast<i64>(before) + delta);
    if (after == before) return;
    if (after == 0) p.reputation.standing.erase(faction);
    else p.reputation.standing[faction] = after;
    auto& changed = p.reputation.changed;
    if (std::find(changed.begin(), changed.end(), faction) == changed.end()) changed.push_back(faction);
    p.saveDirty = true;
    const size_t tb = fdb.tierOf(before), ta = fdb.tierOf(after);
    if (ta != tb) message(p, std::format("You are now {} with {}", fdb.tiers()[ta].name, f->name));
    else if (say) message(p, std::format("{} {}{} standing", f->name, after > before ? "+" : "", after - before));
    m_events.emit(GameEvent::OnReputationChanged, {{"player", static_cast<double>(p.id)}, {"faction", faction}, {"standing", static_cast<double>(after)}, {"delta", static_cast<double>(after - before)}});
}

void GameServer::reputationForKill(const std::vector<Player*>& sharers, const CreatureDef& def)
{
    const FactionDef* f = m_content.factions.find(def.faction);
    if (!f) return;
    for (Player* p : sharers)
        for (const auto& [target, delta] : f->killReputation) changeStanding(*p, target, delta, false);
}

std::string GameServer::serviceRefusal(const Player& p, net::NetId npc) const
{
    // Stage 11: staff off shift (docs/TOWNS.md#shifts-and-routines).
    if (auto it = m_staffPost.find(npc); it != m_staffPost.end())
    {
        const ServicePost& post = m_posts[static_cast<size_t>(it->second)];
        if (post.staff[post.onDuty] != npc) return std::format("The {} is off duty. Find the {} shift at the post.", post.def->name, post.onDuty == 0 ? "day" : "night");
    }
    const Combatant* c = combatantOf(npc);
    const FactionDatabase& fdb = m_content.factions;
    const FactionDef* f = c ? fdb.at(c->faction) : nullptr;
    if (!f || !f->reputation) return {};
    const StandingTier& t = fdb.tierAt(standing(p, f->id));
    if (t.service) return {};
    return std::format("They won't deal with you: you are {} with {}", t.name, f->name);
}

double GameServer::discountFor(const Player& p, const std::string& faction) const
{
    const FactionDef* f = m_content.factions.find(faction);
    if (!f || !f->reputation) return 0.0;
    return m_content.factions.tierAt(standing(p, faction)).discount;
}

std::string GameServer::standingBlocker(const Player& p, const std::string& faction, const std::string& tier) const
{
    if (faction.empty() || tier.empty()) return {};
    const FactionDatabase& fdb = m_content.factions;
    if (fdb.reaches(standing(p, faction), tier)) return {};
    const int t = fdb.tierIndex(tier);
    const FactionDef* f = fdb.find(faction);
    return std::format("Requires {} with {}", t >= 0 ? fdb.tiers()[static_cast<size_t>(t)].name : tier, f ? f->name : faction);
}

u32 GameServer::vendorPrice(const Player& p, const VendorDef& vendor, const VendorEntry& e) const
{
    const double base = e.price ? static_cast<double>(e.price) : std::ceil(itemValue(m_content.items, vendorGoods(e)) * static_cast<double>(e.count) * vendor.markup);
    const double off = discountFor(p, vendorFaction(m_content, vendor));
    return std::max<u32>(1, static_cast<u32>(std::ceil(base * (1.0 - off) - 1e-9)));
}

void GameServer::tickReputation()
{
    for (auto& [_, p] : m_players)
    {
        auto& rp = p.reputation;
        if (rp.sent && rp.changed.empty()) continue;
        net::RepState m;
        m.full = !rp.sent;
        if (m.full)
            for (const auto& [faction, s] : rp.standing) m.standings.push_back({faction, s});
        else
            for (const auto& faction : rp.changed) m.standings.push_back({faction, standing(p, faction)});
        if (m.standings.size() > net::kMaxReputation) m.standings.resize(net::kMaxReputation);
        m_host.send(p.clientId, net::Channel::Control, net::encode(m), true);
        rp.sent = true;
        rp.changed.clear();
    }
}

} // namespace bq::sim
