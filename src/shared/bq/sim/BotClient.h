#pragma once
// Headless simulated player for load testing (docs/LOAD_TESTING.md). A bot is a real ENet client:
// it does the handshake, sends 60 Hz input commands in 20 Hz batches with redundancy, receives
// snapshots, entity spawns and the chunk stream (decoded and counted, not meshed), exactly like
// the game client. It doesn't predict or render: it steers from the server's authoritative
// position in its snapshots.
//
// Behaviour: "hub" bots wander between random points near a hub (crowd worst case: everyone in
// everyone's area of interest); "explorer" bots walk to far waypoints, streaming new terrain.
// They sometimes sprint or pause, and jump when they stop making progress.
#include "bq/core/Clock.h"
#include "bq/net/ClientConnection.h"
#include "bq/net/QuestMessages.h"
#include "bq/net/SocialMessages.h"
#include "bq/net/GameMessages.h"
#include "bq/net/CombatMessages.h"
#include "bq/net/ItemMessages.h"
#include "bq/net/MapMessages.h"
#include "bq/net/FactionMessages.h"
#include "bq/net/SkillMessages.h"
#include "bq/skills/Skills.h"
#include "bq/net/RealmGate.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace bq::sim
{

class NodeIndex;

struct BotConfig
{
    std::string host = "127.0.0.1";
    u16 port = net::kDefaultPort;
    std::string name = "bot";
    u64 contentHash = 0;
    u8 streamRadius = 6;
    bool hub = true;
    glm::vec2 hubCentre{0.0f};
    float hubRadius = 60.0f;
    float spread = 600.0f;     // explorers roam within this distance of the origin
    glm::vec2 spawn{0.0f};
    u32 seed = 1;
    bool stationary = false; // stand still (gameplay tests drive the bot through actions)
    NodeIndex* nodes = nullptr; // --gather: walk to nearby nodes and gather them (shared index)
    bool combat = false;        // --combat: pick a class, fight the nearest creature (Stage 4 load)
    // --dungeon (Stage 5 load): walk to this portal, step in, fight what comes in the dungeon.
    std::optional<glm::vec3> portal;
    // Account key (ADR-0023). Unset: derived from the name, so a bot keeps its character across
    // reconnects and server restarts.
    std::optional<std::array<u8, net::kAccountKeySize>> accountKey;
    std::string sessionToken; // Stage 16: a Master Server session token (--auth master servers)
};

// The key a bot named `name` uses when BotConfig::accountKey is unset.
std::array<u8, net::kAccountKeySize> botAccountKey(std::string_view name);

struct BotStats
{
    u64 snapshots = 0, entityUpdates = 0, spawns = 0, despawns = 0;
    u64 generateTokens = 0, hashInfos = 0, chunkDatas = 0, badChunks = 0, unloadedColumns = 0, corrections = 0;
    u64 commands = 0, batches = 0;
    u64 inventoryUpdates = 0, actionResults = 0, actionFailures = 0, appearances = 0, blockUpdates = 0;
    u64 gathersStarted = 0, gathersDone = 0, gathersCancelled = 0;
    u64 casts = 0, castsRejected = 0, hitsDealt = 0, hitsTaken = 0, deaths = 0;
    u64 hides = 0; // Stage 14 milestone 12: Rogue bots' hides that went off
    u64 wireSent = 0, wireReceived = 0, datagramsSent = 0, datagramsReceived = 0;
    double connectedSeconds = 0.0;
    // Stage 16 milestone 13, real seconds from start(): the character lobby (a Master Server login
    // checked; -1 = never, or a server without one) and the welcome (-1 = not yet).
    double lobbyAfter = -1.0, welcomeAfter = -1.0;
    size_t maxKnown = 0;
    float distanceWalked = 0.0f;
};

class BotClient
{
public:
    explicit BotClient(BotConfig cfg);
    bool start();
    // Call every frame: services the connection, handles messages, produces input.
    void update(double now);
    void stop();

    net::ConnectionState state() const { return m_conn.state(); }
    bool connected() const { return m_conn.state() == net::ConnectionState::Connected; }
    const std::optional<net::ServerReject>& rejection() const { return m_conn.rejection(); }
    const glm::vec3& position() const { return m_position; }
    net::NetId entityId() const { return m_entityId; }
    size_t knownEntities() const { return m_known.size(); }
    bool knows(net::NetId id) const { return m_known.contains(id); }
    const std::unordered_map<net::NetId, glm::vec3>& entityPositions() const { return m_entityPos; }
    BotStats stats() const; // includes current wire totals
    const BotConfig& config() const { return m_cfg; }

    // Gameplay (Stage 3): send an action; the server's answers are mirrored here.
    u32 sendAction(net::ActionKind kind, std::vector<i32> ints = {}, std::vector<std::string> strs = {});
    std::optional<net::ActionResult> result(u32 requestId) const;
    const Inventory& inventory() const { return m_inventory; }
    bool haveInventory() const { return m_haveInventory; }
    const std::map<std::string, f32>& playerStats() const { return m_playerStats; }
    const net::EntityAppearance* appearanceOf(net::NetId id) const;
    const std::vector<net::BlockUpdate>& blockUpdates() const { return m_blockUpdates; }
    const std::optional<ActionBar>& actionBar() const { return m_actionBar; }
    // Combat (Stage 4).
    const net::SelfVitals& self() const { return m_self; }
    u8 selfFlags() const { return m_selfFlags; }  // our own net::EntityFlag bits in the latest snapshot
    u8 flagsOf(net::NetId id) const;              // another entity's, as last sent (0 = none seen)
    const std::vector<net::CombatEvent>& combatEvents() const { return m_combatEvents; }
    const std::vector<net::CastEvent>& castEvents() const { return m_castEvents; }
    std::optional<net::EntityKind> kindOf(net::NetId id) const;
    std::optional<u32> archetypeOf(net::NetId id) const;
    const std::optional<net::CharacterState>& character() const { return m_character; }
    const net::StatusUpdate* statusesOf(net::NetId id) const;
    // Stage 5 dungeons.
    u32 realm() const { return m_realm; }
    const std::string& dungeonId() const { return m_dungeonId; }
    const std::optional<net::EncounterState>& encounter() const { return m_encounter; }
    const std::optional<net::PortalGroup>& portalGroup() const { return m_portalGroup; }
    const std::vector<std::string>& messages() const { return m_messages; } // ServerMessage texts
    const std::optional<net::GatherProgress>& lastGather() const { return m_lastGather; } // the last harvest that ended (done or cancelled)
    const std::vector<net::CreatureYell>& yells() const { return m_yells; }
    // Stage 6A social and economy.
    void sendChat(net::ChatChannel ch, const std::string& text, const std::string& target = {});
    u32 sendModCommand(const std::string& line); // Stage 16: answered in result()
    u32 banners() const { return m_banners; }    // announcements seen
    const std::vector<net::ChatMessage>& chat() const { return m_chat; }
    const std::optional<net::PartyState>& party() const { return m_party; }
    const std::vector<net::GroupLootBox>& groupLoot() const { return m_groupLoot; } // Stage 15: open group loot boxes
    u32 groupLootUpdates() const { return m_groupLootUpdates; }
    // Stage 15 milestone 7: the raid, the ready check and the target markers this bot sees.
    const std::optional<net::RaidState>& raid() const { return m_raid; }
    const std::optional<net::ReadyCheckState>& readyCheck() const { return m_readyCheck; }
    const std::vector<net::MarkerState::Mark>& markers() const { return m_markers; }
    const std::optional<net::PartyInvite>& partyInvite() const { return m_partyInvite; }
    const std::optional<net::TradeState>& trade() const { return m_trade; }
    const std::optional<net::VendorStock>& vendor() const { return m_vendor; }
    const std::optional<net::MarketState>& market() const { return m_market; } // Stage 13: the last MarketState
    int marketStates() const { return m_marketStates; }                       // milestone 13: how many came
    const std::optional<net::BazaarState>& bazaar() const { return m_bazaar; } // and the last BazaarState
    const std::optional<net::StallShow>& stallShow() const { return m_stallShow; } // the last StallShow (milestone 8)
    const std::optional<net::ConsignState>& consign() const { return m_consign; } // the last ConsignState (milestone 9)
    const std::optional<net::BankState>& bank() const { return m_bank; } // while the bank window is open
    const std::optional<net::CaravanState>& caravan() const { return m_caravan; } // while the travel window is open
    const SkillSet& skills() const { return m_skills; } // total XP per skill (SkillState)
    bool haveSkills() const { return m_haveSkills; }
    const std::set<std::string>& recipes() const { return m_recipes; } // learned from scrolls (RecipeState)
    // Stage 11: standing with a faction (RepState; 0 when never sent).
    i32 standing(const std::string& faction) const
    {
        auto it = m_reputation.find(faction);
        return it == m_reputation.end() ? 0 : it->second;
    }
    bool haveReputation() const { return m_haveReputation; }
    // Stage 15: achievements with progress or done (AchievementState), and the title worn.
    const std::map<std::string, net::AchievementState::Entry>& achievements() const { return m_achievements; }
    const std::string& title() const { return m_title; }
    u32 achievementStates() const { return m_achievementStates; }
    const net::FriendsState& friends() const { return m_friends; } // Stage 12: friends and ignore list
    int friendsStates() const { return m_friendsStates; }
    const net::WhoList& who() const { return m_who; } // the last WhoList
    // Stage 12 mail: send a letter (the answer is result(requestId)), and the last MailState.
    u32 sendMail(net::MailSend m);
    const net::MailState& mail() const { return m_mail; }
    int mailStates() const { return m_mailStates; }
    // Stage 12 companies: the last CompanyState and invite.
    const net::CompanyState& company() const { return m_company; }
    int companyStates() const { return m_companyStates; }
    const std::optional<net::CompanyInvite>& companyInvite() const { return m_companyInvite; }
    const net::CompanyVault& vault() const { return m_vault; } // milestone 10: the open vault (open = false: none)
    int whoLists() const { return m_whoLists; }
    const net::MapView& map() const { return m_map; }                   // Stage 10: explored cells, visited towns, bind point
    const net::DuelState& duel() const { return m_duel; }
    const std::optional<net::WorldTime>& worldTime() const { return m_worldTime; } // the last clock the server sent
    const std::optional<net::QuestLogState>& questLog() const { return m_questLog; }  // docs/QUESTS.md
    const std::optional<net::QuestOffer>& questOffer() const { return m_questOffer; } // the open dialog
    const std::optional<net::DialogueState>& dialogue() const { return m_dialogue; }  // Stage 11: the npc's line and answers
    u64 gold() const { return m_character ? m_character->gold : 0; }
    std::vector<net::NetId> knownCreatures() const;
    std::optional<glm::vec3> positionOf(net::NetId id) const;
    // Walk toward a point (tests; overrides wandering until cleared with nullopt).
    void setGoal(std::optional<glm::vec3> goal) { m_goal = goal; }
    // Buttons held on every command (e.g. kButtonBlock), and a one-command extra (e.g. dodge).
    void setHeldButtons(u8 b) { m_heldButtons = b; }
    void pulseButtons(u8 b) { m_pulseButtons |= b; }
    void setYaw(float yaw) { m_yaw = yaw; }
    u32 lastServerTick() const { return m_lastServerTick; }
    u32 sendCast(const std::string& abilityId, const glm::vec3& origin, const glm::vec3& dir, net::NetId hint = 0);

private:
    void handle(const net::Packet& p);
    void enterRealm(const net::RealmChange& rc);
    void think(double now);
    net::InputCommand makeCommand(double now);
    void pickWaypoint();

    BotConfig m_cfg;
    net::ClientConnection m_conn;
    std::mt19937 m_rng;
    net::NetId m_entityId = 0;
    glm::vec3 m_position{0.0f};
    bool m_havePosition = false;
    std::unordered_set<net::NetId> m_known;

    // Input stream.
    std::vector<net::InputCommand> m_recent; // newest last, for redundancy
    u32 m_nextSeq = 1;
    double m_inputClock = -1.0;
    u32 m_sinceSend = 0;

    // Behaviour.
    glm::vec2 m_waypoint{0.0f};
    bool m_sprint = false;
    double m_pauseUntil = 0.0;
    double m_jumpUntil = 0.0;
    double m_progressCheck = 0.0;
    glm::vec3 m_progressFrom{0.0f};
    int m_stuckCount = 0;
    float m_yaw = 0.0f;

    double m_connectedAt = -1.0;
    Clock::time_point m_startedAt{};
    BotStats m_stats;
    // Gameplay mirror.
    u32 m_nextRequest = 1;
    std::unordered_map<u32, net::ActionResult> m_results;
    Inventory m_inventory;
    bool m_haveInventory = false;
    std::map<std::string, f32> m_playerStats;
    std::unordered_map<net::NetId, net::EntityAppearance> m_appearances;
    std::vector<net::BlockUpdate> m_blockUpdates;
    std::optional<ActionBar> m_actionBar;
    net::SelfVitals m_self;
    u8 m_selfFlags = 0;
    std::unordered_map<net::NetId, u8> m_entityFlags;
    std::vector<net::CombatEvent> m_combatEvents;
    std::vector<net::CastEvent> m_castEvents;
    std::unordered_map<net::NetId, std::pair<net::EntityKind, u32>> m_kinds;
    std::optional<net::CharacterState> m_character;
    std::unordered_map<net::NetId, net::StatusUpdate> m_statuses;
    net::RealmGate m_gate;
    u32 m_realm = 0;
    std::string m_dungeonId;
    std::optional<net::EncounterState> m_encounter;
    std::optional<net::PortalGroup> m_portalGroup;
    std::vector<std::string> m_messages;
    std::vector<net::CreatureYell> m_yells;
    std::vector<net::ChatMessage> m_chat;
    u32 m_banners = 0;
    std::optional<net::PartyState> m_party;
    std::vector<net::GroupLootBox> m_groupLoot;
    u32 m_groupLootUpdates = 0;
    std::optional<net::RaidState> m_raid;
    std::optional<net::ReadyCheckState> m_readyCheck;
    std::vector<net::MarkerState::Mark> m_markers;
    std::optional<net::PartyInvite> m_partyInvite;
    std::optional<net::TradeState> m_trade;
    std::optional<net::VendorStock> m_vendor;
    std::optional<net::MarketState> m_market;
    int m_marketStates = 0;
    std::optional<net::BazaarState> m_bazaar;
    std::optional<net::StallShow> m_stallShow;
    std::optional<net::ConsignState> m_consign;
    std::optional<net::BankState> m_bank;
    std::optional<net::CaravanState> m_caravan;
    SkillSet m_skills;
    bool m_haveSkills = false;
    std::set<std::string> m_recipes;
    std::map<std::string, i32> m_reputation;
    std::map<std::string, net::AchievementState::Entry> m_achievements;
    std::string m_title;
    u32 m_achievementStates = 0;
    net::FriendsState m_friends; // Stage 12: the latest FriendsState
    int m_friendsStates = 0;     // how many arrived
    net::WhoList m_who;
    net::MailState m_mail;
    int m_mailStates = 0;
    net::CompanyState m_company;
    int m_companyStates = 0;
    std::optional<net::CompanyInvite> m_companyInvite;
    net::CompanyVault m_vault;
    int m_whoLists = 0;
    bool m_haveReputation = false;
    net::MapView m_map;
    net::DuelState m_duel;
    std::optional<net::WorldTime> m_worldTime;
    std::optional<net::QuestLogState> m_questLog;
    std::optional<net::QuestOffer> m_questOffer;
    std::optional<net::DialogueState> m_dialogue;
    std::optional<glm::vec3> m_goal;
    u8 m_heldButtons = 0, m_pulseButtons = 0;
    u32 m_lastServerTick = 0;
    u32 m_nextCastSeq = 1;
    std::unordered_map<net::NetId, glm::vec3> m_entityPos;
    std::unordered_map<net::NetId, u8> m_entityState;
    double m_nextCast = 0.0;
    double m_nextHide = 0.0, m_hideUntil = 0.0; // Stage 14: a Rogue bot's next hide, and how long it holds
    u32 m_hideSeq = 0;
    bool m_hideRetry = false;
    bool m_classChosen = false, m_wasDead = false;
    int m_rotation = 0;
    net::NetId m_dodgedWindupOf = 0;
    // --gather behaviour.
    std::optional<glm::ivec3> m_gatherTarget;
    std::optional<net::GatherProgress> m_lastGather;
    bool m_gathering = false;
    double m_gatherTimeout = 0.0, m_nextGatherAt = 5.0;
    void thinkGather(double now);
    bool thinkCombat(double now); // true while it is steering the bot
    u64 m_finalWireSent = 0, m_finalWireReceived = 0, m_finalDgSent = 0, m_finalDgReceived = 0;
};

} // namespace bq::sim
