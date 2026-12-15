// The character window's World Guilds tab (Stage 12 milestone 11; docs/FACTIONS.md#world-guilds):
// each world guild with the player's standing, where its halls are, who works for it, the work it
// gives, and what each standing tier opens, reached ones bright and the rest dim.
#include "ClientApp.h"

#include "bq/game/WorldGuilds.h"
#include "ui/UiHelpers.h"

#include <algorithm>
#include <format>

namespace bq::client
{

void ClientApp::buildGuildsTab(ui::Node& body)
{
    const FactionDatabase& fdb = m_content.factions;
    const auto guilds = fdb.guilds();
    std::string key = "guilds";
    for (const FactionDef* g : guilds)
        if (auto it = m_game.reputation.find(g->id); it != m_game.reputation.end()) key += "|" + g->id + std::to_string(it->second);
    if (!uih::changed(body, key)) return;
    if (guilds.empty())
    {
        body.add(uih::label("No world guilds in this game's data.", "small"));
        return;
    }
    // As on the Reputation tab: Hostile red, Neutral grey, Friendly green, Honored blue, Exalted gold.
    static const ui::Color kTierColors[] = {0xC8403AFF, 0x9A9488FF, 0x46BE50FF, 0x4F8FB8FF, 0xD4AF37FF};
    constexpr ui::Color kDim = 0x7A756CFF;
    const auto& tiers = fdb.tiers();
    auto tierColor = [&](size_t t)
    { return kTierColors[std::min(t * (std::size(kTierColors) - 1) / std::max<size_t>(1, tiers.size() - 1), std::size(kTierColors) - 1)]; };
    body.add(uih::wrapped("Nobody joins a world guild: your standing is your place in it. Work for a guild and fight its foes to rise.", 500, "small"));
    for (const FactionDef* g : guilds)
    {
        const GuildSummary sum = summarizeGuild(m_content, *g);
        auto it = m_game.reputation.find(g->id);
        const i32 s = it == m_game.reputation.end() ? 0 : it->second;
        const size_t t = fdb.tierOf(s);

        auto head = uih::row(10);
        auto name = uih::label(g->name, "bold");
        name->size.x = 170;
        head->add(std::move(name));
        auto tier = uih::label(tiers[t].name, "small", tierColor(t));
        tier->size.x = 70;
        head->add(std::move(tier));
        const i32 lo = tiers[t].from, hi = t + 1 < tiers.size() ? tiers[t + 1].from : fdb.maxStanding();
        const float fill = hi > lo ? static_cast<float>(s - lo) / static_cast<float>(hi - lo) : 1.0f;
        head->add(uih::bar(std::clamp(fill, 0.0f, 1.0f), tierColor(t), t + 1 < tiers.size() ? std::format("{} / {}", s, hi) : std::format("{}", s), {240, 14}));
        body.add(std::move(head));

        if (!g->description.empty()) body.add(uih::wrapped(g->description, 500, "small"));
        body.add(uih::wrapped("Halls: " + g->guild->where, 500, "small"));
        if (!sum.staff.empty())
        {
            std::string staff;
            for (const auto& n : sum.staff) staff += (staff.empty() ? "" : ", ") + n;
            body.add(uih::wrapped("Its people: " + staff, 500, "small"));
        }
        std::string work;
        for (const QuestDef* q : sum.quests) work += (work.empty() ? "" : ", ") + q->name;
        if (sum.bounties > 0) work += std::format("{}{} bounty contract{}", work.empty() ? "" : "; ", sum.bounties, sum.bounties == 1 ? "" : "s");
        if (!work.empty()) body.add(uih::wrapped("Work: " + work, 500, "small"));
        if (std::none_of(sum.unlocks.begin(), sum.unlocks.end(), [](const GuildUnlock& u)
        { return !u.penalty; }))
            body.add(uih::wrapped("No wares or quests need a standing with it yet.", 500, "small"));
        for (const auto& u : sum.unlocks)
        {
            // An opening shows bright once reached; a penalty only while you're down there.
            const bool reached = u.penalty ? t <= static_cast<size_t>(u.tier) : static_cast<size_t>(u.tier) <= t;
            auto line = uih::wrapped(std::format("{}: {}", tiers[static_cast<size_t>(u.tier)].name, u.text), 500, "small");
            line->color = reached ? tierColor(static_cast<size_t>(u.tier)) : kDim;
            body.add(std::move(line));
        }
    }
}

} // namespace bq::client
