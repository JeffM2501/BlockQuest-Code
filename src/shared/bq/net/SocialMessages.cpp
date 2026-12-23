#include "bq/net/SocialMessages.h"

#include "bq/core/BinaryIO.h"

#include <cmath>
#include <format>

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
bool nameOk(const std::string& s) { return s.size() <= kMaxPlayerNameLength; }
bool finite(f32 v) { return std::isfinite(v) && std::abs(v) < 1e7f; }

void putSide(BinaryWriter& w, const TradeSide& s)
{
    w.u64v(s.gold);
    const size_t n = std::min(s.items.size(), kMaxTradeSlots);
    w.u8v(static_cast<u8>(n));
    for (size_t i = 0; i < n; ++i) writeSlotContent(w, s.items[i]);
    const size_t ns = std::min(s.slots.size(), kMaxTradeSlots);
    w.u8v(static_cast<u8>(ns));
    for (size_t i = 0; i < ns; ++i)
    {
        w.u8v(static_cast<u8>(s.slots[i]));
        w.u16v(static_cast<u16>(std::min<u32>(i < s.counts.size() ? s.counts[i] : 0u, 0xFFFF)));
    }
    w.u8v(s.accepted ? 1 : 0);
}

bool getSide(BinaryReader& r, TradeSide& s)
{
    s.gold = r.u64v();
    const u8 n = r.u8v();
    if (n > kMaxTradeSlots) return false;
    s.items.resize(n);
    for (auto& it : s.items)
        if (!readSlotContent(r, it) || std::holds_alternative<std::monostate>(it)) return false;
    const u8 ns = r.u8v();
    if (ns > kMaxTradeSlots) return false;
    s.slots.resize(ns);
    s.counts.resize(ns);
    for (size_t i = 0; i < ns; ++i)
    {
        s.slots[i] = r.u8v();
        s.counts[i] = r.u16v();
        if (s.slots[i] >= kInventorySlots) return false;
    }
    const u8 acc = r.u8v();
    s.accepted = acc == 1;
    return r.ok() && acc <= 1;
}

} // namespace

const char* nameOf(ChatChannel c)
{
    switch (c)
    {
        case ChatChannel::Say: return "say";
        case ChatChannel::Party: return "party";
        case ChatChannel::Whisper: return "whisper";
        case ChatChannel::World: return "world";
        case ChatChannel::System: return "system";
        case ChatChannel::Company: return "company";
        case ChatChannel::Raid: return "raid";
    }
    return "unknown";
}

std::string sanitizeChat(std::string_view in)
{
    std::string out;
    out.reserve(std::min(in.size(), kMaxChatLength));
    size_t i = 0;
    while (i < in.size())
    {
        const u8 c = static_cast<u8>(in[i]);
        size_t len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 :
            (c >> 4) == 0xE                         ? 3 :
            (c >> 3) == 0x1E                        ? 4 :
                                                      0;
        bool valid = len > 0 && i + len <= in.size();
        u32 cp = len == 1 ? c : len == 2 ? (c & 0x1Fu) :
            len == 3                     ? (c & 0x0Fu) :
                                           (c & 0x07u);
        for (size_t k = 1; valid && k < len; ++k)
        {
            const u8 cc = static_cast<u8>(in[i + k]);
            valid = (cc & 0xC0) == 0x80;
            cp = (cp << 6) | (cc & 0x3Fu);
        }
        // Reject overlong forms, surrogates and out-of-range code points.
        if (valid && ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) || (cp >= 0xD800 && cp <= 0xDFFF)))
            valid = false;
        if (!valid)
        {
            ++i;
            continue;
        }
        const bool control = cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp < 0xA0) || cp == 0x2028 || cp == 0x2029 ||
            (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2066 && cp <= 0x2069); // incl. bidi overrides
        if (!control)
        {
            if (out.size() + len > kMaxChatLength) break;
            out.append(in.substr(i, len));
        }
        else if (cp == '\t' && out.size() < kMaxChatLength)
        {
            out += ' ';
        }
        i += len;
    }
    const size_t a = out.find_first_not_of(' ');
    if (a == std::string::npos) return {};
    const size_t b = out.find_last_not_of(' ');
    return out.substr(a, b - a + 1);
}

// ---- chat -------------------------------------------------------------------------------------

Packet encode(const ChatSend& m)
{
    Packet p;
    auto w = begin(p, MessageType::ChatSend);
    w.u8v(static_cast<u8>(m.channel));
    w.str(m.target.substr(0, kMaxPlayerNameLength));
    w.str(m.text.substr(0, kMaxChatLength * 2));
    return p;
}

std::optional<ChatSend> decodeChatSend(std::span<const u8> p)
{
    auto r = open(p, MessageType::ChatSend);
    if (!r) return std::nullopt;
    ChatSend m;
    const u8 ch = r->u8v();
    m.target = r->str();
    m.text = r->str();
    // Clients can't speak on System; text is sanitized by the server, so allow some slack here.
    if (!finished(*r) || ch > static_cast<u8>(ChatChannel::Raid) || ch == static_cast<u8>(ChatChannel::System) || !nameOk(m.target) || m.text.size() > kMaxChatLength * 2) return std::nullopt;
    m.channel = static_cast<ChatChannel>(ch);
    return m;
}

Packet encode(const ChatMessage& m)
{
    Packet p;
    auto w = begin(p, MessageType::ChatMessage);
    w.u8v(static_cast<u8>(m.channel));
    w.str(m.from.substr(0, kMaxPlayerNameLength * 2));
    w.str(m.to.substr(0, kMaxPlayerNameLength));
    w.u16v(m.fromEntity);
    w.str(m.text.substr(0, 512));
    w.str(m.tag.substr(0, kCompanyTagMax));
    w.u8v(m.gm ? 1 : 0);
    return p;
}

Packet encode(const ModCommand& m)
{
    Packet p;
    auto w = begin(p, MessageType::ModCommand);
    w.u32v(m.requestId);
    w.str(m.line.substr(0, kMaxModCommandLength));
    return p;
}

