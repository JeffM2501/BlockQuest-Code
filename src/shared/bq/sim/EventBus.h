#pragma once
// Server Gameplay Event Bus (docs/SCRIPTING.md). Gameplay systems emit structured events during
// the tick; after the simulation step they are dispatched in emission order, first to C++
// subscribers, then to Lua handlers (bq.events.on). Decouples hooks, future quests and world
// events from the systems that produce them.
#include "bq/script/ScriptHost.h"

#include <array>
#include <functional>
#include <string>
#include <vector>

namespace bq::sim
{

enum class GameEvent : u8
{
    OnItemGathered,   // {player, item, count, node, x, y, z}
    OnItemCrafted,    // {player, item, recipe, station, kind}
    // Reserved for later stages (accepted by bq.events.on now, emitted from Stage 4+):
    OnClassLevelUp,   // {player, class, level}                       (Stage 4)
    OnCreatureKilled, // {player, creature, x, y, z}                  (Stage 4; player 0 = no killer)
    OnPOIDiscovered,  // {player, poi, x, z}                            (Stage 5)
    OnDungeonCleared, // {dungeon, instance}                            (Stage 5)
    OnNpcInteracted,
    OnPlayerDied,     // {player, killer, cause ("" or "drowned")}     (Stage 4; cause: water)
    OnAbilityCast,    // {player | creature, ability, target}          (Stage 4)
    OnDungeonEntered, // {player, dungeon, instance}                    (Stage 5)
    OnRoomCleared,    // {dungeon, instance, room}                      (Stage 5)
    OnBossPulled,     // {dungeon, instance, boss}                      (Stage 5)
    OnBossDefeated,   // {dungeon, instance, boss}                      (Stage 5)
    OnChat,           // {player, channel, text, drop}: called at once; may edit text / set drop (Stage 6A)
    OnTrade,          // {a, b, gold_a, gold_b, items_a, items_b}       (Stage 6A)
    OnDuelEnd,        // {winner, reason, a, b} (winner "" = no winner)  (Stage 6A)
    OnQuestAccepted,  // {player, quest}                                 (docs/QUESTS.md)
    OnQuestCompleted, // {player, quest}
    OnSkillXp,        // {player, skill, xp, level}                       (Stage 10; docs/SKILLS.md)
    OnRecipeLearned,  // {player, recipe}                                 (Stage 10; docs/SKILLS.md#known-recipes)
    OnReputationChanged, // {player, faction, standing, delta}            (Stage 11; docs/FACTIONS.md#reputation)
    OnDialogueAction, // {player, npc, creature, dialogue, node, key}     (Stage 11; docs/DIALOGUE.md)
    OnRumorHeard,     // {player, rumor}                                  (Stage 11; docs/DIALOGUE.md#rumors)
    OnQuestFailed,    // {player, quest, why}: out of time, or bq.quests.fail (Stage 11; docs/QUESTS.md#time-limits)
    // Stage 12 (docs/SOCIAL.md#scripting):
    OnMailReceived,   // {player (0 = offline), to, from, subject, gold, items, returned, mail}
    OnCompanyChanged, // {company, name, tag, change, member, by}
    OnFriendOnline,   // {player, friend, name}: told that a friend came online
    // Stage 13 (docs/SOCIAL.md#scripting-the-market):
    OnMarketSale,     // {listing, channel, item, variant, count, gear, price, cut, seller, buyer, buyer_name}
    OnListingExpired, // {listing, channel, item, variant, count, gear, seller}
    // Stamp trigger zones (docs/STAMPS.md, docs/SCRIPTING.md):
    OnTriggerEnter,   // {tag, entity, kind ("player"|"mob"), stamp, x, y, z, instance}
    OnTriggerExit,    // {tag, entity, kind ("player"|"mob"), stamp, x, y, z, instance}
    OnWorldBossKilled, // {player, boss}: once per credited player (Stage 15; docs/COMBAT.md#world-bosses)
    OnFishCaught,     // {player, item ("" for a bottle), rare (0/1), table} (Stage 15; docs/SKILLS.md#fishing)
    OnAchievementEarned, // {player, achievement, points} (Stage 15; docs/ACHIEVEMENTS.md)
    // Stage 15 milestone 12 (docs/COMBAT.md#world-bosses, docs/SOCIAL.md#the-group-loot-box):
    OnWorldBossRisen, // {boss (entity), creature, x, y, z}
    OnWorldBossReset, // {boss, creature}: driven off (nobody in its arena), healed
    OnLootBoxOpened,  // {box, party, creature, items}
    OnLootRolled,     // {box, party, item, winner (0 = offline), winner_name, vote ("need" | "greed" | "pass"), roll (0 = nobody rolled)}
    // Stage 17 milestone 6 (docs/QUESTS.md#first-steps):
    OnItemEquipped,   // {player, gear}: put on, by hand
    OnPlayerBound,    // {player, npc, place}: an innkeeper or priest set where they wake
    OnDummyHit,       // {player, creature}: a blow, shot or spell landed on a training dummy
    Count,
};

const char* nameOf(GameEvent e);
std::vector<std::string> gameEventNames();

class EventBus
{
public:
    using Handler = std::function<void(const script::ScriptTable&)>;

    void emit(GameEvent e, script::ScriptTable payload) { m_queue.push_back({e, std::move(payload)}); }
    void subscribe(GameEvent e, Handler h) { m_subscribers[static_cast<size_t>(e)].push_back(std::move(h)); }
    // Dispatch everything queued (events emitted by handlers go out in the same call, after).
    size_t dispatch(script::ScriptHost* scripts);

    size_t queued() const { return m_queue.size(); }
    u64 dispatched() const { return m_dispatched; }

private:
    struct Queued { GameEvent event; script::ScriptTable payload; };
    std::vector<Queued> m_queue;
    std::array<std::vector<Handler>, static_cast<size_t>(GameEvent::Count)> m_subscribers;
    u64 m_dispatched = 0;
};

} // namespace bq::sim
