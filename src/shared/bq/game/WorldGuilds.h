#pragma once
// Stage 12 milestone 11 (docs/FACTIONS.md#world-guilds): what the character window's World Guilds
// tab and the tests say about a world guild, worked out from the content itself so it can't drift
// from what the game does: who works for it, the work it gives, and what each standing tier opens.
#include "bq/combat/Factions.h"

#include <string>
#include <vector>

namespace bq
{
struct GameContent;
struct QuestDef;

struct GuildUnlock
{
    int tier = 0;     // index into FactionDatabase::tiers()
    std::string text; // "5% off at the Master Enchanter", "Recipe: Woodsman's Rune at the Master Enchanter"
    bool penalty = false; // what you lose at this tier (and below), not what it opens
};

struct GuildSummary
{
    const FactionDef* faction = nullptr;
    std::vector<std::string> staff;      // the names of the npcs who work for it (their `org`), once each
    std::vector<const QuestDef*> quests; // quests it gives or takes, its npcs' own included (not bounties)
    int bounties = 0;                    // bounty contracts handed in to it
    std::vector<GuildUnlock> unlocks;    // lowest tier first
};

GuildSummary summarizeGuild(const GameContent& content, const FactionDef& guild);

} // namespace bq
