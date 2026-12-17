// GameServer, Stage 13: the player market (docs/SOCIAL.md#the-market). A Broker lists goods
// server-wide for a fee, and a sale pays the seller by mail less a cut. Every change runs the
// character flush at once, so the gold, the goods, the letters and the listing are written in
// one transaction. The server is one thread, so of two buyers for one listing the first wins and
// the second is told "Already sold".
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <format>

namespace bq::sim
{

namespace
{

constexpr float kBrokerRange = 5.0f; // to use one
constexpr float kBrokerKeep = 7.0f;  // walking farther closes the window
constexpr const char* kBroker = "The Broker";
constexpr i64 kDay = 86400;

net::ActionResult fail(const net::PlayerAction& a, std::string msg) { return {a.requestId, false, std::move(msg)}; }
net::ActionResult done(const net::PlayerAction& a, std::string msg = {}) { return {a.requestId, true, std::move(msg)}; }

i64 unixNow() { return static_cast<i64>(std::time(nullptr)); }

std::string lower(std::string s)
{
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

u32 unitsOf(const SlotContent& c)
{
    const auto* st = std::get_if<ItemStack>(&c);
    return st ? std::max<u32>(1, st->count) : 1;
}

// Adds it to `inv`; false if it doesn't fit (inv is then partly changed: use a copy).
bool addTo(Inventory& inv, const SlotContent& c, const ItemDatabase& db)
{
    if (const auto* st = std::get_if<ItemStack>(&c)) return inv.add(*st, db) == 0;
    if (const auto* g = std::get_if<GearInstance>(&c)) return inv.addGear(*g);
    return true;
}

// "Iron Ore x20", "Swift Iron Sword".
std::string marketName(const SlotContent& c, const ItemDatabase& db)
{
    if (const auto* g = std::get_if<GearInstance>(&c)) return gearName(*g, db);
    if (const auto* st = std::get_if<ItemStack>(&c))
    {
        const std::string n = db.displayName(st->item, st->variant);
        return st->count > 1 ? std::format("{} x{}", n, st->count) : n;
    }
    return {};
}

// What sales are grouped by for price history: an item, "item:variant" for a part, a gear template.
std::string keyOf(const SlotContent& c)
{
    if (const auto* g = std::get_if<GearInstance>(&c)) return g->gear;
    if (const auto* st = std::get_if<ItemStack>(&c)) return st->variant.empty() ? st->item : st->item + ":" + st->variant;
    return {};
}

} // namespace

void GameServer::marketLetter(const std::string& to, const std::string& subject, const std::string& body, u64 gold, std::vector<SlotContent> items)
{
    size_t next = 0;
    while (gold > 0 || next < items.size())
    {
        persist::MailRecord m;
        m.id = m_nextMailId++;
        m.to = to;
        m.fromName = kBroker;
        m.subject = subject.substr(0, net::kMailSubjectMax);
        m.body = body.substr(0, net::kMailBodyMax);
        m.sentAt = unixNow();
        m.gold = std::min<u64>(gold, net::kMailGoldMax);
        gold -= m.gold;
        while (next < items.size() && m.items.size() < net::kMailItemsMax) m.items.push_back(std::move(items[next++]));
        const persist::MailRecord sent = m;
        putMail(std::move(m));
        mailArrived(sent);
    }
}

net::ActionResult GameServer::runMarketAction(Player& p, const net::PlayerAction& a)
{
    if (a.kind == net::ActionKind::MarketClose)
    {
        closeMarket(p);
        return done(a);
    }
    const ItemDatabase& db = m_content.items;
    const auto& cfg = m_content.config.market;
    const net::NetId bid = static_cast<net::NetId>(a.intAt(0));
    const auto vit = m_vendors.find(bid);
    const VendorDef* def = vit != m_vendors.end() ? db.vendor(vit->second.vendor) : nullptr;
    const Combatant* bc = combatantOf(bid);
    if (!def || !def->broker || !bc || bc->realm != p.realm) return fail(a, "That's not a Broker");
    if (glm::length(bc->position - p.sim.state.position) > kBrokerRange) return fail(a, "Too far away");
    if (p.account.empty()) return fail(a, "The market needs a saved character");
    p.marketOpen = bid;
    const i64 now = unixNow();

    switch (a.kind)
    {
        case net::ActionKind::MarketOpen:
            p.marketView = 0;
            sendMarketState(p);
            return done(a);

        case net::ActionKind::MarketSearch:
        {
            const std::string q = a.strAt(0);
            if (q.size() > net::kMarketQueryMax) return fail(a, std::format("Search for at most {} letters", net::kMarketQueryMax));
            const int sort = a.intAt(2), slot = a.intAt(3, -1), tierMin = a.intAt(4), tierMax = a.intAt(5);
            const i64 priceMin = a.intAt(6), priceMax = a.intAt(7);
            if (sort < 0 || sort > 2 || slot < -1 || slot > static_cast<int>(EquipSlot::Amulet) || slot == 0 || tierMin < 0 || tierMax < 0 || tierMin > 99 ||
                tierMax > 99 || priceMin < 0 || priceMax < 0 || a.strAt(1).size() > 32 || a.strAt(2).size() > 32)
                return fail(a, "That search makes no sense");
            p.marketView = 1;
            p.marketQuery = q;
            p.marketPage = static_cast<u16>(std::clamp(a.intAt(1), 0, 0xFFFF));
            p.marketFilter = {a.strAt(1), a.strAt(2), slot, tierMin, tierMax, static_cast<u64>(priceMin), static_cast<u64>(priceMax), static_cast<u8>(sort)};
            sendMarketState(p);
            return done(a);
        }

        case net::ActionKind::MarketPrices:
        {
            const int slot = a.intAt(1, -1);
            if (!Inventory::isBag(slot) || std::holds_alternative<std::monostate>(p.inv.at(slot))) return fail(a, "Pick something from your bag");
            p.marketPrices = p.inv.at(slot);
            sendMarketState(p);
            return done(a);
        }

        case net::ActionKind::MarketList:
        {
            const int slot = a.intAt(1, -1);
            const i64 count = a.intAt(2);
            const i64 price = a.intAt(3);
            const int days = a.intAt(4, cfg.defaultDays);
            if (!Inventory::isBag(slot) || std::holds_alternative<std::monostate>(p.inv.at(slot))) return fail(a, "List something from your bag");
            if (price < 1 || static_cast<u64>(price) > cfg.maxPrice) return fail(a, std::format("Price it from 1 to {} gold", cfg.maxPrice));
            if (std::find(cfg.days.begin(), cfg.days.end(), days) == cfg.days.end())
            {
                std::string offered;
                for (size_t i = 0; i < cfg.days.size(); ++i)
                    offered += (i == 0 ? "" : i + 1 == cfg.days.size() ? " or " :
                                                                         ", ") +
                        std::to_string(cfg.days[i]);
                return fail(a, std::format("List it for {} days", offered));
            }
            const auto yours = std::count_if(m_listings.begin(), m_listings.end(), [&](const auto& l)
            { return l.second.seller == p.account; });
            if (yours >= cfg.maxListings) return fail(a, std::format("You have {} listings, the most allowed", yours));

            Inventory bag = p.inv;
            SlotContent item = bag.at(slot);
            if (auto* st = std::get_if<ItemStack>(&item))
            {
                if (count < 0 || count > static_cast<i64>(st->count)) return fail(a, "You don't have that many");
                if (count > 0 && count < static_cast<i64>(st->count))
                {
                    ItemStack keep = *st;
                    keep.count -= static_cast<u32>(count);
                    st->count = static_cast<u32>(count);
                    bag.set(slot, keep);
                }
                else
                    bag.set(slot, std::monostate{});
            }
            else
                bag.set(slot, std::monostate{});
            const u64 fee = std::max<u64>(cfg.feeMin, static_cast<u64>(std::ceil(static_cast<double>(price) * cfg.feePerDay * days - 1e-9)));
            if (p.gold < fee) return fail(a, std::format("The fee is {} gold", fee));

            persist::ListingRecord l;
            l.id = m_nextListingId++;
            l.seller = p.account;
            l.sellerName = p.name;
            l.item = std::move(item);
            l.price = static_cast<u64>(price);
            l.fee = fee;
            l.listed = now;
            l.expires = now + days * kDay;
            const std::string name = marketName(l.item, db);
            p.inv = std::move(bag);
            p.inv.markAllDirty();
            takeGold(p, fee);
            p.saveDirty = p.inventorySaveDirty = true;
            m_marketOps.listings.push_back({false, l});
            m_listings[l.id] = std::move(l);
            flushCharacters(false); // the listing, the fee and the bag, in one transaction
            BQ_LOG_INFO("server", "market: {} listed {} for {} gold, {} day(s), fee {}", p.name, name, price, days, fee);
            p.marketView = 0;
            sendMarketState(p);
            return done(a, std::format("Listed {} for {} gold (fee {} gold)", name, price, fee));
        }

        case net::ActionKind::MarketCancel:
        {
            const auto it = m_listings.find(a.intAt(1));
            if (it == m_listings.end() || it->second.seller != p.account) return fail(a, "That's not one of your listings");
            const persist::ListingRecord l = it->second;
            const std::string name = marketName(l.item, db);
            std::string result = std::format("{} is back in your bag", name);
            Inventory copy = p.inv;
            if (addTo(copy, l.item, db))
            {
                p.inv = std::move(copy);
                p.inv.markAllDirty();
                p.saveDirty = p.inventorySaveDirty = true;
            }
            else
            {
                marketLetter(p.account, "Cancelled: " + name, "You took this off the market. The fee isn't refunded.", 0, {l.item});
                result = std::format("{} went to your mailbox: your bag is full", name);
            }
            m_marketOps.listings.push_back({true, l});
            m_listings.erase(it);
            flushCharacters(false);
            BQ_LOG_INFO("server", "market: {} cancelled {}", p.name, name);
            sendMarketState(p);
            return done(a, result);
        }

        case net::ActionKind::MarketBuy:
        {
            const auto it = m_listings.find(a.intAt(1));
            if (it == m_listings.end()) return fail(a, "Already sold");
            const persist::ListingRecord l = it->second;
            if (l.channel != 0) return fail(a, "That sells at its stall");
            if (l.seller == p.account) return fail(a, "That's your own listing: cancel it instead");
            if (static_cast<i64>(l.price) != static_cast<i64>(a.intAt(2, -1))) return fail(a, "That's no longer for sale at that price");
            if (p.gold < l.price) return fail(a, std::format("You need {} gold", l.price));
            const std::string name = marketName(l.item, db);
            takeGold(p, l.price);
            Inventory copy = p.inv;
            bool mailed = false;
            if (addTo(copy, l.item, db))
            {
                p.inv = std::move(copy);
                p.inv.markAllDirty();
                p.saveDirty = p.inventorySaveDirty = true;
            }
            else
            {
                marketLetter(p.account, "Bought: " + name, std::format("You bought this from {} for {} gold.", l.sellerName, l.price), 0, {l.item});
                mailed = true;
            }
            const u64 cut = static_cast<u64>(std::floor(static_cast<double>(l.price) * cfg.cut));
            const u64 proceeds = l.price - std::min(cut, l.price);
            marketLetter(l.seller, std::format("Sold: {}", name),
                std::format("{} bought your {} for {} gold. The Broker kept {} gold.", p.name, name, l.price, cut), proceeds, {});
            persist::SaleRecord s{keyOf(l.item), unitsOf(l.item), l.price, now, l.channel};
            auto& kept = m_sales[s.key];
            kept.push_back(s);
            while (kept.size() > persist::kSalesKeptPerItem) kept.pop_front();
            m_marketOps.sales.push_back(std::move(s));
            m_marketOps.listings.push_back({true, l});
            m_listings.erase(it);
            flushCharacters(false); // the buyer's gold and goods, the seller's letter, the sale: one transaction
            BQ_LOG_INFO("server", "market: {} bought {} from {} for {} gold (cut {})", p.name, name, l.sellerName, l.price, cut);
            if (Player* seller = playerByName(l.seller))
            {
                systemChat(*seller, std::format("Sold: {} for {} gold. Your gold waits at the mailbox.", name, proceeds));
                if (seller->marketOpen) sendMarketState(*seller);
            }
            sendMarketState(p);
            return done(a, mailed ? std::format("Bought {}: it went to your mailbox, your bag is full", name) : std::format("Bought {} for {} gold", name, l.price));
        }
        default: break;
    }
    return fail(a, "unknown action");
}

void GameServer::sendMarketState(Player& p)
{
    net::MarketState m;
    m.broker = p.marketOpen;
    if (p.marketOpen)
    {
        const ItemDatabase& db = m_content.items;
        const auto& cfg = m_content.config.market;
        const i64 now = unixNow();
        m.view = p.marketView;
        m.query = p.marketQuery.substr(0, net::kMarketQueryMax);
        std::vector<const persist::ListingRecord*> found;
        if (m.view == 0)
        {
            for (const auto& [_, l] : m_listings)
                if (l.seller == p.account) found.push_back(&l);
            std::sort(found.begin(), found.end(), [](const auto* a, const auto* b)
            { return a->expires != b->expires ? a->expires < b->expires : a->id < b->id; });
        }
        else
        {
            const std::string q = lower(p.marketQuery);
            const auto& f = p.marketFilter;
            m.sort = f.sort;
            for (const auto& [_, l] : m_listings)
            {
                if (l.channel != 0) continue;
                if (!q.empty() && lower(marketName(l.item, db)).find(q) == std::string::npos) continue;
                if (f.priceMin && l.price < f.priceMin) continue;
                if (f.priceMax && l.price > f.priceMax) continue;
                if (!f.category.empty() || !f.kind.empty())
                {
                    const auto kinds = tradeKinds(db, l.item);
                    if (!f.category.empty() && (kinds.empty() || kinds.front() != f.category)) continue;
                    if (!f.kind.empty() && std::find(kinds.begin(), kinds.end(), f.kind) == kinds.end()) continue;
                }
                if (f.slot > 0)
                {
                    const auto* g = std::get_if<GearInstance>(&l.item);
                    const GearDef* gd = g ? db.gear(g->gear) : nullptr;
                    if (!gd || static_cast<int>(gd->slot) != f.slot) continue;
                }
                if (f.tierMin || f.tierMax)
                {
                    const i32 t = tradeTier(db, l.item);
                    if (t == 0 || (f.tierMin && t < f.tierMin) || (f.tierMax && t > f.tierMax)) continue; // untiered things never match a tier
                }
                found.push_back(&l);
            }
            // Cheapest each first, the newest, or the soonest to run out; then the oldest listing.
            std::sort(found.begin(), found.end(), [sort = f.sort](const auto* a, const auto* b)
            {
                if (sort == 1) return a->listed != b->listed ? a->listed > b->listed : a->id > b->id; // same second: the later listing
                if (sort == 2 && a->expires != b->expires) return a->expires < b->expires;
                if (sort == 0)
                {
                    const double ea = static_cast<double>(a->price) / unitsOf(a->item), eb = static_cast<double>(b->price) / unitsOf(b->item);
                    if (ea != eb) return ea < eb;
                }
                return a->id < b->id;
            });
        }
        m.total = static_cast<u32>(found.size());
        const size_t pages = std::max<size_t>(1, (found.size() + net::kMarketPageRows - 1) / net::kMarketPageRows);
        m.page = static_cast<u16>(std::min<size_t>(p.marketPage, pages - 1));
        for (size_t i = m.page * net::kMarketPageRows; i < found.size() && m.rows.size() < net::kMarketPageRows; ++i)
        {
            const persist::ListingRecord& l = *found[i];
            m.rows.push_back({static_cast<u32>(std::clamp<i64>(l.id, 0, 0xFFFFFFFFll)), l.item, static_cast<u32>(std::min<u64>(l.price, 0xFFFFFFFFull)),
                l.sellerName.substr(0, 32), static_cast<u32>(std::clamp<i64>(l.expires - now, 0, 0xFFFFFFFFll)), l.seller == p.account});
        }
        m.yours = static_cast<u8>(std::min<i64>(255, std::count_if(m_listings.begin(), m_listings.end(), [&](const auto& l)
        { return l.second.seller == p.account; })));
        m.maxListings = static_cast<u8>(std::min(255, cfg.maxListings));
        m.feePerDay = static_cast<f32>(cfg.feePerDay);
        m.cut = static_cast<f32>(cfg.cut);
        m.feeMin = static_cast<u32>(std::min<u64>(cfg.feeMin, 0xFFFFFFFFull));
        for (const int d : cfg.days) m.days.push_back(static_cast<u8>(d));
        m.defaultDays = static_cast<u8>(cfg.defaultDays);
        if (!std::holds_alternative<std::monostate>(p.marketPrices)) // milestone 6: recent prices, newest first
        {
            SlotContent one = p.marketPrices;
            if (auto* st = std::get_if<ItemStack>(&one)) st->count = 1;
            m.historyName = marketName(one, db).substr(0, 64);
            if (const auto it = m_sales.find(keyOf(p.marketPrices)); it != m_sales.end())
                for (auto s = it->second.rbegin(); s != it->second.rend() && m.history.size() < net::kMarketHistory; ++s)
                    m.history.push_back({static_cast<u32>(std::min<u64>(s->price, 0xFFFFFFFFull)), std::max<u32>(1, s->count),
                        static_cast<u32>(std::clamp<i64>(now - s->at, 0, 0xFFFFFFFFll))});
        }
    }
    m_host.send(p.clientId, net::Channel::Control, net::encode(m), true);
}

void GameServer::closeMarket(Player& p)
{
    if (!p.marketOpen) return;
    p.marketOpen = 0;
    sendMarketState(p); // closes the window
}

void GameServer::sweepMarket()
{
    const i64 now = unixNow();
    std::vector<i64> gone;
    for (const auto& [id, l] : m_listings)
        if (l.expires <= now) gone.push_back(id);
    if (gone.empty()) return;
    for (const i64 id : gone)
    {
        const persist::ListingRecord l = m_listings.at(id);
        const std::string name = marketName(l.item, m_content.items);
        marketLetter(l.seller, "Expired: " + name, "Your listing ran out unsold. Here it is back.", 0, {l.item});
        m_marketOps.listings.push_back({true, l});
        m_listings.erase(id);
        if (Player* o = playerByName(l.seller))
        {
            systemChat(*o, std::format("Your listing of {} ran out. It waits at the mailbox.", name));
            if (o->marketOpen) sendMarketState(*o);
        }
    }
    flushCharacters(false);
    BQ_LOG_INFO("server", "market: {} listing(s) ran out and went back by mail", gone.size());
}

void GameServer::tickMarket(double now)
{
    if (now >= m_marketSweepAt)
    {
        m_marketSweepAt = now + 10.0;
        sweepMarket();
    }
    for (auto& [_, p] : m_players)
    {
        if (!p.marketOpen) continue;
        const auto vit = m_vendors.find(p.marketOpen);
        const VendorDef* def = vit != m_vendors.end() ? m_content.items.vendor(vit->second.vendor) : nullptr;
        const Combatant* bc = combatantOf(p.marketOpen);
        if (!def || !def->broker || !bc || bc->realm != p.realm || glm::length(bc->position - p.sim.state.position) > kBrokerKeep) closeMarket(p);
    }
}

void GameServer::ageMarket(i64 seconds)
{
    for (auto& [_, l] : m_listings)
    {
        l.listed -= seconds;
        l.expires -= seconds;
        m_marketOps.listings.push_back({false, l});
    }
    sweepMarket();
}

std::vector<persist::SaleRecord> GameServer::recentSales(const std::string& key) const
{
    const auto it = m_sales.find(key);
    return it == m_sales.end() ? std::vector<persist::SaleRecord>{} : std::vector<persist::SaleRecord>(it->second.begin(), it->second.end());
}

} // namespace bq::sim
