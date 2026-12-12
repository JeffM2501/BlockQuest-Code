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

// S->C (reliable): your whole quest log, on joining and whenever it changes.
struct QuestLogState
{
    struct Active
    {
        std::string id;
        std::vector<u16> progress; // per objective (collect objectives: the client counts its bag)
    };
    std::vector<Active> active;
    std::vector<std::string> done;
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
    struct Entry
    {
        std::string quest;
        QuestOfferState state = QuestOfferState::Offer;
    };
    std::vector<Entry> entries;
};

Packet encode(const QuestLogState& m);
Packet encode(const QuestOffer& m);
std::optional<QuestLogState> decodeQuestLogState(std::span<const u8> p);
std::optional<QuestOffer> decodeQuestOffer(std::span<const u8> p);

} // namespace bq::net
