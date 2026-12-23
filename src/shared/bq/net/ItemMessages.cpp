#include "bq/net/ItemMessages.h"

#include "bq/core/BinaryIO.h"

#include <algorithm>
#include <cmath>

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

void putId(BinaryWriter& w, const std::string& s) { w.str(s.size() > kMaxIdLength ? s.substr(0, kMaxIdLength) : s); }
bool getId(BinaryReader& r, std::string& out)
{
    out = r.str();
    return r.ok() && out.size() <= kMaxIdLength;
}

enum : u8
{
    kSlotEmpty = 0,
    kSlotStack = 1,
    kSlotGear = 2
};

void putSlot(BinaryWriter& w, const SlotContent& c)
{
    if (const auto* s = std::get_if<ItemStack>(&c))
    {
        w.u8v(kSlotStack);
        putId(w, s->item);
        putId(w, s->variant);
        w.u16v(static_cast<u16>(std::min<u32>(s->count, 0xFFFF)));
    }
    else if (const auto* g = std::get_if<GearInstance>(&c))
    {
        w.u8v(kSlotGear);
        w.u64v(g->uid);
        putId(w, g->gear);
        w.u8v(static_cast<u8>(std::min<size_t>(g->parts.size(), 16)));
        for (size_t i = 0; i < g->parts.size() && i < 16; ++i)
        {
            putId(w, g->parts[i].slot);
            putId(w, g->parts[i].part);
            putId(w, g->parts[i].material);
        }
        w.u8v(static_cast<u8>(std::min<size_t>(g->affixes.size(), kMaxAffixes)));
        for (size_t i = 0; i < g->affixes.size() && i < kMaxAffixes; ++i) putId(w, g->affixes[i]);
        w.u8v(static_cast<u8>(std::clamp(g->upgrade, 0, kMaxUpgrade)));
        w.u8v(static_cast<u8>(std::clamp(g->durability, 0, kMaxDurability))); // v16
    }
    else
    {
        w.u8v(kSlotEmpty);
    }
}

bool getSlot(BinaryReader& r, SlotContent& out)
{
    const u8 kind = r.u8v();
    if (kind == kSlotEmpty)
    {
        out = std::monostate{};
        return r.ok();
    }
    if (kind == kSlotStack)
    {
        ItemStack s;
        if (!getId(r, s.item) || !getId(r, s.variant)) return false;
        s.count = r.u16v();
        if (s.count == 0 || s.item.empty()) return false;
        out = std::move(s);
        return r.ok();
    }
    if (kind == kSlotGear)
    {
        GearInstance g;
        g.uid = r.u64v();
        if (!getId(r, g.gear)) return false;
        const u8 n = r.u8v();
        if (n > 16) return false;
        for (u8 i = 0; i < n; ++i)
        {
            GearPartInstance p;
            if (!getId(r, p.slot) || !getId(r, p.part) || !getId(r, p.material)) return false;
            g.parts.push_back(std::move(p));
        }
        const u8 na = r.u8v();
        if (na > kMaxAffixes) return false;
        for (u8 i = 0; i < na; ++i)
        {
            std::string a;
            if (!getId(r, a)) return false;
            g.affixes.push_back(std::move(a));
        }
        g.upgrade = r.u8v();
        if (g.upgrade > kMaxUpgrade) return false;
        g.durability = r.u8v();
        if (g.durability > kMaxDurability) return false;
        out = std::move(g);
        return r.ok();
    }
    return false;
}

} // namespace

void writeSlotContent(BinaryWriter& w, const SlotContent& c) { putSlot(w, c); }
bool readSlotContent(BinaryReader& r, SlotContent& out) { return getSlot(r, out); }