std::optional<ModCommand> decodeModCommand(std::span<const u8> p)
{
    auto r = open(p, MessageType::ModCommand);
    if (!r) return std::nullopt;
    ModCommand m;
    m.requestId = r->u32v();
    m.line = r->str();
    if (!finished(*r) || m.line.size() > kMaxModCommandLength) return std::nullopt;
    return m;
}

std::optional<ChatMessage> decodeChatMessage(std::span<const u8> p)
{
    auto r = open(p, MessageType::ChatMessage);
    if (!r) return std::nullopt;
    ChatMessage m;
    const u8 ch = r->u8v();
    m.from = r->str();
    m.to = r->str();
    m.fromEntity = r->u16v();
    m.text = r->str();
    m.tag = r->str();
    const u8 gm = r->u8v();
    m.gm = gm == 1;
    if (!finished(*r) || gm > 1 || ch > static_cast<u8>(ChatChannel::Raid) || m.from.size() > kMaxPlayerNameLength * 2 || !nameOk(m.to) ||
        m.text.size() > 512 || m.tag.size() > kCompanyTagMax)
        return std::nullopt;
    m.channel = static_cast<ChatChannel>(ch);
    return m;
}

// ---- parties ----------------------------------------------------------------------------------

const char* nameOf(LootMode m)
{
    switch (m)
    {
        case LootMode::FreeForAll: return "Free for all";
        case LootMode::Personal: return "Personal";
        case LootMode::Group: return "Group";
    }
    return "?";
}

namespace
{

void writeParty(BinaryWriter& w, const PartyState& m)
{
    w.u32v(m.partyId);
    const size_t n = std::min(m.members.size(), kMaxPartySize);
    w.u8v(static_cast<u8>(n));
    for (size_t i = 0; i < n; ++i)
    {
        const auto& mb = m.members[i];
        w.str(mb.name.substr(0, kMaxPlayerNameLength));
        w.u16v(mb.entity);
        w.u8v(static_cast<u8>((mb.online ? 1 : 0) | (mb.leader ? 2 : 0) | (mb.inDungeon ? 4 : 0) | (mb.looter ? 8 : 0) | (mb.assistant ? 16 : 0)));
        w.u8v(mb.level);
        w.u32v(mb.cls);
        w.u8v(mb.health);
    }
    w.u8v(static_cast<u8>(m.lootMode));
}

// Reads what writeParty wrote; false when it's malformed (an empty party has id 0).
bool readParty(BinaryReader& r, PartyState& m)
{
    m.partyId = r.u32v();
    const u8 n = r.u8v();
    if (n > kMaxPartySize) return false;
    m.members.resize(n);
    int leaders = 0;
    for (auto& mb : m.members)
    {
        mb.name = r.str();
        mb.entity = r.u16v();
        const u8 flags = r.u8v();
        mb.online = flags & 1;
        mb.leader = flags & 2;
        mb.inDungeon = flags & 4;
        mb.looter = flags & 8;
        mb.assistant = flags & 16;
        mb.level = r.u8v();
        mb.cls = r.u32v();
        mb.health = r.u8v();
        if (flags > 31 || !nameOk(mb.name) || mb.level == 0) return false;
        leaders += mb.leader ? 1 : 0;
    }
    const u8 mode = r.u8v();
    if (mode > static_cast<u8>(LootMode::Group)) return false;
    m.lootMode = static_cast<LootMode>(mode);
    return r.ok() && (n == 0 || leaders == 1) && (n == 0) == (m.partyId == 0);
}

} // namespace

Packet encode(const PartyState& m)
{
    Packet p;
    auto w = begin(p, MessageType::PartyState);
    writeParty(w, m);
    return p;
}

std::optional<PartyState> decodePartyState(std::span<const u8> p)
{
    auto r = open(p, MessageType::PartyState);
    if (!r) return std::nullopt;
    PartyState m;
    if (!readParty(*r, m) || !finished(*r)) return std::nullopt;
    return m;
}

Packet encode(const PartyInvite& m)
{
    Packet p;
    auto w = begin(p, MessageType::PartyInvite);
    w.str(m.from.substr(0, kMaxPlayerNameLength));
    w.u8v(m.raid ? 1 : 0);
    return p;
}

std::optional<PartyInvite> decodePartyInvite(std::span<const u8> p)
{
    auto r = open(p, MessageType::PartyInvite);
    if (!r) return std::nullopt;
    PartyInvite m;
    m.from = r->str();
    const u8 raid = r->u8v();
    m.raid = raid == 1;
    if (!finished(*r) || raid > 1 || m.from.empty() || !nameOk(m.from)) return std::nullopt;
    return m;
}

// ---- raids, ready checks and markers (v25) ------------------------------------------------------

Packet encode(const RaidState& m)
{
    Packet p;
    auto w = begin(p, MessageType::RaidState);
    w.u32v(m.raidId);
    w.str(m.leader.substr(0, kMaxPlayerNameLength));
    const size_t n = std::min(m.parties.size(), kMaxRaidParties);
    w.u8v(static_cast<u8>(n));
    for (size_t i = 0; i < n; ++i) writeParty(w, m.parties[i]);
    return p;
}

std::optional<RaidState> decodeRaidState(std::span<const u8> p)
{
    auto r = open(p, MessageType::RaidState);
    if (!r) return std::nullopt;
    RaidState m;
    m.raidId = r->u32v();
    m.leader = r->str();
    const u8 n = r->u8v();
    if (n > kMaxRaidParties || (n == 0) != (m.raidId == 0) || !nameOk(m.leader)) return std::nullopt;
    m.parties.resize(n);
    for (auto& party : m.parties)
        if (!readParty(*r, party) || party.partyId == 0) return std::nullopt;
    if (!finished(*r)) return std::nullopt;
    return m;
}

Packet encode(const ReadyCheckState& m)
{
    Packet p;
    auto w = begin(p, MessageType::ReadyCheckState);
    w.str(m.from.substr(0, kMaxPlayerNameLength));
    w.f32v(m.timeLeft);
    w.u8v(m.done ? 1 : 0);
    const size_t n = std::min(m.answers.size(), kMaxRaidSize);
    w.u8v(static_cast<u8>(n));
    for (size_t i = 0; i < n; ++i)
    {
        w.str(m.answers[i].name.substr(0, kMaxPlayerNameLength));
        w.u8v(static_cast<u8>(m.answers[i].answer));
    }
    return p;
}

