#include "bq/sim/EventBus.h"

namespace bq::sim
{

const char* nameOf(GameEvent e)
{
    switch (e)
    {
        case GameEvent::OnItemGathered: return "OnItemGathered";
        case GameEvent::OnItemCrafted: return "OnItemCrafted";
        case GameEvent::OnClassLevelUp: return "OnClassLevelUp";
        case GameEvent::OnCreatureKilled: return "OnCreatureKilled";
        case GameEvent::OnPOIDiscovered: return "OnPOIDiscovered";
        case GameEvent::OnDungeonCleared: return "OnDungeonCleared";
        case GameEvent::OnNpcInteracted: return "OnNpcInteracted";
        case GameEvent::OnPlayerDied: return "OnPlayerDied";
        case GameEvent::OnAbilityCast: return "OnAbilityCast";
        case GameEvent::OnDungeonEntered: return "OnDungeonEntered";
        case GameEvent::OnRoomCleared: return "OnRoomCleared";
        case GameEvent::OnBossPulled: return "OnBossPulled";
        case GameEvent::OnBossDefeated: return "OnBossDefeated";
        case GameEvent::OnChat: return "OnChat";
        case GameEvent::OnTrade: return "OnTrade";
        case GameEvent::OnDuelEnd: return "OnDuelEnd";
        case GameEvent::OnQuestAccepted: return "OnQuestAccepted";
        case GameEvent::OnQuestCompleted: return "OnQuestCompleted";
        case GameEvent::OnSkillXp: return "OnSkillXp";
        case GameEvent::OnRecipeLearned: return "OnRecipeLearned";
        case GameEvent::OnReputationChanged: return "OnReputationChanged";
        case GameEvent::OnDialogueAction: return "OnDialogueAction";
        case GameEvent::OnRumorHeard: return "OnRumorHeard";
        case GameEvent::OnQuestFailed: return "OnQuestFailed";
        case GameEvent::OnMailReceived: return "OnMailReceived";
        case GameEvent::OnCompanyChanged: return "OnCompanyChanged";
        case GameEvent::OnFriendOnline: return "OnFriendOnline";
        case GameEvent::OnMarketSale: return "OnMarketSale";
        case GameEvent::OnListingExpired: return "OnListingExpired";
        case GameEvent::OnTriggerEnter: return "OnTriggerEnter";
        case GameEvent::OnTriggerExit: return "OnTriggerExit";
        case GameEvent::OnWorldBossKilled: return "OnWorldBossKilled";
        case GameEvent::OnFishCaught: return "OnFishCaught";
        case GameEvent::OnAchievementEarned: return "OnAchievementEarned";
        case GameEvent::OnWorldBossRisen: return "OnWorldBossRisen";
        case GameEvent::OnWorldBossReset: return "OnWorldBossReset";
        case GameEvent::OnLootBoxOpened: return "OnLootBoxOpened";
        case GameEvent::OnLootRolled: return "OnLootRolled";
        case GameEvent::OnItemEquipped: return "OnItemEquipped";
        case GameEvent::OnPlayerBound: return "OnPlayerBound";
        case GameEvent::OnDummyHit: return "OnDummyHit";
        case GameEvent::Count: break;
    }
    return "?";
}

std::vector<std::string> gameEventNames()
{
    std::vector<std::string> out;
    for (int i = 0; i < static_cast<int>(GameEvent::Count); ++i) out.emplace_back(nameOf(static_cast<GameEvent>(i)));
    return out;
}

size_t EventBus::dispatch(script::ScriptHost* scripts)
{
    size_t n = 0;
    // Index loop: handlers may emit follow-up events, which are appended and handled in order.
    for (size_t i = 0; i < m_queue.size() && i < 10000; ++i)
    {
        Queued q = m_queue[i];
        for (const auto& h : m_subscribers[static_cast<size_t>(q.event)]) h(q.payload);
        if (scripts) scripts->dispatch(nameOf(q.event), q.payload);
        ++n;
    }
    m_queue.clear();
    m_dispatched += n;
    return n;
}

} // namespace bq::sim
