#include "bq/net/QuestMessages.h"

#include "bq/core/BinaryIO.h"

#include <algorithm>
#include <cstdlib>

namespace bq::net
{

namespace
{

BinaryWriter begin(Packet& p, MessageType t)
{
    BinaryWriter w(p);
    w.u8v(static_cast<u8>(t));
    return w;
}

std::optional<BinaryReader> open(std::span<const u8> packet, MessageType expected)
{
    if (peekType(packet) != expected) return std::nullopt;
    BinaryReader r(packet);
    r.u8v();
    return r;
}

bool finished(const BinaryReader& r) { return r.ok() && r.remaining() == 0; }
bool idOk(const std::string& s) { return !s.empty() && s.size() <= kMaxQuestId; }

} // namespace

Packet encode(const QuestLogState& m)
{
    Packet p;
    auto w = begin(p, MessageType::QuestLogState);
    const size_t na = std::min(m.active.size(), kMaxQuestsActive);
    w.u8v(static_cast<u8>(na));
    for (size_t i = 0; i < na; ++i)
    {
        const auto& a = m.active[i];
        w.str(a.id);
        const size_t no = std::min(a.progress.size(), kMaxQuestObjectives);
        w.u8v(static_cast<u8>(no));
        for (size_t k = 0; k < no; ++k) w.u16v(a.progress[k]);
        w.u32v(a.timeLeft); // v18
        w.u8v(a.hasGiverPos ? 1 : 0);
        if (a.hasGiverPos)
        {
            w.f32v(a.giverX);
            w.f32v(a.giverZ);
        }
    }
    const size_t nd = std::min(m.done.size(), kMaxQuestsDone);
    w.u16v(static_cast<u16>(nd));
    for (size_t i = 0; i < nd; ++i) w.str(m.done[i]);
    const size_t nh = std::min(m.heard.size(), kMaxQuestsHeard); // v18
    w.u16v(static_cast<u16>(nh));
    for (size_t i = 0; i < nh; ++i) w.str(m.heard[i]);
    return p;
}

std::optional<QuestLogState> decodeQuestLogState(std::span<const u8> p)
{
    auto r = open(p, MessageType::QuestLogState);
    if (!r) return std::nullopt;
    QuestLogState m;
    const u8 na = r->u8v();
    if (na > kMaxQuestsActive) return std::nullopt;
    m.active.resize(na);
    for (auto& a : m.active)
    {
        a.id = r->str();
        const u8 no = r->u8v();
        if (!r->ok() || !idOk(a.id) || no > kMaxQuestObjectives) return std::nullopt;
        a.progress.resize(no);
        for (auto& v : a.progress) v = r->u16v();
        a.timeLeft = r->u32v();
        const u8 hasGiver = r->u8v();
        if (hasGiver > 1) return std::nullopt;
        a.hasGiverPos = hasGiver == 1;
        if (a.hasGiverPos)
        {
            a.giverX = r->f32v();
            a.giverZ = r->f32v();
        }
        if (!r->ok() || a.timeLeft > 86400) return std::nullopt;
    }
    const u16 nd = r->u16v();
    if (!r->ok() || nd > kMaxQuestsDone) return std::nullopt;
    m.done.resize(nd);
    for (auto& d : m.done)
    {
        d = r->str();
        if (!r->ok() || !idOk(d)) return std::nullopt;
    }
    const u16 nh = r->u16v();
    if (!r->ok() || nh > kMaxQuestsHeard) return std::nullopt;
    m.heard.resize(nh);
    for (auto& h : m.heard)
    {
        h = r->str();
        if (!r->ok() || !idOk(h)) return std::nullopt;
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

Packet encode(const QuestOffer& m)
{
    Packet p;
    auto w = begin(p, MessageType::QuestOffer);
    w.u8v(m.source);
    w.u16v(m.entity);
    w.i32v(m.cell.x);
    w.i32v(m.cell.y);
    w.i32v(m.cell.z);
    w.i32v(m.slot);
    w.str(m.name.substr(0, 64));
    w.u8v(m.shop ? 1 : 0);
    w.u8v(m.bind ? 1 : 0);
    if (m.bind) w.str(m.boundTo.substr(0, 64));
    w.u8v(m.caravan ? 1 : 0);
    w.u8v(m.heals ? 1 : 0); // v18
    if (m.heals) w.u16v(m.healReadyIn);
    w.u8v(m.artificer ? 1 : 0); // v18
    const size_t n = std::min(m.entries.size(), kMaxOfferEntries);
    w.u8v(static_cast<u8>(n));
    for (size_t i = 0; i < n; ++i)
    {
        w.str(m.entries[i].quest);
        w.u8v(static_cast<u8>(m.entries[i].state));
    }
    return p;
}

std::optional<QuestOffer> decodeQuestOffer(std::span<const u8> p)
{
    auto r = open(p, MessageType::QuestOffer);
    if (!r) return std::nullopt;
    QuestOffer m;
    m.source = r->u8v();
    m.entity = r->u16v();
    m.cell.x = r->i32v();
    m.cell.y = r->i32v();
    m.cell.z = r->i32v();
    m.slot = r->i32v();
    m.name = r->str();
    const u8 shop = r->u8v();
    const u8 bind = r->u8v();
    if (bind == 1) m.boundTo = r->str();
    const u8 caravan = r->u8v();
    const u8 heals = r->u8v();
    if (heals == 1) m.healReadyIn = r->u16v();
    m.heals = heals == 1;
    const u8 artificer = r->u8v();
    m.artificer = artificer == 1;
    const u8 n = r->u8v();
    m.bind = bind == 1;
    m.caravan = caravan == 1;
    if (!r->ok() || m.source > 3 || shop > 1 || bind > 1 || caravan > 1 || heals > 1 || artificer > 1 || m.boundTo.size() > 64 || n > kMaxOfferEntries || m.name.size() > 64 || m.slot < -1 || m.slot > 1000) return std::nullopt;
    m.shop = shop != 0;
    m.entries.resize(n);
    for (auto& e : m.entries)
    {
        e.quest = r->str();
        const u8 st = r->u8v();
        if (!r->ok() || !idOk(e.quest) || st > static_cast<u8>(QuestOfferState::InProgress)) return std::nullopt;
        e.state = static_cast<QuestOfferState>(st);
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

Packet encode(const DialogueState& m)
{
    Packet p;
    auto w = begin(p, MessageType::DialogueState);
    w.u16v(m.entity);
    w.str(m.speaker.substr(0, 64));
    w.str(m.text.substr(0, kMaxDialogueLine));
    const size_t n = std::min(m.choices.size(), kMaxDialogueAnswers);
    w.u8v(static_cast<u8>(n));
    for (size_t i = 0; i < n; ++i)
    {
        w.u8v(m.choices[i].index);
        w.str(m.choices[i].text.substr(0, kMaxDialogueAnswer));
    }
    return p;
}

std::optional<DialogueState> decodeDialogueState(std::span<const u8> p)
{
    auto r = open(p, MessageType::DialogueState);
    if (!r) return std::nullopt;
    DialogueState m;
    m.entity = r->u16v();
    m.speaker = r->str();
    m.text = r->str();
    const u8 n = r->u8v();
    if (!r->ok() || m.speaker.size() > 64 || m.text.size() > kMaxDialogueLine || n > kMaxDialogueAnswers) return std::nullopt;
    m.choices.resize(n);
    for (auto& c : m.choices)
    {
        c.index = r->u8v();
        c.text = r->str();
        if (!r->ok() || c.index >= kMaxDialogueAnswers || c.text.empty() || c.text.size() > kMaxDialogueAnswer) return std::nullopt;
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

Packet encode(const AchievementState& m)
{
    Packet p;
    auto w = begin(p, MessageType::AchievementState);
    w.u8v(m.full ? 1 : 0);
    w.str(m.title.substr(0, 24));
    const size_t n = std::min(m.entries.size(), kMaxAchievementEntries);
    w.u16v(static_cast<u16>(n));
    for (size_t i = 0; i < n; ++i)
    {
        w.str(m.entries[i].id.substr(0, 64));
        w.u32v(m.entries[i].progress);
        w.u64v(static_cast<u64>(m.entries[i].completed));
    }
    return p;
}

std::optional<AchievementState> decodeAchievementState(std::span<const u8> p)
{
    auto r = open(p, MessageType::AchievementState);
    if (!r) return std::nullopt;
    AchievementState m;
    const u8 full = r->u8v();
    m.title = r->str();
    const u16 n = r->u16v();
    if (!r->ok() || full > 1 || m.title.size() > 24 || n > kMaxAchievementEntries) return std::nullopt;
    m.full = full == 1;
    m.entries.resize(n);
    for (auto& e : m.entries)
    {
        e.id = r->str();
        e.progress = r->u32v();
        e.completed = static_cast<i64>(r->u64v());
        if (!r->ok() || e.id.empty() || e.id.size() > 64 || e.completed < 0) return std::nullopt;
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

} // namespace bq::net