std::optional<ReadyCheckState> decodeReadyCheckState(std::span<const u8> p)
{
    auto r = open(p, MessageType::ReadyCheckState);
    if (!r) return std::nullopt;
    ReadyCheckState m;
    m.from = r->str();
    m.timeLeft = r->f32v();
    const u8 done = r->u8v();
    m.done = done == 1;
    const u8 n = r->u8v();
    if (done > 1 || n > kMaxRaidSize || !nameOk(m.from)) return std::nullopt;
    m.answers.resize(n);
    for (auto& a : m.answers)
    {
        a.name = r->str();
        const u8 v = r->u8v();
        if (v > static_cast<u8>(ReadyAnswer::NotReady) || !nameOk(a.name) || a.name.empty()) return std::nullopt;
        a.answer = static_cast<ReadyAnswer>(v);
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

const char* nameOf(TargetMarker m)
{
    switch (m)
    {
        case TargetMarker::None: return "none";
        case TargetMarker::Skull: return "skull";
        case TargetMarker::Cross: return "cross";
        case TargetMarker::Star: return "star";
        case TargetMarker::Moon: return "moon";
        case TargetMarker::Square: return "square";
        case TargetMarker::Diamond: return "diamond";
    }
    return "none";
}

std::optional<TargetMarker> targetMarkerFromString(std::string_view s)
{
    for (u8 i = 0; i <= kTargetMarkerCount; ++i)
        if (s == nameOf(static_cast<TargetMarker>(i))) return static_cast<TargetMarker>(i);
    if (s == "clear") return TargetMarker::None;
    return std::nullopt;
}

Packet encode(const MarkerState& m)
{
    Packet p;
    auto w = begin(p, MessageType::MarkerState);
    const size_t n = std::min<size_t>(m.marks.size(), kTargetMarkerCount);
    w.u8v(static_cast<u8>(n));
    for (size_t i = 0; i < n; ++i)
    {
        w.u16v(m.marks[i].entity);
        w.u8v(static_cast<u8>(m.marks[i].marker));
    }
    return p;
}

std::optional<MarkerState> decodeMarkerState(std::span<const u8> p)
{
    auto r = open(p, MessageType::MarkerState);
    if (!r) return std::nullopt;
    MarkerState m;
    const u8 n = r->u8v();
    if (n > kTargetMarkerCount) return std::nullopt;
    m.marks.resize(n);
    for (auto& mk : m.marks)
    {
        mk.entity = r->u16v();
        const u8 v = r->u8v();
        if (v == 0 || v > kTargetMarkerCount || mk.entity == 0) return std::nullopt;
        mk.marker = static_cast<TargetMarker>(v);
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

// ---- trade ------------------------------------------------------------------------------------

Packet encode(const TradeState& m)
{
    Packet p;
    auto w = begin(p, MessageType::TradeState);
    w.u8v(static_cast<u8>(m.phase));
    w.str(m.partner.substr(0, kMaxPlayerNameLength));
    putSide(w, m.mine);
    putSide(w, m.theirs);
    w.str(m.message.substr(0, 128));
    return p;
}

std::optional<TradeState> decodeTradeState(std::span<const u8> p)
{
    auto r = open(p, MessageType::TradeState);
    if (!r) return std::nullopt;
    TradeState m;
    const u8 phase = r->u8v();
    m.partner = r->str();
    if (!getSide(*r, m.mine) || !getSide(*r, m.theirs)) return std::nullopt;
    m.message = r->str();
    if (!finished(*r) || phase > static_cast<u8>(TradePhase::Open) || !nameOk(m.partner) || m.message.size() > 128) return std::nullopt;
    m.phase = static_cast<TradePhase>(phase);
    return m;
}

// ---- vendors ----------------------------------------------------------------------------------

Packet encode(const VendorStock& m)
{
    Packet p;
    auto w = begin(p, MessageType::VendorStock);
    w.u16v(m.vendor);
    w.str(m.name.substr(0, 64));
    const size_t n = std::min(m.items.size(), kMaxVendorItems);
    w.u8v(static_cast<u8>(n));
    for (size_t i = 0; i < n; ++i)
    {
        writeSlotContent(w, m.items[i].item);
        w.u32v(m.items[i].price);
        w.i32v(m.items[i].stock);
        w.str(m.items[i].locked.substr(0, 96)); // v18
    }
    const size_t nb = std::min(m.buyback.size(), kMaxBuyback);
    w.u8v(static_cast<u8>(nb));
    for (size_t i = 0; i < nb; ++i)
    {
        writeSlotContent(w, m.buyback[i].item);
        w.u32v(m.buyback[i].price);
    }
    const size_t nc = std::min<size_t>(m.buys.size(), 16);
    w.u8v(static_cast<u8>(nc));
    for (size_t i = 0; i < nc; ++i) w.str(m.buys[i].substr(0, 32));
    w.f32v(m.sellRate);
    w.f32v(m.repairRate); // v16
    w.u8v(std::min<u8>(m.discount, 50)); // v18
    const size_t np = std::min<size_t>(m.prefers.size(), 16); // v20
    w.u8v(static_cast<u8>(np));
    for (size_t i = 0; i < np; ++i) w.str(m.prefers[i].substr(0, 32));
    w.f32v(m.preferRate);
    w.f32v(m.bulkRate); // v20: the wholesaler
    w.u16v(m.bulkPer);
    w.f32v(m.bulkStep);
    w.f32v(m.bulkMost);
    w.u8v(std::min<u8>(m.payBonus, 50)); // v20: the Artificer
    return p;
}

std::optional<VendorStock> decodeVendorStock(std::span<const u8> p)
{
    auto r = open(p, MessageType::VendorStock);
    if (!r) return std::nullopt;
    VendorStock m;
    m.vendor = r->u16v();
    m.name = r->str();
    const u8 n = r->u8v();
    if (n > kMaxVendorItems) return std::nullopt;
    m.items.resize(n);
    for (auto& it : m.items)
    {
        if (!readSlotContent(*r, it.item) || std::holds_alternative<std::monostate>(it.item)) return std::nullopt;
        it.price = r->u32v();
        it.stock = r->i32v();
        it.locked = r->str();
        if (it.stock < -1 || it.locked.size() > 96) return std::nullopt;
    }
    const u8 nb = r->u8v();
    if (nb > kMaxBuyback) return std::nullopt;
    m.buyback.resize(nb);
    for (auto& b : m.buyback)
    {
        if (!readSlotContent(*r, b.item) || std::holds_alternative<std::monostate>(b.item)) return std::nullopt;
        b.price = r->u32v();
    }
    const u8 nc = r->u8v();
    if (nc > 16) return std::nullopt;
    m.buys.resize(nc);
    for (auto& c : m.buys)
    {
        c = r->str();
        if (c.size() > 32) return std::nullopt;
    }
    m.sellRate = r->f32v();
    m.repairRate = r->f32v();
    m.discount = r->u8v();
    if (m.discount > 50) return std::nullopt;
    const u8 np = r->u8v();
    if (np > 16) return std::nullopt;
    m.prefers.resize(np);
    for (auto& k : m.prefers)
    {
        k = r->str();
        if (k.size() > 32) return std::nullopt;
    }
    m.preferRate = r->f32v();
    if (!finite(m.preferRate) || m.preferRate < 0.0f || m.preferRate > 1.0f) return std::nullopt;
    m.bulkRate = r->f32v();
    m.bulkPer = r->u16v();
    m.bulkStep = r->f32v();
    m.bulkMost = r->f32v();
    for (const f32 f : {m.bulkRate, m.bulkStep, m.bulkMost})
        if (!finite(f) || f < 0.0f || f > 1.0f) return std::nullopt;
    if (m.bulkPer > 1000) return std::nullopt;
    m.payBonus = r->u8v();
    if (m.payBonus > 50) return std::nullopt;
    if (!finished(*r) || m.name.size() > 64 || !finite(m.sellRate) || m.sellRate < 0.0f || m.sellRate > 1.0f || !finite(m.repairRate) ||
        m.repairRate < 0.0f || m.repairRate > 10.0f)
        return std::nullopt;
    return m;
}

// ---- duels ------------------------------------------------------------------------------------

Packet encode(const DuelState& m)
{
    Packet p;
    auto w = begin(p, MessageType::DuelState);
    w.u8v(static_cast<u8>(m.phase));
    w.str(m.opponent.substr(0, kMaxPlayerNameLength));
    w.u16v(m.opponentEntity);
    w.f32v(m.centre.x);
    w.f32v(m.centre.y);
    w.f32v(m.centre.z);
    w.f32v(m.radius);
    w.f32v(m.timeLeft);
    return p;
}

std::optional<DuelState> decodeDuelState(std::span<const u8> p)
{
    auto r = open(p, MessageType::DuelState);
    if (!r) return std::nullopt;
    DuelState m;
    const u8 phase = r->u8v();
    m.opponent = r->str();
    m.opponentEntity = r->u16v();
    m.centre.x = r->f32v();
    m.centre.y = r->f32v();
    m.centre.z = r->f32v();
    m.radius = r->f32v();
    m.timeLeft = r->f32v();
    if (!finished(*r) || phase > static_cast<u8>(DuelPhase::Active) || !nameOk(m.opponent) || !finite(m.centre.x) || !finite(m.centre.y) ||
        !finite(m.centre.z) || !finite(m.radius) || !finite(m.timeLeft) || m.radius < 0.0f)
        return std::nullopt;
    m.phase = static_cast<DuelPhase>(phase);
    return m;
}

// ---- world time -------------------------------------------------------------------------------

Packet encode(const WorldTime& m)
{
    Packet p;
    auto w = begin(p, MessageType::WorldTime);
    w.f32v(m.hour);
    w.f32v(m.dayMinutes);
    return p;
}

std::optional<WorldTime> decodeWorldTime(std::span<const u8> p)
{
    auto r = open(p, MessageType::WorldTime);
    if (!r) return std::nullopt;
    WorldTime m;
    m.hour = r->f32v();
    m.dayMinutes = r->f32v();
    if (!finished(*r) || !finite(m.hour) || !finite(m.dayMinutes) || m.hour < 0.0f || m.hour >= 24.0f || m.dayMinutes < 0.0f || m.dayMinutes > 1440.0f)
        return std::nullopt;
    return m;
}

Packet encode(const FriendsState& m)
{
    Packet p;
    auto w = begin(p, MessageType::FriendsState);
    const size_t nf = std::min(m.friends.size(), kMaxFriends);
    w.u8v(static_cast<u8>(nf));
    for (size_t i = 0; i < nf; ++i)
    {
        w.str(m.friends[i].name.substr(0, kMaxPlayerNameLength));
        w.u8v(m.friends[i].online ? 1 : 0);
        w.u8v(m.friends[i].online ? m.friends[i].level : 0);
    }
    const size_t ni = std::min(m.ignores.size(), kMaxIgnores);
    w.u8v(static_cast<u8>(ni));
    for (size_t i = 0; i < ni; ++i) w.str(m.ignores[i].substr(0, kMaxPlayerNameLength));
    return p;
}

std::optional<FriendsState> decodeFriendsState(std::span<const u8> p)
{
    auto r = open(p, MessageType::FriendsState);
    if (!r) return std::nullopt;
    FriendsState m;
    const u8 nf = r->u8v();
    if (nf > kMaxFriends) return std::nullopt;
    m.friends.resize(nf);
    for (auto& f : m.friends)
    {
        f.name = r->str();
        const u8 online = r->u8v();
        f.level = r->u8v();
        if (!r->ok() || online > 1 || f.name.empty() || !nameOk(f.name) || (online == 0) != (f.level == 0)) return std::nullopt;
        f.online = online == 1;
    }
    const u8 ni = r->u8v();
    if (ni > kMaxIgnores) return std::nullopt;
    m.ignores.resize(ni);
    for (auto& n : m.ignores)
    {
        n = r->str();
        if (!r->ok() || n.empty() || !nameOk(n)) return std::nullopt;
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

Packet encode(const WhoList& m)
{
    Packet p;
    auto w = begin(p, MessageType::WhoList);
    const size_t n = std::min(m.rows.size(), kMaxWhoRows);
    w.u16v(std::max<u16>(m.total, static_cast<u16>(n)));
    w.u8v(static_cast<u8>(n));
    for (size_t i = 0; i < n; ++i)
    {
        const auto& r = m.rows[i];
        w.str(r.name.substr(0, kMaxPlayerNameLength));
        w.u8v(std::max<u8>(r.level, 1));
        w.str(r.cls.substr(0, 32));
        w.str(r.where.substr(0, 64));
        w.str(r.tag.substr(0, 4));
    }
    return p;
}

std::optional<WhoList> decodeWhoList(std::span<const u8> p)
{
    auto r = open(p, MessageType::WhoList);
    if (!r) return std::nullopt;
    WhoList m;
    m.total = r->u16v();
    const u8 n = r->u8v();
    if (n > kMaxWhoRows || m.total < n) return std::nullopt;
    m.rows.resize(n);
    for (auto& row : m.rows)
    {
        row.name = r->str();
        row.level = r->u8v();
        row.cls = r->str();
        row.where = r->str();
        row.tag = r->str();
        if (!r->ok() || row.name.empty() || !nameOk(row.name) || row.level == 0 || row.cls.size() > 32 || row.where.size() > 64 || row.tag.size() > 4)
            return std::nullopt;
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

Packet encode(const MailSend& m)
{
    Packet p;
    auto w = begin(p, MessageType::MailSend);
    w.u32v(m.requestId);
    w.str(m.to.substr(0, kMaxPlayerNameLength));
    w.str(m.subject.substr(0, kMailSubjectMax));
    w.str(m.body.substr(0, kMailBodyMax));
    w.u32v(m.gold);
    const size_t n = std::min(m.items.size(), kMailItemsMax);
    w.u8v(static_cast<u8>(n));
    for (size_t i = 0; i < n; ++i)
    {
        w.u8v(m.items[i].first);
        w.u32v(m.items[i].second);
    }
    return p;
}

std::optional<MailSend> decodeMailSend(std::span<const u8> p)
{
    auto r = open(p, MessageType::MailSend);
    if (!r) return std::nullopt;
    MailSend m;
    m.requestId = r->u32v();
    m.to = r->str();
    m.subject = r->str();
    m.body = r->str();
    m.gold = r->u32v();
    const u8 n = r->u8v();
    if (!r->ok() || m.to.size() > kMaxPlayerNameLength || m.subject.size() > kMailSubjectMax || m.body.size() > kMailBodyMax || n > kMailItemsMax)
        return std::nullopt;
    for (u8 i = 0; i < n; ++i)
    {
        const u8 slot = r->u8v();
        const u32 count = r->u32v();
        m.items.emplace_back(slot, count);
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

Packet encode(const MailState& m)
{
    Packet p;
    auto w = begin(p, MessageType::MailState);
    const size_t n = std::min(m.letters.size(), kInboxMax);
    w.u8v(static_cast<u8>(n));
    for (size_t i = 0; i < n; ++i)
    {
        const auto& l = m.letters[i];
        w.u32v(l.id);
        w.str(l.from.substr(0, kMaxPlayerNameLength));
        w.str(l.subject.substr(0, kMailSubjectMax));
        w.str(l.body.substr(0, kMailBodyMax));
        w.u32v(l.gold);
        const size_t ni = std::min(l.items.size(), kMailItemsMax);
        w.u8v(static_cast<u8>(ni));
        for (size_t k = 0; k < ni; ++k) writeSlotContent(w, l.items[k]);
        w.u8v(l.flags);
        w.u32v(l.expiresIn);
    }
    return p;
}

const char* nameOf(CompanyRank r)
{
    switch (r)
    {
        case CompanyRank::Leader: return "Leader";
        case CompanyRank::Officer: return "Officer";
        case CompanyRank::Member: return "Member";
        case CompanyRank::Initiate: return "Initiate";
    }
    return "?";
}

namespace
{
bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
} // namespace

std::string companyNameProblem(std::string_view name)
{
    if (name.size() < kCompanyNameMin || name.size() > kCompanyNameMax)
        return std::format("A company's name is {} to {} letters long", kCompanyNameMin, kCompanyNameMax);
    for (char c : name)
        if (!letter(c) && c != ' ' && c != '\'') return "A company's name has only letters, spaces and apostrophes";
    if (!letter(name.front()) || !letter(name.back())) return "A company's name starts and ends with a letter";
    if (name.find("  ") != std::string_view::npos || name.find("''") != std::string_view::npos) return "One space or apostrophe at a time";
    return {};
}

std::string companyTagProblem(std::string_view tag)
{
    if (tag.size() < kCompanyTagMin || tag.size() > kCompanyTagMax) return std::format("A tag is {} to {} letters", kCompanyTagMin, kCompanyTagMax);
    for (char c : tag)
        if (!letter(c)) return "A tag has only letters";
    std::string upper(tag);
    for (char& c : upper) c = static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
    if (upper == "GM" || upper == "MOD" || upper == "ADM") return "That tag is kept for the server's moderators"; // Stage 16
    return {};
}

Packet encode(const CompanyState& m)
{
    Packet p;
    auto w = begin(p, MessageType::CompanyState);
    w.u32v(m.id);
    w.str(m.name.substr(0, kCompanyNameMax));
    w.str(m.tag.substr(0, kCompanyTagMax));
    w.u8v(static_cast<u8>(m.rank));
    const size_t n = std::min(m.members.size(), kCompanyMembersMax);
    w.u16v(static_cast<u16>(n));
    for (size_t i = 0; i < n; ++i)
    {
        const auto& mb = m.members[i];
        w.str(mb.name.substr(0, kMaxPlayerNameLength));
        w.u8v(static_cast<u8>(mb.rank));
        w.u8v(mb.online ? 1 : 0);
        w.u8v(mb.online ? mb.level : 0);
        w.u32v(mb.days);
        w.str(mb.note.substr(0, kCompanyNoteMax));
    }
    w.u16v(m.registrar);
    w.u32v(m.charterCost);
    w.str(m.motd.substr(0, kCompanyMotdMax));
    w.u32v(m.gold);
    w.str(m.hall.substr(0, kCompanyHallNameMax));
    w.u16v(m.rentDays);
    w.u32v(m.rentDue);
    w.u16v(m.clerk);
    w.u8v(m.hallStatus);
    w.str(m.hallName.substr(0, kCompanyHallNameMax));
    w.str(m.hallTenant.substr(0, kCompanyNameMax));
    w.u32v(m.hallDown);
    w.u32v(m.hallRent);
    w.u16v(m.rentPeriod);
    return p;
}

std::optional<CompanyState> decodeCompanyState(std::span<const u8> p)
{
    auto r = open(p, MessageType::CompanyState);
    if (!r) return std::nullopt;
    CompanyState m;
    m.id = r->u32v();
    m.name = r->str();
    m.tag = r->str();
    const u8 rank = r->u8v();
    const u16 n = r->u16v();
    if (!r->ok() || m.name.size() > kCompanyNameMax || m.tag.size() > kCompanyTagMax || rank > 3 || n > kCompanyMembersMax) return std::nullopt;
    if (m.id == 0 && (n > 0 || !m.name.empty())) return std::nullopt;
    m.rank = static_cast<CompanyRank>(rank);
    m.members.resize(n);
    for (auto& mb : m.members)
    {
        mb.name = r->str();
        const u8 mr = r->u8v();
        const u8 online = r->u8v();
        mb.level = r->u8v();
        mb.days = r->u32v();
        mb.note = r->str();
        if (!r->ok() || mb.name.empty() || mb.name.size() > kMaxPlayerNameLength || mr > 3 || online > 1 || mb.note.size() > kCompanyNoteMax) return std::nullopt;
        mb.rank = static_cast<CompanyRank>(mr);
        mb.online = online == 1;
    }
    m.registrar = r->u16v();
    m.charterCost = r->u32v();
    m.motd = r->str();
    m.gold = r->u32v();
    m.hall = r->str();
    m.rentDays = r->u16v();
    m.rentDue = r->u32v();
    m.clerk = r->u16v();
    m.hallStatus = r->u8v();
    m.hallName = r->str();
    m.hallTenant = r->str();
    m.hallDown = r->u32v();
    m.hallRent = r->u32v();
    m.rentPeriod = r->u16v();
    if (!finished(*r) || m.motd.size() > kCompanyMotdMax || (m.id == 0 && !m.motd.empty())) return std::nullopt;
    if (m.hall.size() > kCompanyHallNameMax || m.hallName.size() > kCompanyHallNameMax || m.hallTenant.size() > kCompanyNameMax || m.hallStatus > 2) return std::nullopt;
    if (m.id == 0 && (m.gold || !m.hall.empty() || m.hallStatus == 1)) return std::nullopt;
    return m;
}

Packet encode(const CompanyInvite& m)
{
    Packet p;
    auto w = begin(p, MessageType::CompanyInvite);
    w.str(m.from.substr(0, kMaxPlayerNameLength));
    w.str(m.company.substr(0, kCompanyNameMax));
    w.str(m.tag.substr(0, kCompanyTagMax));
    return p;
}

std::optional<CompanyInvite> decodeCompanyInvite(std::span<const u8> p)
{
    auto r = open(p, MessageType::CompanyInvite);
    if (!r) return std::nullopt;
    CompanyInvite m;
    m.from = r->str();
    m.company = r->str();
    m.tag = r->str();
    if (!finished(*r) || m.from.empty() || m.from.size() > kMaxPlayerNameLength || m.company.empty() || m.company.size() > kCompanyNameMax ||
        m.tag.size() > kCompanyTagMax)
        return std::nullopt;
    return m;
}

std::optional<MailState> decodeMailState(std::span<const u8> p)
{
    auto r = open(p, MessageType::MailState);
    if (!r) return std::nullopt;
    MailState m;
    const u8 n = r->u8v();
    if (n > kInboxMax) return std::nullopt;
    m.letters.resize(n);
    for (auto& l : m.letters)
    {
        l.id = r->u32v();
        l.from = r->str();
        l.subject = r->str();
        l.body = r->str();
        l.gold = r->u32v();
        const u8 ni = r->u8v();
        if (!r->ok() || l.id == 0 || l.from.size() > kMaxPlayerNameLength || l.subject.size() > kMailSubjectMax || l.body.size() > kMailBodyMax ||
            l.gold > kMailGoldMax || ni > kMailItemsMax)
            return std::nullopt;
        l.items.resize(ni);
        for (auto& c : l.items)
            if (!readSlotContent(*r, c) || std::holds_alternative<std::monostate>(c)) return std::nullopt;
        l.flags = r->u8v();
        l.expiresIn = r->u32v();
        if (!r->ok() || l.flags > (MailState::kRead | MailState::kReturned)) return std::nullopt;
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

// ---- CompanyVault (milestone 10) ------------------------------------------------------------
Packet encode(const CompanyVault& m)
{
    Packet p;
    auto w = begin(p, MessageType::CompanyVault);
    w.u8v(m.open ? 1 : 0);
    w.u8v(m.open ? std::min<u8>(m.tabs, kVaultMaxTabs) : 0);
    const size_t n = m.open ? std::min<size_t>(m.slots.size(), kVaultMaxSlots) : 0;
    w.u16v(static_cast<u16>(n));
    for (size_t i = 0; i < n; ++i)
    {
        w.u16v(static_cast<u16>(m.slots[i].ref - kVaultBase));
        writeSlotContent(w, m.slots[i].content);
    }
    w.u32v(m.gold);
    w.i32v(m.goldLeft);
    w.i32v(m.itemsLeft);
    const size_t lines = m.open ? std::min(m.log.size(), kCompanyLogSent) : 0;
    w.u8v(static_cast<u8>(lines));
    for (size_t i = 0; i < lines; ++i)
    {
        w.u32v(m.log[i].ago);
        w.str(m.log[i].text.substr(0, kCompanyLogTextMax));
    }
    return p;
}

std::optional<CompanyVault> decodeCompanyVault(std::span<const u8> p)
{
    auto r = open(p, MessageType::CompanyVault);
    if (!r) return std::nullopt;
    CompanyVault m;
    const u8 open = r->u8v();
    m.tabs = r->u8v();
    const u16 n = r->u16v();
    if (!r->ok() || open > 1 || m.tabs > kVaultMaxTabs || (open == 0 && (m.tabs || n)) || (open && m.tabs == 0) || n > m.tabs * kBankTabSlots) return std::nullopt;
    m.open = open == 1;
    m.slots.resize(n);
    for (auto& s : m.slots)
    {
        const u16 index = r->u16v();
        if (index >= m.tabs * kBankTabSlots || !readSlotContent(*r, s.content) || std::holds_alternative<std::monostate>(s.content)) return std::nullopt;
        s.ref = kVaultBase + index;
    }
    m.gold = r->u32v();
    m.goldLeft = r->i32v();
    m.itemsLeft = r->i32v();
    const u8 lines = r->u8v();
    if (!r->ok() || m.goldLeft < -1 || m.itemsLeft < -1 || lines > kCompanyLogSent || (!m.open && lines)) return std::nullopt;
    m.log.resize(lines);
    for (auto& l : m.log)
    {
        l.ago = r->u32v();
        l.text = r->str();
        if (!r->ok() || l.text.size() > kCompanyLogTextMax) return std::nullopt;
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

// ---- the market (Stage 13, v20) ----------------------------------------------------------------

namespace
{
void writeMarketRow(BinaryWriter& w, const MarketRow& r)
{
    w.u32v(r.id);
    writeSlotContent(w, r.item);
    w.u32v(r.price);
    w.str(r.seller.substr(0, 32));
    w.u32v(r.secondsLeft);
    w.u8v(r.mine ? 1 : 0);
    w.str(r.where.substr(0, 64)); // milestone 8
}

bool readMarketRow(BinaryReader& r, MarketRow& row)
{
    row.id = r.u32v();
    if (!readSlotContent(r, row.item) || std::holds_alternative<std::monostate>(row.item)) return false;
    row.price = r.u32v();
    row.seller = r.str();
    row.secondsLeft = r.u32v();
    const u8 mine = r.u8v();
    row.where = r.str();
    if (row.seller.size() > 32 || mine > 1 || row.price == 0 || row.where.size() > 64) return false;
    row.mine = mine == 1;
    return true;
}
} // namespace

Packet encode(const MarketState& m)
{
    Packet p;
    auto w = begin(p, MessageType::MarketState);
    w.u16v(m.broker);
    w.u8v(m.view);
    w.str(m.query.substr(0, kMarketQueryMax));
    w.u16v(m.page);
    w.u32v(m.total);
    const size_t n = std::min(m.rows.size(), kMarketPageRows);
    w.u8v(static_cast<u8>(n));
    for (size_t i = 0; i < n; ++i) writeMarketRow(w, m.rows[i]);
    w.u8v(m.yours);
    w.u8v(m.maxListings);
    w.f32v(m.feePerDay);
    w.f32v(m.cut);
    w.u32v(m.feeMin);
    const size_t nd = std::min<size_t>(m.days.size(), 8);
    w.u8v(static_cast<u8>(nd));
    for (size_t i = 0; i < nd; ++i) w.u8v(m.days[i]);
    w.u8v(m.defaultDays);
    w.u8v(m.sort); // milestone 6
    w.str(m.historyName.substr(0, 64));
    const size_t nh = std::min(m.history.size(), kMarketHistory);
    w.u8v(static_cast<u8>(nh));
    for (size_t i = 0; i < nh; ++i)
    {
        w.u32v(m.history[i].price);
        w.u32v(m.history[i].count);
        w.u32v(m.history[i].secondsAgo);
    }
    return p;
}

std::optional<MarketState> decodeMarketState(std::span<const u8> p)
{
    auto r = open(p, MessageType::MarketState);
    if (!r) return std::nullopt;
    MarketState m;
    m.broker = r->u16v();
    m.view = r->u8v();
    m.query = r->str();
    m.page = r->u16v();
    m.total = r->u32v();
    const u8 n = r->u8v();
    if (n > kMarketPageRows || m.view > 1 || m.query.size() > kMarketQueryMax) return std::nullopt;
    m.rows.resize(n);
    for (auto& row : m.rows)
        if (!readMarketRow(*r, row)) return std::nullopt;
    m.yours = r->u8v();
    m.maxListings = r->u8v();
    m.feePerDay = r->f32v();
    m.cut = r->f32v();
    m.feeMin = r->u32v();
    const u8 nd = r->u8v();
    if (nd > 8) return std::nullopt;
    m.days.resize(nd);
    for (auto& d : m.days) d = r->u8v();
    m.defaultDays = r->u8v();
    m.sort = r->u8v();
    m.historyName = r->str();
    const u8 nh = r->u8v();
    if (nh > kMarketHistory || m.sort > 2 || m.historyName.size() > 64) return std::nullopt;
    m.history.resize(nh);
    for (auto& s : m.history)
    {
        s.price = r->u32v();
        s.count = r->u32v();
        s.secondsAgo = r->u32v();
        if (s.count == 0) return std::nullopt;
    }
    if (!finished(*r) || !finite(m.feePerDay) || m.feePerDay < 0.0f || m.feePerDay > 1.0f || !finite(m.cut) || m.cut < 0.0f || m.cut > 1.0f ||
        m.total < m.rows.size())
        return std::nullopt;
    return m;
}

Packet encode(const BazaarState& m)
{
    Packet p;
    auto w = begin(p, MessageType::BazaarState);
    w.u16v(m.npc);
    w.u8v(m.kind);
    w.str(m.town.substr(0, 64));
    w.u32v(m.rentPerDay);
    w.u8v(m.maxDays);
    w.u8v(m.slots);
    w.f32v(m.cut);
    const size_t ns = std::min(m.stalls.size(), kBazaarStallsMax);
    w.u8v(static_cast<u8>(ns));
    for (size_t i = 0; i < ns; ++i)
    {
        const auto& s = m.stalls[i];
        w.u8v(s.number);
        w.str(s.renter.substr(0, 32));
        w.u32v(s.secondsLeft);
        w.u8v(s.goods);
        w.u8v(s.mine ? 1 : 0);
    }
    w.u8v(m.focus);
    const size_t ng = std::min(m.goods.size(), kBazaarGoodsMax);
    w.u8v(static_cast<u8>(ng));
    for (size_t i = 0; i < ng; ++i)
    {
        w.u32v(m.goods[i].id);
        writeSlotContent(w, m.goods[i].item);
        w.u32v(m.goods[i].price);
    }
    w.str(m.yourStall.substr(0, 96));
    w.u32v(m.yourSecondsLeft);
    return p;
}

std::optional<BazaarState> decodeBazaarState(std::span<const u8> p)
{
    auto r = open(p, MessageType::BazaarState);
    if (!r) return std::nullopt;
    BazaarState m;
    m.npc = r->u16v();
    m.kind = r->u8v();
    m.town = r->str();
    m.rentPerDay = r->u32v();
    m.maxDays = r->u8v();
    m.slots = r->u8v();
    m.cut = r->f32v();
    const u8 ns = r->u8v();
    if (m.kind > 1 || m.town.size() > 64 || ns > kBazaarStallsMax || m.slots > kBazaarGoodsMax) return std::nullopt;
    m.stalls.resize(ns);
    for (auto& s : m.stalls)
    {
        s.number = r->u8v();
        s.renter = r->str();
        s.secondsLeft = r->u32v();
        s.goods = r->u8v();
        const u8 mine = r->u8v();
        if (s.number == 0 || s.renter.size() > 32 || mine > 1) return std::nullopt;
        s.mine = mine == 1;
    }
    m.focus = r->u8v();
    const u8 ng = r->u8v();
    if (ng > kBazaarGoodsMax) return std::nullopt;
    m.goods.resize(ng);
    for (auto& g : m.goods)
    {
        g.id = r->u32v();
        if (!readSlotContent(*r, g.item) || std::holds_alternative<std::monostate>(g.item)) return std::nullopt;
        g.price = r->u32v();
        if (g.price == 0) return std::nullopt;
    }
    m.yourStall = r->str();
    m.yourSecondsLeft = r->u32v();
    if (!finished(*r) || !finite(m.cut) || m.cut < 0.0f || m.cut > 1.0f || m.yourStall.size() > 96 || (ng > 0 && m.focus == 0)) return std::nullopt;
    return m;
}

Packet encode(const StallShow& m)
{
    Packet p;
    auto w = begin(p, MessageType::StallShow);
    const size_t ns = std::min(m.stalls.size(), kStallShowMax);
    w.u8v(static_cast<u8>(ns));
    for (size_t i = 0; i < ns; ++i)
    {
        const auto& s = m.stalls[i];
        w.i32v(s.anchor.x);
        w.i32v(s.anchor.y);
        w.i32v(s.anchor.z);
        w.str(s.renter.substr(0, 32));
        const size_t ng = std::min(s.goods.size(), kStallShowGoodsMax);
        w.u8v(static_cast<u8>(ng));
        for (size_t g = 0; g < ng; ++g) writeSlotContent(w, s.goods[g]);
    }
    return p;
}

Packet encode(const ConsignState& m)
{
    Packet p;
    auto w = begin(p, MessageType::ConsignState);
    w.u16v(m.npc);
    w.str(m.town.substr(0, 64));
    w.f32v(m.cut);
    w.u8v(m.days);
    w.u8v(m.maxItems);
    w.u16v(m.page);
    w.u32v(m.total);
    const size_t n = std::min(m.rows.size(), kMarketPageRows);
    w.u8v(static_cast<u8>(n));
    for (size_t i = 0; i < n; ++i) writeMarketRow(w, m.rows[i]);
    const size_t nm = std::min(m.mine.size(), kConsignMineMax);
    w.u8v(static_cast<u8>(nm));
    for (size_t i = 0; i < nm; ++i) writeMarketRow(w, m.mine[i]);
    return p;
}

std::optional<ConsignState> decodeConsignState(std::span<const u8> p)
{
    auto r = open(p, MessageType::ConsignState);
    if (!r) return std::nullopt;
    ConsignState m;
    m.npc = r->u16v();
    m.town = r->str();
    m.cut = r->f32v();
    m.days = r->u8v();
    m.maxItems = r->u8v();
    m.page = r->u16v();
    m.total = r->u32v();
    const u8 n = r->u8v();
    if (n > kMarketPageRows || m.town.size() > 64) return std::nullopt;
    m.rows.resize(n);
    for (auto& row : m.rows)
        if (!readMarketRow(*r, row)) return std::nullopt;
    const u8 nm = r->u8v();
    if (nm > kConsignMineMax) return std::nullopt;
    m.mine.resize(nm);
    for (auto& row : m.mine)
        if (!readMarketRow(*r, row)) return std::nullopt;
    if (!finished(*r) || !finite(m.cut) || m.cut < 0.0f || m.cut > 1.0f || m.total < m.rows.size()) return std::nullopt;
    return m;
}

std::optional<StallShow> decodeStallShow(std::span<const u8> p)
{
    auto r = open(p, MessageType::StallShow);
    if (!r) return std::nullopt;
    StallShow m;
    const u8 ns = r->u8v();
    if (ns > kStallShowMax) return std::nullopt;
    m.stalls.resize(ns);
    for (auto& s : m.stalls)
    {
        s.anchor.x = r->i32v();
        s.anchor.y = r->i32v();
        s.anchor.z = r->i32v();
        s.renter = r->str();
        const u8 ng = r->u8v();
        if (s.renter.empty() || s.renter.size() > 32 || ng > kStallShowGoodsMax) return std::nullopt;
        s.goods.resize(ng);
        for (auto& g : s.goods)
            if (!readSlotContent(*r, g) || std::holds_alternative<std::monostate>(g)) return std::nullopt;
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

} // namespace bq::net
