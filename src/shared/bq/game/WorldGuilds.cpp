#include "bq/game/WorldGuilds.h"

#include "bq/game/GameContent.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace bq
{

namespace
{
void addOnce(std::vector<std::string>& v, const std::string& s)
{
    if (std::find(v.begin(), v.end(), s) == v.end()) v.push_back(s);
}
} // namespace

GuildSummary summarizeGuild(const GameContent& content, const FactionDef& guild)
{
    GuildSummary out;
    out.faction = &guild;
    const auto& tiers = content.factions.tiers();
    std::vector<std::string> staffIds;
    for (const auto& c : content.combat.creatures())
        if (c.org == guild.id)
        {
            addOnce(out.staff, c.name);
            staffIds.push_back(c.id);
        }

    auto ours = [&](const QuestSource& s)
    {
        if (s.kind == QuestSourceKind::Org) return s.id == guild.id;
        return s.kind == QuestSourceKind::Npc && std::find(staffIds.begin(), staffIds.end(), s.id) != staffIds.end();
    };
    for (const auto& q : content.quests.quests())
    {
        if (!ours(q.giver) && !(q.turnIn && ours(*q.turnIn))) continue;
        if (q.bounty) ++out.bounties;
        else out.quests.push_back(&q);
    }

    // A tier its staff won't serve at.
    if (!staffIds.empty())
        for (size_t t = 0; t < tiers.size(); ++t)
            if (!tiers[t].service) out.unlocks.push_back({static_cast<int>(t), "Its people won't deal with you", true});

    // Its vendors: prices by tier, and wares locked behind a tier.
    std::vector<std::string> vendorNames, payers;
    for (const auto& v : content.items.vendors())
    {
        if (vendorFaction(content, v) != guild.id) continue;
        addOnce(vendorNames, v.name);
        if (v.standingPays) addOnce(payers, v.name); // Stage 13 milestone 4
        for (const auto& e : v.sells)
            if (const int t = content.factions.tierIndex(e.needsTier); t >= 0)
                out.unlocks.push_back({t, std::format("{} from the {}", e.gear.empty() ? content.items.displayName(e.item, e.variant) : gearName(std::get<GearInstance>(vendorGoods(e)), content.items), v.name)});
    }
    if (!vendorNames.empty())
    {
        std::string who = vendorNames.front();
        for (size_t i = 1; i < vendorNames.size(); ++i) who += (i + 1 == vendorNames.size() ? " and the " : ", the ") + vendorNames[i];
        for (size_t t = 0; t < tiers.size(); ++t)
            if (tiers[t].discount > 0.0 && tiers[t].service)
                out.unlocks.push_back({static_cast<int>(t), std::format("{}% off at the {}", static_cast<int>(std::lround(tiers[t].discount * 100.0)), who)});
    }
    for (const auto& who : payers)
        for (size_t t = 0; t < tiers.size(); ++t)
            if (tiers[t].discount > 0.0 && tiers[t].service)
                out.unlocks.push_back({static_cast<int>(t), std::format("The {} pays {}% of value more for what you sell", who, static_cast<int>(std::lround(tiers[t].discount * 100.0)))});

    // Quests anyone gives that need a standing with it.
    for (const auto& q : content.quests.quests())
        if (q.requiresFaction == guild.id)
            if (const int t = content.factions.tierIndex(q.requiresTier); t >= 0) out.unlocks.push_back({t, "The quest " + q.name});

    std::stable_sort(out.unlocks.begin(), out.unlocks.end(), [](const GuildUnlock& a, const GuildUnlock& b)
    { return a.tier < b.tier; });
    return out;
}

} // namespace bq