const char* nameOf(ActionKind k)
{
    switch (k)
    {
        case ActionKind::Move: return "move";
        case ActionKind::Equip: return "equip";
        case ActionKind::Unequip: return "unequip";
        case ActionKind::Discard: return "discard";
        case ActionKind::Refine: return "refine";
        case ActionKind::CraftPart: return "craft_part";
        case ActionKind::Assemble: return "assemble";
        case ActionKind::Upgrade: return "upgrade";
        case ActionKind::Affix: return "affix";
        case ActionKind::GatherStart: return "gather_start";
        case ActionKind::GatherStop: return "gather_stop";
        case ActionKind::UseBlock: return "use_block";
        case ActionKind::PlaceProp: return "place_prop";
        case ActionKind::PickupProp: return "pickup_prop";
        case ActionKind::SetBarSlot: return "set_bar_slot";
        case ActionKind::SwapBarSlots: return "swap_bar_slots";
        case ActionKind::Respawn: return "respawn";
        case ActionKind::SpawnCreature: return "spawn_creature";
        case ActionKind::ChooseClass: return "choose_class";
        case ActionKind::ChooseSpec: return "choose_spec";
        case ActionKind::SetLevel: return "set_level";
        case ActionKind::ResetClass: return "reset_class";
        case ActionKind::LeaveInstance: return "leave_instance";
        case ActionKind::JoinInstance: return "join_instance";
        case ActionKind::ReturnToSpawn: return "return_to_spawn";
        case ActionKind::SetTimeOfDay: return "set_time_of_day";
        case ActionKind::SetNoAggro: return "set_no_aggro";
        case ActionKind::PartyInvite: return "party_invite";
        case ActionKind::PartyRespond: return "party_respond";
        case ActionKind::PartyLeave: return "party_leave";
        case ActionKind::PartyKick: return "party_kick";
        case ActionKind::PartyPromote: return "party_promote";
        case ActionKind::TradeRequest: return "trade_request";
        case ActionKind::TradeRespond: return "trade_respond";
        case ActionKind::TradeOffer: return "trade_offer";
        case ActionKind::TradeAccept: return "trade_accept";
        case ActionKind::TradeCancel: return "trade_cancel";
        case ActionKind::VendorOpen: return "vendor_open";
        case ActionKind::VendorBuy: return "vendor_buy";
        case ActionKind::VendorSell: return "vendor_sell";
        case ActionKind::VendorBuyback: return "vendor_buyback";
        case ActionKind::VendorRepair: return "vendor_repair";
        case ActionKind::DuelRequest: return "duel_request";
        case ActionKind::DuelRespond: return "duel_respond";
        case ActionKind::DuelForfeit: return "duel_forfeit";
        case ActionKind::SetLook: return "set_look";
        case ActionKind::Talk: return "talk";
        case ActionKind::UseItem: return "use_item";
        case ActionKind::Bind: return "bind";
        case ActionKind::QuestAccept: return "quest_accept";
        case ActionKind::QuestComplete: return "quest_complete";
        case ActionKind::QuestAbandon: return "quest_abandon";
        case ActionKind::BankOpen: return "bank_open";
        case ActionKind::BankMove: return "bank_move";
        case ActionKind::BankBuyTab: return "bank_buy_tab";
        case ActionKind::BankClose: return "bank_close";
        case ActionKind::CaravanOpen: return "caravan_open";
        case ActionKind::CaravanTravel: return "caravan_travel";
        case ActionKind::CaravanClose: return "caravan_close";
        case ActionKind::SetSkill: return "set_skill";
        case ActionKind::SetReputation: return "set_reputation";
        case ActionKind::PriestHeal: return "priest_heal";
        case ActionKind::DialogueChoose: return "dialogue_choose";
        case ActionKind::Commission: return "commission";
        case ActionKind::FriendAdd: return "friend_add";
        case ActionKind::FriendRemove: return "friend_remove";
        case ActionKind::IgnoreAdd: return "ignore_add";
        case ActionKind::IgnoreRemove: return "ignore_remove";
        case ActionKind::WhoQuery: return "who_query";
        case ActionKind::MailTake: return "mail_take";
        case ActionKind::MailRead: return "mail_read";
        case ActionKind::MailDelete: return "mail_delete";
        case ActionKind::MailReturn: return "mail_return";
        case ActionKind::CompanyCharter: return "company_charter";
        case ActionKind::CompanyInvite: return "company_invite";
        case ActionKind::CompanyRespond: return "company_respond";
        case ActionKind::CompanyLeave: return "company_leave";
        case ActionKind::CompanyKick: return "company_kick";
        case ActionKind::CompanyDisband: return "company_disband";
        case ActionKind::CompanyPromote: return "company_promote";
        case ActionKind::CompanyDemote: return "company_demote";
        case ActionKind::CompanyLead: return "company_lead";
        case ActionKind::CompanyNote: return "company_note";
        case ActionKind::CompanyMotd: return "company_motd";
        case ActionKind::CompanyDeposit: return "company_deposit";
        case ActionKind::CompanyLease: return "company_lease";
        case ActionKind::CompanyRelease: return "company_release";
        case ActionKind::CompanyVaultOpen: return "company_vault_open";
        case ActionKind::CompanyVaultMove: return "company_vault_move";
        case ActionKind::CompanyWithdraw: return "company_withdraw";
        case ActionKind::CompanyVaultClose: return "company_vault_close";
        case ActionKind::BankDeposit: return "bank_deposit";
        case ActionKind::DevGold: return "dev_gold";
        case ActionKind::MarketOpen: return "market_open";
        case ActionKind::MarketSearch: return "market_search";
        case ActionKind::MarketList: return "market_list";
        case ActionKind::MarketCancel: return "market_cancel";
        case ActionKind::MarketBuy: return "market_buy";
        case ActionKind::MarketClose: return "market_close";
        case ActionKind::MarketPrices: return "market_prices";
        case ActionKind::BazaarOpen: return "bazaar_open";
        case ActionKind::StallRent: return "stall_rent";
        case ActionKind::StallRenew: return "stall_renew";
        case ActionKind::StallGiveUp: return "stall_give_up";
        case ActionKind::StallStock: return "stall_stock";
        case ActionKind::StallTake: return "stall_take";
        case ActionKind::StallBuy: return "stall_buy";
        case ActionKind::BazaarClose: return "bazaar_close";
        case ActionKind::ConsignOpen: return "consign_open";
        case ActionKind::ConsignLeave: return "consign_leave";
        case ActionKind::ConsignTake: return "consign_take";
        case ActionKind::ConsignBuy: return "consign_buy";
        case ActionKind::ConsignClose: return "consign_close";
        case ActionKind::DevMarketTick: return "dev_market_tick";
        case ActionKind::DevEconomy: return "dev_economy";
        case ActionKind::TalentLearn: return "talent_learn";
        case ActionKind::TalentReset: return "talent_reset";
        case ActionKind::LootCreature: return "loot_creature";
        case ActionKind::LootTake: return "loot_take";
        case ActionKind::LootAll: return "loot_all";
        case ActionKind::LootClose: return "loot_close";
        case ActionKind::PortalMode: return "portal_mode";
        case ActionKind::PartyLootMode: return "party_loot_mode";
        case ActionKind::LootVote: return "loot_vote";
        case ActionKind::RaidForm: return "raid_form";
        case ActionKind::RaidInvite: return "raid_invite";
        case ActionKind::RaidRespond: return "raid_respond";
        case ActionKind::RaidLeave: return "raid_leave";
        case ActionKind::RaidPromote: return "raid_promote";
        case ActionKind::RaidAssist: return "raid_assist";
        case ActionKind::ReadyCheck: return "ready_check";
        case ActionKind::ReadyAnswer: return "ready_answer";
        case ActionKind::SetMarker: return "set_marker";
        case ActionKind::FishCast: return "fish_cast";
        case ActionKind::FishHook: return "fish_hook";
        case ActionKind::FishReel: return "fish_reel";
        case ActionKind::FishStop: return "fish_stop";
        case ActionKind::SetTitle: return "set_title";
        case ActionKind::ViewDistance: return "view_distance";
    }
    return "unknown";
}

