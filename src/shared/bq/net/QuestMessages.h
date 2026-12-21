#pragma once
// Quest messages (protocol v15; docs/QUESTS.md, docs/NETWORK_PROTOCOL.md). Both sides load the
// same quest definitions (the content hash matches), so messages carry quest ids and progress
// only; the client looks up names, text, objectives and rewards itself. Encoders return complete
// packets; decoders return nullopt on any malformed or out-of-range input.
#include "bq/net/GameMessages.h"
#include "bq/net/Protocol.h"

#include <glm/vec3.hpp>

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace bq::net
{

inline constexpr size_t kMaxQuestId = 64;
inline constexpr size_t kMaxQuestsActive = 20;
inline constexpr size_t kMaxQuestsDone = 4096;
inline constexpr size_t kMaxQuestObjectives = 16;
inline constexpr size_t kMaxOfferEntries = 16;
inline constexpr size_t kMaxQuestsHeard = 1024;

// S->C (reliable): your whole quest log, on joining and whenever it changes.
struct QuestLogState
{
    struct Active
    {
        std::string id;
        std::vector<u16> progress; // per objective (collect objectives: the client counts its bag)
        u32 timeLeft = 0;          // v18: seconds left on a timed quest (0 = no limit); the client counts down
        bool hasGiverPos = false;  // world x/z of the NPC or block that gave this quest (for turn-in markers)
        f32 giverX = 0.0f, giverZ = 0.0f;
    };
    std::vector<Active> active;
    std::vector<std::string> done;
    std::vector<std::string> heard; // v18: rumors overheard (<= kMaxQuestsHeard; docs/DIALOGUE.md#rumors)
};

// S->C (reliable): the quest dialog for something you used or talked to, or a quest a kill or an
// item offered. No entries = close the dialog.
enum class QuestOfferState : u8 { Offer = 0, TurnIn = 1, InProgress = 2 };
struct QuestOffer
{
    u8 source = 0;          // QuestSourceKind
    NetId entity = 0;       // npc / creature
    glm::ivec3 cell{0};     // block
    i32 slot = -1;          // item: bag slot
    std::string name;       // who or what is speaking ("Town Guard")
    bool shop = false;      // the npc is also a merchant: the dialog offers Trade
    bool bind = false;      // v17: an innkeeper or priest: the dialog offers Bind here
    std::string boundTo;    // v17, with bind: where the player is bound now ("" = world spawn)
    bool caravan = false;   // v17: a Caravan Master: the dialog offers Travel
    bool heals = false;     // v18: a priest: the dialog offers Heal
    u16 healReadyIn = 0;    // v18, with heals: seconds until this player may be healed again (0 = now)
    bool artificer = false; // v18: an Artificer: the dialog offers Commission (rolled gear for a voucher)
    struct Entry
    {
        std::string quest;
        QuestOfferState state = QuestOfferState::Offer;
    };
    std::vector<Entry> entries;
};

// S->C (reliable), Stage 11 (v18; docs/DIALOGUE.md): what an npc says and what the player can
// answer. Each choice carries its index in the node, which DialogueChoose sends back. entity 0 =
// the conversation is over (close the window).
inline constexpr size_t kMaxDialogueLine = 1024;
inline constexpr size_t kMaxDialogueAnswers = 12;
inline constexpr size_t kMaxDialogueAnswer = 200;
struct DialogueState
{
    NetId entity = 0;
    std::string speaker; // <= 64
    std::string text;    // <= kMaxDialogueLine
    struct Choice
    {
        u8 index = 0;
        std::string text; // <= kMaxDialogueAnswer
    };
    std::vector<Choice> choices; // <= kMaxDialogueAnswers
};

Packet encode(const QuestLogState& m);
Packet encode(const QuestOffer& m);
Packet encode(const DialogueState& m);
std::optional<QuestLogState> decodeQuestLogState(std::span<const u8> p);
std::optional<QuestOffer> decodeQuestOffer(std::span<const u8> p);
std::optional<DialogueState> decodeDialogueState(std::span<const u8> p);

// Achievements (v28, Stage 15 milestone 11; docs/ACHIEVEMENTS.md). Both sides load the same
// achievements data, so entries carry ids. `full` at join (every achievement with progress or
// done), then only the ones that changed; the title worn comes every time.
inline constexpr size_t kMaxAchievementEntries = 1000;
struct AchievementState
{
    bool full = false;
    std::string title; // "" = none, <= 24
    struct Entry
    {
        std::string id;   // <= 64
        u32 progress = 0; // the count, or the value reached
        i64 completed = 0; // unix seconds, 0 = not yet
        friend bool operator==(const Entry&, const Entry&) = default;
    };
    std::vector<Entry> entries;
};
Packet encode(const AchievementState& m);
std::optional<AchievementState> decodeAchievementState(std::span<const u8> p);

} // namespace bq::net
