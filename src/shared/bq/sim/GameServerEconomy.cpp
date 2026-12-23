// GameServer, Stage 6A economy: gold, player-to-player trades and vendors. See docs/SOCIAL.md.
#include "bq/sim/GameServer.h"

#include "bq/sim/AuditDetail.h"
#include "bq/core/Log.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <format>
#include <set>

namespace bq::sim
{

namespace
{

constexpr float kTradeRange = 5.0f;   // to start a trade
constexpr float kTradeKeep = 8.0f;    // walking farther apart cancels it
constexpr float kVendorRange = 5.0f;
constexpr float kVendorKeep = 7.0f;
constexpr u32 kMaxPurchases = 99;

// Stage 13: `n` purchases at `each`, less a bulk discount (at least 1 gold).
u64 bulkTotal(u32 each, u32 n, double off)
{
    return std::max<u64>(1, static_cast<u64>(std::ceil(static_cast<double>(each) * n * (1.0 - off) - 1e-9)));
}

net::ActionResult fail(const net::PlayerAction& a, std::string msg) { return {a.requestId, false, std::move(msg)}; }
net::ActionResult done(const net::PlayerAction& a, std::string msg = {}) { return {a.requestId, true, std::move(msg)}; }

// Adds every item to `inv`; false if anything doesn't fit (inv is then partly changed: use a copy).
bool addAll(Inventory& inv, const std::vector<SlotContent>& items, const ItemDatabase& db)
{
    for (const auto& c : items)
    {
        if (const auto* st = std::get_if<ItemStack>(&c))
        {
            if (inv.add(*st, db) > 0) return false;
        }
        else if (const auto* g = std::get_if<GearInstance>(&c))
        {
            if (!inv.addGear(*g)) return false;
        }
    }
    return true;
}

} // namespace

// ---- gold -------------------------------------------------------------------------------------

void GameServer::giveGold(Player& p, u64 amount, std::string_view source)
{
    if (amount == 0) return;
    const u64 before = p.gold;
    p.gold = std::min<u64>(p.gold + amount, 999'999'999'999ull);
    if (!source.empty()) m_gold.made(source, p.gold - before); // milestone 11
    p.characterSent = false; // CharacterState carries gold
    p.saveDirty = true;
}

bool GameServer::takeGold(Player& p, u64 amount, std::string_view sink)
{
    if (p.gold < amount) return false;
    p.gold -= amount;
    if (!sink.empty()) m_gold.sunk(sink, amount); // milestone 11
    p.characterSent = false;
    p.saveDirty = true;
    return true;
}

void GameServer::debugGiveGold(net::NetId player, u64 amount)
{
    if (Player* p = playerByEntity(player)) giveGold(*p, amount, "dev");
}

u64 GameServer::goldOf(net::NetId player) const
{
    if (auto it = m_byEntity.find(player); it != m_byEntity.end())
        if (auto p = m_players.find(it->second); p != m_players.end()) return p->second.gold;
    return 0;
}

std::vector<net::NetId> GameServer::vendors() const
{
    std::vector<net::NetId> out;
    for (const auto& [id, _] : m_vendors) out.push_back(id);
    return out;
}

// ---- trade ------------------------------------------------------------------------------------

void GameServer::sendTradeState(Player& p)
{
    p.trade.dirty = false;
    net::TradeState st;
    auto it = p.trade.partner ? m_players.find(p.trade.partner) : m_players.end();
    if (it == m_players.end())
    {
        st.phase = net::TradePhase::Closed;
        st.message = p.trade.closedWhy;
    }
    else
    {
        const Player& o = it->second;
        st.partner = o.name;
        st.phase = p.trade.open ? net::TradePhase::Open : p.trade.incoming ? net::TradePhase::Incoming :
                                                                             net::TradePhase::Outgoing;
        auto side = [&](const Player& x, bool mine)
        {
            net::TradeSide s;
            s.gold = x.trade.gold;
            for (size_t i = 0; i < x.trade.slots.size(); ++i)
            {
                SlotContent c = x.inv.at(x.trade.slots[i]);
                if (auto* st = std::get_if<ItemStack>(&c); st && i < x.trade.counts.size() && x.trade.counts[i] > 0) st->count = std::min(st->count, x.trade.counts[i]);
                s.items.push_back(std::move(c));
            }
            if (mine)
            {
                s.slots = x.trade.slots;
                s.counts = x.trade.counts;
            }
            s.accepted = x.trade.accepted;
            return s;
        };
        st.mine = side(p, true);
        st.theirs = side(o, false);
    }
    m_host.send(p.clientId, net::Channel::Control, net::encode(st), true);
}

void GameServer::closeTrade(Player& p, const std::string& why)
{
    if (!p.trade.partner) return;
    if (auto it = m_players.find(p.trade.partner); it != m_players.end() && it->second.trade.partner == p.clientId)
    {
        it->second.trade = {};
        it->second.trade.closedWhy = why;
        it->second.trade.dirty = true;
    }
    p.trade = {};
    p.trade.closedWhy = why;
    p.trade.dirty = true;
}

// ---- vendors ----------------------------------------------------------------------------------

net::NetId GameServer::spawnVendor(Realm& r, const std::string& vendorId, const glm::vec3& at, float yaw)
{
    const VendorDef* v = m_content.items.vendor(vendorId);
    const CreatureDef* def = v ? m_content.combat.creature(v->creature) : nullptr;
    if (!def) return 0;
    const net::NetId id = spawnCreatureAt(r, *def, at, yaw, -1);
    if (!id) return 0;
    if (Combatant* c = combatantOf(id)) c->npc = true;
    m_vendors[id] = newVendor(*v, at);
    BQ_LOG_INFO("server", "{} at {:.0f}, {:.0f}, {:.0f}", v->name, at.x, at.y, at.z);
    return id;
}

net::NetId GameServer::debugSpawnVendor(const std::string& vendorId, glm::vec2 xz)
{
    return spawnVendor(realm(kOverworld), vendorId, {xz.x, m_generator->surfaceHeight(floorToInt(xz.x), floorToInt(xz.y)) + 1.0f, xz.y}, 0.0f);
}

i64 GameServer::unixSeconds() { return static_cast<i64>(std::time(nullptr)); }

GameServer::VendorNpc GameServer::newVendor(const VendorDef& v, const glm::vec3& at)
{
    VendorNpc n{v.id, {}, m_now};
    for (const auto& e : v.sells) n.stock.push_back(e.stock);
    if (!v.resale) return n;
    n.place = std::format("{}@{},{},{}", v.id, floorToInt(at.x), floorToInt(at.y), floorToInt(at.z));
    auto it = m_savedShelves.find(n.place);
    if (it == m_savedShelves.end()) return n;
    // The saved shelf, back on server time; what ran out while the server was down is gone.
    const i64 unix = unixSeconds();
    for (auto& r : it->second)
        if (r.until > unix)
            n.resold.push_back({m_nextResale++, std::move(r.item), r.price, m_now + static_cast<double>(r.from - unix), m_now + static_cast<double>(r.until - unix)});
    const size_t was = it->second.size();
    while (n.resold.size() > v.resale->max) n.resold.erase(n.resold.begin());
    if (n.resold.size() != was) m_shelvesDirty.insert(n.place);
    m_savedShelves.erase(it);
    return n;
}

void GameServer::dropResale(u64 key)
{
    if (!key) return;
    for (auto& [_, v] : m_vendors)
        if (std::erase_if(v.resold, [&](const VendorNpc::Resold& r)
        { return r.key == key; }) &&
            !v.place.empty()) m_shelvesDirty.insert(v.place);
    for (auto& [_, p] : m_players) std::erase_if(p.buyback, [&](const Player::Buyback& b)
    { return b.resale == key; });
}

// Stage 9: dying wears every equipped piece; a piece that reaches 0 breaks and stops counting
// (Inventory::equipped leaves it out) until a smith repairs it.
void GameServer::wearOnDeath(Player& p)
{
    const auto& cfg = m_content.config.durability;
    if (!cfg.enabled || cfg.deathLoss <= 0) return;
    std::vector<std::string> broke;
    for (int i = 0; i < kEquipSlots; ++i)
    {
        const GearInstance* g = p.inv.gearAt(kEquipBase + i);
        if (!g || g->broken()) continue;
        GearInstance worn = *g;
        worn.durability = std::max(0, worn.durability - cfg.deathLoss);
        if (worn.broken()) broke.push_back(gearName(worn, m_content.items));
        p.inv.set(kEquipBase + i, std::move(worn));
    }
    p.statsDirty = true;
    for (const auto& name : broke) message(p, "Your " + name + " broke. A smith can repair it.");
}

void GameServer::sendVendorStock(Player& p, net::NetId vendor)
{
    net::VendorStock st;
    auto it = m_vendors.find(vendor);
    const VendorDef* def = it != m_vendors.end() ? m_content.items.vendor(it->second.vendor) : nullptr;
    if (def)
    {
        st.vendor = vendor;
        st.name = def->name;
        for (size_t i = 0; i < def->sells.size(); ++i)
        {
            const VendorEntry& e = def->sells[i];
            u32 price = vendorPrice(p, *def, e); // Stage 11: the standing discount; Stage 13: a wholesaler's bulk discount for one
            if (def->bulk) price = static_cast<u32>(std::min<u64>(bulkTotal(price, 1, bulkDiscount(e.count, def->bulk->per, def->bulk->step, def->bulk->most)), 0xFFFFFFFFull));
            st.items.push_back({vendorGoods(e), price, it->second.stock[i], standingBlocker(p, vendorFaction(m_content, *def), e.needsTier)});
        }
        // Stage 13: a pawn shop's resale shelf, after its own stock (VendorBuy indexes past `sells`).
        for (const auto& r : it->second.resold)
            if (r.from <= m_now && m_now < r.until && st.items.size() < net::kMaxVendorItems) st.items.push_back({r.item, r.price, 1, ""});
        st.discount = static_cast<u8>(std::lround(discountFor(p, vendorFaction(m_content, *def)) * 100.0));
        for (const auto& b : p.buyback) st.buyback.push_back({b.item, b.price});
        st.buys = def->buys;
        st.sellRate = static_cast<f32>(def->sellRate);
        st.prefers = def->prefers; // Stage 13
        st.preferRate = static_cast<f32>(def->preferRate);
        if (def->bulk)
        {
            st.bulkRate = static_cast<f32>(def->bulk->sellRate);
            st.bulkPer = static_cast<u16>(std::min<u32>(def->bulk->per, 1000));
            st.bulkStep = static_cast<f32>(def->bulk->step);
            st.bulkMost = static_cast<f32>(def->bulk->most);
        }
        if (def->standingPays) st.payBonus = st.discount; // Stage 13 milestone 4: the Artificer
        if (def->repairs && m_content.config.durability.enabled) st.repairRate = static_cast<f32>(m_content.config.durability.repairRate);
    }
    m_host.send(p.clientId, net::Channel::Control, net::encode(st), true);
}

// ---- actions ----------------------------------------------------------------------------------

net::ActionResult GameServer::runEconomyAction(Player& p, const net::PlayerAction& a)
{
    const ItemDatabase& db = m_content.items;
    switch (a.kind)
    {
        // ---- trade ----
        case net::ActionKind::TradeRequest:
        {
            if (const std::string muted = mutedText(p); !muted.empty()) return fail(a, muted); // Stage 16: by a moderator
            Player* t = playerByName(a.strAt(0));
            if (!t || t == &p) return fail(a, t ? "You can't trade with yourself" : a.strAt(0) + " is not online");
            if (t->realm != p.realm || glm::length(t->sim.state.position - p.sim.state.position) > kTradeRange) return fail(a, t->name + " is too far away");
            if (p.trade.partner || t->trade.partner) return fail(a, "One of you is already trading");
            const Combatant* me = combatantOf(p.id);
            if (!me || !me->alive() || me->inCombat(m_now)) return fail(a, "Not now");
            if (ignoring(*t, p.account)) // Stage 12: as if declined (docs/SOCIAL.md#friends-and-ignore)
            {
                systemChat(p, t->name + " declined.");
                return done(a);
            }
            p.trade = {};
            p.trade.partner = t->clientId;
            p.trade.requestedAt = m_now;
            p.trade.dirty = true;
            t->trade = {};
            t->trade.partner = p.clientId;
            t->trade.incoming = true;
            t->trade.requestedAt = m_now;
            t->trade.dirty = true;
            systemChat(*t, p.name + " wants to trade with you.");
            return done(a);
        }
        case net::ActionKind::TradeRespond:
        {
            if (!p.trade.partner || !p.trade.incoming || p.trade.open) return fail(a, "No trade request to answer");
            auto it = m_players.find(p.trade.partner);
            if (it == m_players.end())
            {
                closeTrade(p, "They left");
                return fail(a, "They left");
            }
            if (a.intAt(0) == 0)
            {
                closeTrade(p, p.name + " declined");
                return done(a);
            }
            p.trade.open = it->second.trade.open = true;
            p.trade.dirty = it->second.trade.dirty = true;
            return done(a);
        }
        case net::ActionKind::TradeOffer:
        {
            if (!p.trade.open) return fail(a, "You're not trading");
            const i32 gold = a.intAt(0);
            if (gold < 0 || static_cast<u64>(gold) > p.gold) return fail(a, "You don't have that much gold");
            // ints after the gold: (bag slot, count) pairs; count 0 offers the whole stack (v9).
            std::vector<int> slots;
            std::vector<u32> counts;
            for (size_t i = 1; i < a.ints.size(); i += 2)
            {
                const int s = a.ints[i];
                const i32 n = i + 1 < a.ints.size() ? a.ints[i + 1] : 0;
                if (!Inventory::isBag(s) || std::holds_alternative<std::monostate>(p.inv.at(s)) || n < 0) return fail(a, "Offer items from your bag");
                if (std::find(slots.begin(), slots.end(), s) != slots.end()) continue;
                u32 count = static_cast<u32>(n);
                const auto* st = std::get_if<ItemStack>(&p.inv.at(s));
                if (!st || count >= st->count) count = 0; // gear, or all of the stack
                slots.push_back(s);
                counts.push_back(count);
            }
            if (slots.size() > net::kMaxTradeSlots) return fail(a, "At most 8 items in a trade");
            p.trade.gold = static_cast<u64>(gold);
            p.trade.slots = std::move(slots);
            p.trade.counts = std::move(counts);
            // Any change makes both sides look again.
            Player& o = m_players.at(p.trade.partner);
            p.trade.accepted = o.trade.accepted = false;
            p.trade.dirty = o.trade.dirty = true;
            return done(a);
        }
        case net::ActionKind::TradeAccept:
        {
            if (!p.trade.open) return fail(a, "You're not trading");
            Player& o = m_players.at(p.trade.partner);
            p.trade.accepted = true;
            p.trade.dirty = o.trade.dirty = true;
            if (!o.trade.accepted) return done(a);

            // Both accepted: check everything again, then swap all at once (or nothing).
            // What each side hands over (a stack offered in part gives just that many).
            auto offered = [&](const Player& x)
            {
                std::vector<SlotContent> v;
                for (size_t i = 0; i < x.trade.slots.size(); ++i)
                {
                    SlotContent c = x.inv.at(x.trade.slots[i]);
                    const u32 n = i < x.trade.counts.size() ? x.trade.counts[i] : 0;
                    if (auto* st = std::get_if<ItemStack>(&c); st && n > 0)
                    {
                        if (st->count < n) c = std::monostate{}; // the stack shrank since the offer
                        else st->count = n;
                    }
                    v.push_back(std::move(c));
                }
                return v;
            };
            auto takeOffered = [](Inventory& inv, const Player& x)
            {
                for (size_t i = 0; i < x.trade.slots.size(); ++i)
                {
                    const int s = x.trade.slots[i];
                    const u32 n = i < x.trade.counts.size() ? x.trade.counts[i] : 0;
                    if (auto* st = std::get_if<ItemStack>(&inv.at(s)); st && n > 0 && n < st->count)
                    {
                        ItemStack keep = *st;
                        keep.count -= n;
                        inv.set(s, keep);
                    }
                    else inv.set(s, std::monostate{});
                }
            };
            const auto fromP = offered(p), fromO = offered(o);
            auto bad = [](const std::vector<SlotContent>& v)
            {
                return std::any_of(v.begin(), v.end(), [](const SlotContent& c)
                {
                    return std::holds_alternative<std::monostate>(c);
                });
            };
            if (bad(fromP) || bad(fromO) || p.gold < p.trade.gold || o.gold < o.trade.gold)
            {
                closeTrade(p, "The offer changed");
                return fail(a, "The offer changed");
            }
            Inventory invP = p.inv, invO = o.inv;
            takeOffered(invP, p);
            takeOffered(invO, o);
            if (!addAll(invP, fromO, db) || !addAll(invO, fromP, db))
            {
                closeTrade(p, "Not enough bag space");
                return fail(a, "Not enough bag space");
            }
            const u64 goldP = p.trade.gold, goldO = o.trade.gold;
            p.inv = std::move(invP);
            o.inv = std::move(invO);
            p.inv.markAllDirty();
            o.inv.markAllDirty();
            p.gold = p.gold - goldP + goldO;
            o.gold = o.gold - goldO + goldP;
            for (Player* x : {&p, &o})
            {
                x->characterSent = false;
                x->saveDirty = x->inventorySaveDirty = true;
            }
            m_events.emit(GameEvent::OnTrade, {{"a", static_cast<double>(p.id)}, {"b", static_cast<double>(o.id)}, {"gold_a", static_cast<double>(goldP)}, {"gold_b", static_cast<double>(goldO)}, {"items_a", static_cast<double>(fromP.size())}, {"items_b", static_cast<double>(fromO.size())}});
            BQ_LOG_INFO("server", "trade: {} gave {} gold + {} item(s), {} gave {} gold + {} item(s)", p.name, goldP, fromP.size(), o.name, goldO, fromO.size());
            audit("trade", p.account, o.account,
                auditDetail({{"gold", goldP}, {"items", auditItems(fromP, m_content.items)}, {"gold_back", goldO}, {"items_back", auditItems(fromO, m_content.items)}}));
            closeTrade(p, "Trade complete");
            flushCharacters(false); // both sides in one transaction, now
            return done(a, "Trade complete");
        }
        case net::ActionKind::TradeCancel:
            if (!p.trade.partner) return fail(a, "You're not trading");
            closeTrade(p, p.name + " cancelled");
            return done(a);

        // ---- vendors ----
        case net::ActionKind::VendorOpen:
        case net::ActionKind::VendorBuy:
        case net::ActionKind::VendorSell:
        case net::ActionKind::VendorBuyback:
        case net::ActionKind::VendorRepair:
        {
            const net::NetId vid = static_cast<net::NetId>(a.intAt(0));
            auto vit = m_vendors.find(vid);
            const Combatant* vc = combatantOf(vid);
            const VendorDef* def = vit != m_vendors.end() ? db.vendor(vit->second.vendor) : nullptr;
            if (!def || !vc || vc->realm != p.realm) return fail(a, "That's not a merchant");
            if (def->bank)
            { // a banker (Stage 9): opening it opens the bank; it sells nothing
                if (a.kind != net::ActionKind::VendorOpen) return fail(a, "That's not a merchant");
                net::PlayerAction open = a;
                open.kind = net::ActionKind::BankOpen;
                return runBankAction(p, open);
            }
            if (def->broker)
            { // a Broker (Stage 13): opening it opens the market; it sells nothing itself
                if (a.kind != net::ActionKind::VendorOpen) return fail(a, "That's not a merchant");
                net::PlayerAction open = a;
                open.kind = net::ActionKind::MarketOpen;
                return runMarketAction(p, open);
            }
            if (def->bazaar || def->stall)
            { // a Bazaar Steward or stall merchant (milestone 7): opening it opens the Bazaar window
                if (a.kind != net::ActionKind::VendorOpen) return fail(a, "That's not a merchant");
                net::PlayerAction open = a;
                open.kind = net::ActionKind::BazaarOpen;
                return runBazaarAction(p, open);
            }
            if (def->consign)
            { // the Consigner (milestone 9): opening it opens the consignment window
                if (a.kind != net::ActionKind::VendorOpen) return fail(a, "That's not a merchant");
                net::PlayerAction open = a;
                open.kind = net::ActionKind::ConsignOpen;
                return runConsignAction(p, open);
            }
            if (glm::length(vc->position - p.sim.state.position) > kVendorRange) return fail(a, "Too far away");
            p.vendorOpen = vid;
            if (a.kind == net::ActionKind::VendorOpen)
            {
                sendVendorStock(p, vid);
                m_events.emit(GameEvent::OnNpcInteracted, {{"player", static_cast<double>(p.id)}, {"npc", def->id}});
                return done(a);
            }
            std::string result;
            if (a.kind == net::ActionKind::VendorBuy)
            {
                const int idx = a.intAt(1, -1);
                const u32 n = static_cast<u32>(std::clamp(a.intAt(2, 1), 1, static_cast<int>(kMaxPurchases)));
                if (idx >= 0 && static_cast<size_t>(idx) >= def->sells.size())
                { // Stage 13: from the resale shelf, as listed (the 4th int is the price the buyer saw)
                    std::vector<VendorNpc::Resold*> shelf;
                    for (auto& r : vit->second.resold)
                        if (r.from <= m_now && m_now < r.until) shelf.push_back(&r);
                    const size_t j = static_cast<size_t>(idx) - def->sells.size();
                    if (j >= shelf.size() || static_cast<i64>(shelf[j]->price) != static_cast<i64>(a.intAt(3, -1))) return fail(a, "That's no longer for sale");
                    const VendorNpc::Resold r = *shelf[j];
                    if (p.gold < r.price) return fail(a, std::format("You need {} gold", r.price));
                    Inventory copy = p.inv;
                    if (!addAll(copy, {r.item}, db)) return fail(a, "Not enough bag space");
                    p.inv = std::move(copy);
                    p.inv.markAllDirty();
                    takeGold(p, r.price, "vendors");
                    dropResale(r.key);
                    const auto* st = std::get_if<ItemStack>(&r.item);
                    const std::string what = st ? std::format("{} x {}", st->count, db.displayName(st->item, st->variant)) :
                                                  gearName(std::get<GearInstance>(r.item), db);
                    result = std::format("Bought {} for {} gold", what, r.price);
                    sendVendorStock(p, vid);
                    return done(a, result);
                }
                if (idx < 0 || static_cast<size_t>(idx) >= def->sells.size()) return fail(a, "Not for sale");
                const VendorEntry& e = def->sells[static_cast<size_t>(idx)];
                i32& stock = vit->second.stock[static_cast<size_t>(idx)];
                if (const std::string why = standingBlocker(p, vendorFaction(m_content, *def), e.needsTier); !why.empty()) return fail(a, why);
                if (stock >= 0 && static_cast<u32>(stock) < n) return fail(a, stock == 0 ? "Sold out" : "Only " + std::to_string(stock) + " left");
                const u32 each = vendorPrice(p, *def, e);
                const StackItemDef* bridle = e.variant.empty() ? db.item(e.item) : nullptr; // Stage 15: mounts
                if (bridle && bridle->mount && p.level < bridle->mount->level)
                    return fail(a, std::format("You need level {} for {}", bridle->mount->level, bridle->name));
                // Stage 13: a wholesaler takes its bulk discount off everything bought at once.
                const u64 total = def->bulk ? bulkTotal(each, n, bulkDiscount(e.count * n, def->bulk->per, def->bulk->step, def->bulk->most)) :
                                              static_cast<u64>(each) * n;
                if (p.gold < total) return fail(a, std::format("You need {} gold", total));
                Inventory copy = p.inv;
                std::string what;
                if (!e.gear.empty()) // Stage 16: each a piece of its own
                {
                    for (u32 i = 0; i < n; ++i)
                        if (!copy.addGear(std::get<GearInstance>(vendorGoods(e, m_nextGearUid + i)))) return fail(a, "Not enough bag space");
                    m_nextGearUid += n;
                    what = (n > 1 ? std::to_string(n) + " x " : std::string()) + gearName(std::get<GearInstance>(vendorGoods(e)), db);
                }
                else
                {
                    if (copy.add({e.item, e.variant, e.count * n}, db) > 0) return fail(a, "Not enough bag space");
                    what = std::format("{} x {}", e.count * n, db.displayName(e.item, e.variant));
                }
                p.inv = std::move(copy);
                p.inv.markAllDirty();
                takeGold(p, total, bridle && bridle->mount ? "mounts" : "vendors"); // Stage 15: mounts are their own gold sink
                if (stock >= 0) stock -= static_cast<i32>(n);
                result = std::format("Bought {} for {} gold", what, total);
            }
            else if (a.kind == net::ActionKind::VendorSell)
            {
                const int slot = a.intAt(1, -1);
                if (!Inventory::isBag(slot) || std::holds_alternative<std::monostate>(p.inv.at(slot))) return fail(a, "Sell something from your bag");
                SlotContent item = p.inv.at(slot);
                // Stage 13: a store pays its prefer_rate for its own kind of goods.
                // Stage 13: a wholesaler pays more for more at once (vendorPays: the stack as sold).
                u32 n = 1;
                SlotContent sold = item;
                if (auto* st = std::get_if<ItemStack>(&sold))
                {
                    n = a.intAt(2) > 0 ? std::min<u32>(static_cast<u32>(a.intAt(2)), st->count) : st->count;
                    st->count = n;
                }
                auto rate = vendorPays(db, sold, *def);
                if (!rate) return fail(a, def->name + " doesn't buy that");
                if (def->standingPays) *rate = std::min(1.0, *rate + discountFor(p, vendorFaction(m_content, *def))); // milestone 4: more for standing
                const u32 each = sellPriceEach(db, item, *rate);
                if (auto* st = std::get_if<ItemStack>(&item))
                {
                    if (n < st->count)
                    {
                        ItemStack keep = *st;
                        keep.count -= n;
                        p.inv.set(slot, keep);
                    }
                    else
                    {
                        p.inv.set(slot, std::monostate{});
                    }
                    st->count = n;
                }
                else
                {
                    p.inv.set(slot, std::monostate{});
                }
                const u64 total = static_cast<u64>(each) * n;
                giveGold(p, total, "vendors");
                u64 resale = 0;
                if (def->resale)
                { // Stage 13: the pawn shop puts it on its shelf later, at a markup
                    const auto& rs = *def->resale;
                    auto& shelf = vit->second.resold;
                    resale = m_nextResale++;
                    const double price = std::ceil(static_cast<double>(itemValue(db, item)) * n * rs.markup);
                    shelf.push_back({resale, item, static_cast<u32>(std::clamp(price, 1.0, 2.0e9)), m_now + rs.after, m_now + rs.after + rs.lasts});
                    if (!vit->second.place.empty()) m_shelvesDirty.insert(vit->second.place); // saved with the seller's gold
                    while (shelf.size() > rs.max)
                    {
                        const u64 old = shelf.front().key;
                        shelf.erase(shelf.begin());
                        for (auto& [_, o] : m_players)
                            for (auto& b : o.buyback)
                                if (b.resale == old) b.resale = 0; // gone from the shelf: buying it back is all that's left
                    }
                }
                p.buyback.push_back({item, static_cast<u32>(std::min<u64>(total, 0xFFFFFFFFull)), resale});
                if (p.buyback.size() > net::kMaxBuyback) p.buyback.erase(p.buyback.begin());
                result = std::format("Sold for {} gold", total);
            }
            else if (a.kind == net::ActionKind::VendorRepair)
            { // Stage 9: one piece, or everything worn and in the bag; all or nothing on gold
                if (!def->repairs || !m_content.config.durability.enabled) return fail(a, def->name + " doesn't repair gear");
                const double rate = m_content.config.durability.repairRate;
                const int one = a.intAt(1, -1);
                std::vector<int> refs;
                if (one >= 0)
                {
                    if (!p.inv.gearAt(one)) return fail(a, "Pick a piece of gear");
                    refs.push_back(one);
                }
                else
                {
                    for (int i = 0; i < kEquipSlots; ++i) refs.push_back(kEquipBase + i);
                    for (int i = 0; i < kInventorySlots; ++i) refs.push_back(i);
                }
                u64 total = 0;
                int pieces = 0;
                for (int ref : refs)
                    if (const GearInstance* g = p.inv.gearAt(ref); g && g->durability < kMaxDurability)
                    {
                        total += repairCost(db, *g, rate);
                        ++pieces;
                    }
                if (pieces == 0) return fail(a, "Nothing needs repairing");
                if (p.gold < total) return fail(a, std::format("You need {} gold", total));
                takeGold(p, total, "repairs");
                for (int ref : refs)
                    if (const GearInstance* g = p.inv.gearAt(ref); g && g->durability < kMaxDurability)
                    {
                        GearInstance fixed = *g;
                        fixed.durability = kMaxDurability;
                        p.inv.set(ref, std::move(fixed));
                    }
                p.statsDirty = true;
                result = std::format("Repaired {} piece{} for {} gold", pieces, pieces == 1 ? "" : "s", total);
            }
            else
            {
                const int idx = a.intAt(1, -1);
                if (idx < 0 || static_cast<size_t>(idx) >= p.buyback.size()) return fail(a, "Nothing to buy back");
                const auto b = p.buyback[static_cast<size_t>(idx)];
                if (p.gold < b.price) return fail(a, std::format("You need {} gold", b.price));
                Inventory copy = p.inv;
                if (!addAll(copy, {b.item}, db)) return fail(a, "Not enough bag space");
                p.inv = std::move(copy);
                p.inv.markAllDirty();
                takeGold(p, b.price, "vendors");
                p.buyback.erase(p.buyback.begin() + idx);
                dropResale(b.resale); // Stage 13: off the pawn shop's shelf too
                result = "Bought back";
            }
            sendVendorStock(p, vid);
            return done(a, result);
        }
        default: break;
    }
    return fail(a, "unknown action");
}

// ---- per tick ---------------------------------------------------------------------------------

void GameServer::placeDevVendors()
{
    if (m_cfg.devVendors && !m_devVendorsPlaced)
    {
        m_devVendorsPlaced = true;
        const std::pair<const char*, glm::vec2> spots[] = {{"outpost_trader", {-6.5f, 4.5f}}, {"shrine_keeper", {-9.5f, 4.5f}}, {"banker", {-12.5f, 4.5f}}};
        for (const auto& [id, xz] : spots)
            spawnVendor(realm(kOverworld), id, {xz.x, m_generator->surfaceHeight(floorToInt(xz.x), floorToInt(xz.y)) + 1.0f, xz.y}, 0.0f);
        // Stage 10: a Temple Priest to bind at (not a merchant, so vendors() still lists three).
        if (const CreatureDef* priest = m_content.combat.creature("priest_npc"))
        {
            const glm::vec2 xz{-15.5f, 4.5f};
            if (const net::NetId pid = spawnCreatureAt(realm(kOverworld), *priest, {xz.x, m_generator->surfaceHeight(floorToInt(xz.x), floorToInt(xz.y)) + 1.0f, xz.y}, 0.0f, -1))
                if (Combatant* c = combatantOf(pid)) c->npc = true;
        }
    }
    if (m_cfg.devBroker && !m_devBrokerPlaced) // Stage 13 play test: its own flag, so the dev merchants stay three
    {
        m_devBrokerPlaced = true;
        const glm::vec2 xz{-18.5f, 4.5f};
        spawnVendor(realm(kOverworld), "broker", {xz.x, m_generator->surfaceHeight(floorToInt(xz.x), floorToInt(xz.y)) + 1.0f, xz.y}, 0.0f);
    }
    if (m_cfg.devStables && !m_devStablesPlaced) // Stage 15 play test: mounts without the walk to a town's stables
    {
        m_devStablesPlaced = true;
        const glm::vec2 xz{-21.5f, 4.5f};
        spawnVendor(realm(kOverworld), "stablemaster", {xz.x, m_generator->surfaceHeight(floorToInt(xz.x), floorToInt(xz.y)) + 1.0f, xz.y}, 0.0f);
    }
}

void GameServer::tickEconomy(double now)
{
    placeDevVendors(); // done in start(); here in case a test ticks without starting
    for (auto& [_, p] : m_players)
    {
        if (p.trade.partner)
        {
            auto it = m_players.find(p.trade.partner);
            const Combatant* me = combatantOf(p.id);
            if (it == m_players.end())
            {
                closeTrade(p, "They left");
            }
            else
            {
                Player& o = it->second;
                if (!p.trade.open && now - p.trade.requestedAt > 60.0) closeTrade(p, "The request expired");
                else if (o.realm != p.realm || glm::length(o.sim.state.position - p.sim.state.position) > kTradeKeep) closeTrade(p, "Out of range");
                else if (!me || !me->alive()) closeTrade(p, p.name + " died");
                else if (p.trade.open && me->inCombat(now)) closeTrade(p, p.name + " is in combat");
            }
        }
        if (p.vendorOpen)
        {
            const Combatant* vc = combatantOf(p.vendorOpen);
            if (!vc || vc->realm != p.realm || glm::length(vc->position - p.sim.state.position) > kVendorKeep)
            {
                p.vendorOpen = 0;
                sendVendorStock(p, 0); // closes the window
            }
        }
    }
    for (auto& [_, p] : m_players)
        if (p.trade.dirty) sendTradeState(p);
    // Vendors restock.
    for (auto& [id, v] : m_vendors)
    {
        const VendorDef* def = m_content.items.vendor(v.vendor);
        if (!def || now - v.restockedAt < def->restockSeconds) continue;
        v.restockedAt = now;
        for (size_t i = 0; i < def->sells.size() && i < v.stock.size(); ++i) v.stock[i] = def->sells[i].stock;
    }
    // Stage 13: unsold resale stock goes (the shop keeps it; its seller's buy back still works).
    for (auto& [_, v] : m_vendors)
        if (std::erase_if(v.resold, [&](const VendorNpc::Resold& r)
        {
            if (now < r.until) return false;
            for (auto& [__, p] : m_players)
                for (auto& b : p.buyback)
                    if (b.resale == r.key) b.resale = 0;
            return true;
        }) &&
            !v.place.empty())
            m_shelvesDirty.insert(v.place);
}

} // namespace bq::sim