EntityAppearance appearanceOf(NetId id, const Inventory& inv, u32 light, f32 lightRadius)
{
    EntityAppearance a;
    a.id = id;
    a.light = light;
    a.lightRadius = light ? lightRadius : 0.0f;
    for (int i = 0; i < kEquipSlots; ++i)
    {
        const GearInstance* g = inv.gearAt(kEquipBase + i);
        if (!g) continue;
        AppearanceSlot s;
        s.slot = static_cast<u8>(i);
        s.gear = ItemDatabase::hashId(g->gear);
        s.upgrade = static_cast<u8>(g->upgrade);
        for (const auto& p : g->parts) s.parts.push_back({ItemDatabase::hashId(p.part), ItemDatabase::hashId(p.material)});
        a.slots.push_back(std::move(s));
    }
    return a;
}

// ---- PlayerAction ---------------------------------------------------------------------------
Packet encode(const PlayerAction& m)
{
    Packet p;
    auto w = begin(p, MessageType::PlayerAction);
    w.u32v(m.requestId);
    w.u8v(static_cast<u8>(m.kind));
    const size_t ni = std::min(m.ints.size(), kMaxActionInts);
    w.u8v(static_cast<u8>(ni));
    for (size_t i = 0; i < ni; ++i) w.i32v(m.ints[i]);
    const size_t ns = std::min(m.strs.size(), kMaxActionStrings);
    w.u8v(static_cast<u8>(ns));
    for (size_t i = 0; i < ns; ++i) putId(w, m.strs[i]);
    return p;
}

std::optional<PlayerAction> decodePlayerAction(std::span<const u8> p)
{
    auto r = open(p, MessageType::PlayerAction);
    if (!r) return std::nullopt;
    PlayerAction m;
    m.requestId = r->u32v();
    m.kind = static_cast<ActionKind>(r->u8v());
    if (std::string_view(nameOf(m.kind)) == "unknown") return std::nullopt;
    const u8 ni = r->u8v();
    if (ni > kMaxActionInts) return std::nullopt;
    for (u8 i = 0; i < ni; ++i) m.ints.push_back(r->i32v());
    const u8 ns = r->u8v();
    if (ns > kMaxActionStrings) return std::nullopt;
    for (u8 i = 0; i < ns; ++i)
    {
        std::string s;
        if (!getId(*r, s)) return std::nullopt;
        m.strs.push_back(std::move(s));
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

// ---- ActionResult ---------------------------------------------------------------------------
Packet encode(const ActionResult& m)
{
    Packet p;
    auto w = begin(p, MessageType::ActionResult);
    w.u32v(m.requestId);
    w.u8v(m.ok ? 1 : 0);
    w.str(m.message.substr(0, 256));
    return p;
}

std::optional<ActionResult> decodeActionResult(std::span<const u8> p)
{
    auto r = open(p, MessageType::ActionResult);
    if (!r) return std::nullopt;
    ActionResult m;
    m.requestId = r->u32v();
    m.ok = r->u8v() != 0;
    m.message = r->str();
    if (!finished(*r) || m.message.size() > 256) return std::nullopt;
    return m;
}

// ---- Inventory ------------------------------------------------------------------------------
Packet encode(const InventoryUpdate& m)
{
    Packet p;
    auto w = begin(p, m.full ? MessageType::InventoryState : MessageType::InventoryDelta);
    w.u8v(static_cast<u8>(std::min<size_t>(m.slots.size(), kInventorySlots + kEquipSlots)));
    for (size_t i = 0; i < m.slots.size() && i < kInventorySlots + kEquipSlots; ++i)
    {
        w.u8v(static_cast<u8>(m.slots[i].ref));
        putSlot(w, m.slots[i].content);
    }
    return p;
}

std::optional<InventoryUpdate> decodeInventoryUpdate(std::span<const u8> p)
{
    const auto type = peekType(p);
    if (type != MessageType::InventoryState && type != MessageType::InventoryDelta) return std::nullopt;
    auto r = open(p, *type);
    InventoryUpdate m;
    m.full = type == MessageType::InventoryState;
    const u8 n = r->u8v();
    if (n > kInventorySlots + kEquipSlots) return std::nullopt;
    for (u8 i = 0; i < n; ++i)
    {
        InventorySlotUpdate s;
        s.ref = r->u8v();
        if (!Inventory::valid(s.ref) || !getSlot(*r, s.content)) return std::nullopt;
        m.slots.push_back(std::move(s));
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

// ---- PlayerStats ----------------------------------------------------------------------------
Packet encode(const PlayerStats& m)
{
    Packet p;
    auto w = begin(p, MessageType::PlayerStats);
    const size_t n = std::min<size_t>(m.stats.size(), 64);
    w.u8v(static_cast<u8>(n));
    size_t i = 0;
    for (const auto& [k, v] : m.stats)
    {
        if (i++ >= n) break;
        putId(w, k);
        w.f32v(v);
    }
    return p;
}

std::optional<PlayerStats> decodePlayerStats(std::span<const u8> p)
{
    auto r = open(p, MessageType::PlayerStats);
    if (!r) return std::nullopt;
    PlayerStats m;
    const u8 n = r->u8v();
    if (n > 64) return std::nullopt;
    for (u8 i = 0; i < n; ++i)
    {
        std::string k;
        if (!getId(*r, k)) return std::nullopt;
        const f32 v = r->f32v();
        if (!std::isfinite(v)) return std::nullopt;
        m.stats[k] = v;
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

// ---- GatherProgress -------------------------------------------------------------------------
Packet encode(const GatherProgress& m)
{
    Packet p;
    auto w = begin(p, MessageType::GatherProgress);
    w.i32v(m.x);
    w.i32v(m.y);
    w.i32v(m.z);
    w.f32v(m.progress);
    w.f32v(m.seconds);
    w.u8v(static_cast<u8>(m.state));
    w.str(m.message.substr(0, 256));
    return p;
}

std::optional<GatherProgress> decodeGatherProgress(std::span<const u8> p)
{
    auto r = open(p, MessageType::GatherProgress);
    if (!r) return std::nullopt;
    GatherProgress m;
    m.x = r->i32v();
    m.y = r->i32v();
    m.z = r->i32v();
    m.progress = r->f32v();
    m.seconds = r->f32v();
    const u8 st = r->u8v();
    m.message = r->str();
    if (!finished(*r) || st > 2 || !std::isfinite(m.progress) || !std::isfinite(m.seconds)) return std::nullopt;
    m.state = static_cast<GatherState>(st);
    return m;
}

// ---- BlockUpdate ----------------------------------------------------------------------------
Packet encode(const BlockUpdate& m)
{
    Packet p;
    auto w = begin(p, MessageType::BlockUpdate);
    w.i32v(m.x);
    w.i32v(m.y);
    w.i32v(m.z);
    w.u32v(m.voxel);
    return p;
}

std::optional<BlockUpdate> decodeBlockUpdate(std::span<const u8> p)
{
    auto r = open(p, MessageType::BlockUpdate);
    if (!r) return std::nullopt;
    BlockUpdate m;
    m.x = r->i32v();
    m.y = r->i32v();
    m.z = r->i32v();
    m.voxel = r->u32v();
    if (!finished(*r)) return std::nullopt;
    return m;
}

// ---- EntityAppearance -----------------------------------------------------------------------
Packet encode(const EntityAppearance& m)
{
    Packet p;
    auto w = begin(p, MessageType::EntityAppearance);
    w.u16v(m.id);
    w.u32v(m.light);
    w.f32v(m.lightRadius);
    w.u8v(static_cast<u8>(std::min<size_t>(m.slots.size(), kEquipSlots)));
    for (size_t i = 0; i < m.slots.size() && i < kEquipSlots; ++i)
    {
        const auto& s = m.slots[i];
        w.u8v(s.slot);
        w.u32v(s.gear);
        w.u8v(s.upgrade);
        w.u8v(static_cast<u8>(std::min<size_t>(s.parts.size(), 16)));
        for (size_t j = 0; j < s.parts.size() && j < 16; ++j)
        {
            w.u32v(s.parts[j].part);
            w.u32v(s.parts[j].material);
        }
    }
    w.u8v(m.look ? 1u : 0u);
    if (m.look)
    {
        const auto& l = *m.look;
        w.u32v(l.species);
        w.u32v(l.skinColor);
        w.u32v(l.hairColor);
        w.u32v(l.eyeColor);
        w.u32v(l.accentColor);
        w.u32v(l.baseSkin);
        w.u32v(l.complexion);
        w.u32v(l.marking);
        w.u32v(l.eyes);
        w.u32v(l.brows);
        w.u32v(l.mouth);
        w.u32v(l.facialHair);
        w.u32v(l.hair);
        w.u32v(l.accessory);
        w.u32v(l.accessory2);
        w.u32v(l.bodyType);
        w.u32v(l.primaryColor);
        w.u32v(l.secondaryColor);
        w.u32v(l.headgear);
        w.u32v(l.top);
        w.u32v(l.hands);
        w.u32v(l.waist);
        w.u32v(l.legs);
        w.u32v(l.feet);
        w.u32v(l.back);
        w.u32v(l.mainHand);
        w.u32v(l.offHand);
    }
    w.str(m.tag.substr(0, 4));
    w.u32v(m.mount);
    w.str(m.title.substr(0, 24));
    w.u8v(m.gm ? 1 : 0);
    return p;
}

std::optional<EntityAppearance> decodeEntityAppearance(std::span<const u8> p)
{
    auto r = open(p, MessageType::EntityAppearance);
    if (!r) return std::nullopt;
    EntityAppearance m;
    m.id = r->u16v();
    m.light = r->u32v();
    m.lightRadius = r->f32v();
    const u8 n = r->u8v();
    if (n > kEquipSlots) return std::nullopt;
    for (u8 i = 0; i < n; ++i)
    {
        AppearanceSlot s;
        s.slot = r->u8v();
        s.gear = r->u32v();
        s.upgrade = r->u8v();
        const u8 np = r->u8v();
        if (np > 16 || s.slot >= kEquipSlots) return std::nullopt;
        for (u8 j = 0; j < np; ++j)
        {
            AppearancePart part;
            part.part = r->u32v();
            part.material = r->u32v();
            s.parts.push_back(part);
        }
        m.slots.push_back(std::move(s));
    }
    const u8 hasLook = r->u8v();
    if (hasLook > 1u) return std::nullopt;
    if (hasLook == 1u)
    {
        model::CharacterLook l;
        l.species = r->u32v();
        l.skinColor = r->u32v();
        l.hairColor = r->u32v();
        l.eyeColor = r->u32v();
        l.accentColor = r->u32v();
        l.baseSkin = r->u32v();
        l.complexion = r->u32v();
        l.marking = r->u32v();
        l.eyes = r->u32v();
        l.brows = r->u32v();
        l.mouth = r->u32v();
        l.facialHair = r->u32v();
        l.hair = r->u32v();
        l.accessory = r->u32v();
        l.accessory2 = r->u32v();
        l.bodyType = r->u32v();
        l.primaryColor = r->u32v();
        l.secondaryColor = r->u32v();
        l.headgear = r->u32v();
        l.top = r->u32v();
        l.hands = r->u32v();
        l.waist = r->u32v();
        l.legs = r->u32v();
        l.feet = r->u32v();
        l.back = r->u32v();
        l.mainHand = r->u32v();
        l.offHand = r->u32v();
        m.look = l;
    }
    m.tag = r->str();
    m.mount = r->u32v();
    m.title = r->str();
    const u8 gm = r->u8v();
    m.gm = gm == 1;
    if (!finished(*r) || gm > 1 || m.id == 0 || !std::isfinite(m.lightRadius) || m.tag.size() > 4 || m.title.size() > 24) return std::nullopt;
    return m;
}

// ---- ServerMessage --------------------------------------------------------------------------
Packet encode(const ServerMessage& m)
{
    Packet p;
    auto w = begin(p, MessageType::ServerMessage);
    w.str(m.text.substr(0, 512));
    w.u8v(m.banner ? 1 : 0);
    return p;
}

std::optional<ServerMessage> decodeServerMessage(std::span<const u8> p)
{
    auto r = open(p, MessageType::ServerMessage);
    if (!r) return std::nullopt;
    ServerMessage m;
    m.text = r->str();
    const u8 banner = r->u8v();
    m.banner = banner == 1;
    if (!finished(*r) || banner > 1 || m.text.size() > 512) return std::nullopt;
    return m;
}

// ---- ActionBarState -------------------------------------------------------------------------
Packet encode(const ActionBarState& m)
{
    Packet p;
    auto w = begin(p, MessageType::ActionBarState);
    w.u8v(static_cast<u8>(kActionBarSlots));
    for (const auto& s : m.bar)
    {
        w.u8v(static_cast<u8>(s.kind));
        putId(w, s.kind == BarKind::Empty ? std::string() : s.id);
    }
    return p;
}

std::optional<ActionBarState> decodeActionBarState(std::span<const u8> p)
{
    auto r = open(p, MessageType::ActionBarState);
    if (!r) return std::nullopt;
    ActionBarState m;
    if (r->u8v() != kActionBarSlots) return std::nullopt;
    for (auto& s : m.bar)
    {
        const u8 kind = r->u8v();
        if (kind > static_cast<u8>(BarKind::Ability) || !getId(*r, s.id)) return std::nullopt;
        s.kind = static_cast<BarKind>(kind);
        if ((s.kind == BarKind::Empty) != s.id.empty()) return std::nullopt;
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

// ---- BankState (v16) ------------------------------------------------------------------------
Packet encode(const BankState& m)
{
    Packet p;
    auto w = begin(p, MessageType::BankState);
    w.u16v(m.banker);
    w.u8v(m.tabs);
    w.u8v(m.maxTabs);
    w.u32v(m.nextTabPrice);
    const size_t n = std::min<size_t>(m.slots.size(), kBankSlots);
    w.u16v(static_cast<u16>(n));
    for (size_t i = 0; i < n; ++i)
    {
        w.u16v(static_cast<u16>(m.slots[i].ref - kBankBase));
        writeSlotContent(w, m.slots[i].content);
    }
    return p;
}

std::optional<BankState> decodeBankState(std::span<const u8> p)
{
    auto r = open(p, MessageType::BankState);
    if (!r) return std::nullopt;
    BankState m;
    m.banker = r->u16v();
    m.tabs = r->u8v();
    m.maxTabs = r->u8v();
    m.nextTabPrice = r->u32v();
    if (m.tabs > kBankMaxTabs || m.maxTabs > kBankMaxTabs || m.tabs > m.maxTabs) return std::nullopt;
    const u16 n = r->u16v();
    if (n > m.tabs * kBankTabSlots) return std::nullopt;
    m.slots.resize(n);
    for (auto& s : m.slots)
    {
        const u16 index = r->u16v();
        if (index >= m.tabs * kBankTabSlots || !readSlotContent(*r, s.content) || std::holds_alternative<std::monostate>(s.content)) return std::nullopt;
        s.ref = kBankBase + index;
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

// ---- LootState (v22) ------------------------------------------------------------------------
Packet encode(const FishingState& m)
{
    Packet p;
    auto w = begin(p, MessageType::FishingState);
    w.u8v(static_cast<u8>(m.phase));
    w.f32v(m.bobber.x);
    w.f32v(m.bobber.y);
    w.f32v(m.bobber.z);
    w.f32v(m.tension);
    w.f32v(m.progress);
    w.f32v(m.timeLeft);
    w.u8v(m.pulling ? 1u : 0u);
    return p;
}

std::optional<FishingState> decodeFishingState(std::span<const u8> p)
{
    auto r = open(p, MessageType::FishingState);
    if (!r) return std::nullopt;
    FishingState m;
    const u8 phase = r->u8v();
    m.bobber.x = r->f32v();
    m.bobber.y = r->f32v();
    m.bobber.z = r->f32v();
    m.tension = r->f32v();
    m.progress = r->f32v();
    m.timeLeft = r->f32v();
    const u8 pulling = r->u8v();
    if (!finished(*r) || phase > static_cast<u8>(FishPhase::Reeling) || pulling > 1 || !std::isfinite(m.bobber.x) || !std::isfinite(m.bobber.y) ||
        !std::isfinite(m.bobber.z) || !std::isfinite(m.tension) || !std::isfinite(m.progress) || !std::isfinite(m.timeLeft))
        return std::nullopt;
    m.phase = static_cast<FishPhase>(phase);
    m.pulling = pulling == 1;
    return m;
}

Packet encode(const LootState& m)
{
    Packet p;
    auto w = begin(p, MessageType::LootState);
    w.u8v(static_cast<u8>(m.source));
    w.u16v(m.entity);
    w.i32v(m.x);
    w.i32v(m.y);
    w.i32v(m.z);
    w.str(m.title);
    w.u32v(m.gold);
    const size_t n = std::min<size_t>(m.items.size(), kMaxLootItems);
    w.u16v(static_cast<u16>(n));
    for (size_t i = 0; i < n; ++i)
    {
        w.u32v(m.items[i].id);
        writeSlotContent(w, m.items[i].content);
    }
    return p;
}

std::optional<LootState> decodeLootState(std::span<const u8> p)
{
    auto r = open(p, MessageType::LootState);
    if (!r) return std::nullopt;
    LootState m;
    const u8 src = r->u8v();
    if (src > static_cast<u8>(LootSource::Block)) return std::nullopt;
    m.source = static_cast<LootSource>(src);
    m.entity = r->u16v();
    m.x = r->i32v();
    m.y = r->i32v();
    m.z = r->i32v();
    m.title = r->str();
    m.gold = r->u32v();
    const u16 n = r->u16v();
    if (n > kMaxLootItems) return std::nullopt;
    m.items.resize(n);
    for (auto& it : m.items)
    {
        it.id = r->u32v();
        if (it.id == 0 || !readSlotContent(*r, it.content) || std::holds_alternative<std::monostate>(it.content)) return std::nullopt;
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

// ---- GroupLootState (v24) -----------------------------------------------------------------------
Packet encode(const GroupLootState& m)
{
    Packet p;
    auto w = begin(p, MessageType::GroupLootState);
    const size_t nb = std::min(m.boxes.size(), kMaxGroupLootBoxes);
    w.u8v(static_cast<u8>(nb));
    for (size_t b = 0; b < nb; ++b)
    {
        const GroupLootBox& box = m.boxes[b];
        w.u32v(box.id);
        w.str(box.title);
        w.f32v(box.timeLeft);
        w.u8v(box.voters);
        const size_t n = std::min(box.items.size(), kMaxLootItems);
        w.u8v(static_cast<u8>(n));
        for (size_t i = 0; i < n; ++i)
        {
            w.u32v(box.items[i].id);
            writeSlotContent(w, box.items[i].content);
            w.u8v(static_cast<u8>(box.items[i].mine));
            w.u8v(box.items[i].votes);
        }
    }
    return p;
}

std::optional<GroupLootState> decodeGroupLootState(std::span<const u8> p)
{
    auto r = open(p, MessageType::GroupLootState);
    if (!r) return std::nullopt;
    GroupLootState m;
    const u8 nb = r->u8v();
    if (nb > kMaxGroupLootBoxes) return std::nullopt;
    m.boxes.resize(nb);
    for (auto& box : m.boxes)
    {
        box.id = r->u32v();
        box.title = r->str();
        box.timeLeft = r->f32v();
        box.voters = r->u8v();
        const u8 n = r->u8v();
        if (n > kMaxLootItems || box.id == 0) return std::nullopt;
        box.items.resize(n);
        for (auto& it : box.items)
        {
            it.id = r->u32v();
            if (it.id == 0 || !readSlotContent(*r, it.content) || std::holds_alternative<std::monostate>(it.content)) return std::nullopt;
            const u8 v = r->u8v();
            if (v > static_cast<u8>(LootVote::Need)) return std::nullopt;
            it.mine = static_cast<LootVote>(v);
            it.votes = r->u8v();
        }
    }
    if (!finished(*r)) return std::nullopt;
    return m;
}

} // namespace bq::net
