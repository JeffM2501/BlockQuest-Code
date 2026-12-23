// GameServer, Stage 13: the player market (docs/SOCIAL.md#the-market). A Broker lists goods
// server-wide for a fee, and a sale pays the seller by mail less a cut. Every change runs the
// character flush at once, so the gold, the goods, the letters and the listing are written in
// one transaction. The server is one thread, so of two buyers for one listing the first wins and
// the second is told "Already sold".
#include "bq/sim/GameServer.h"

#include "bq/sim/AuditDetail.h"
#include "bq/core/Clock.h"
#include "bq/core/Log.h"
#include "bq/worldgen/TownPlanner.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <format>
#include <random>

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

void GameServer::marketLetter(const std::string& to, const std::string& subject, const std::string& body, u64 gold, std::vector<SlotContent> items,
    const std::string& from)
{
    size_t next = 0;
    while (gold > 0 || next < items.size())
    {
        persist::MailRecord m;
        m.id = m_nextMailId++;
        m.to = to;
        m.fromName = from.empty() ? std::string(kBroker) : from;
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
    const bool anywhere = m_cfg.marketLoad && bid == 0; // milestone 13: the load test's bots use the market from anywhere
    if (!anywhere)
    {
        const auto vit = m_vendors.find(bid);
        const VendorDef* def = vit != m_vendors.end() ? db.vendor(vit->second.vendor) : nullptr;
        const Combatant* bc = combatantOf(bid);
        if (!def || !def->broker || !bc || bc->realm != p.realm) return fail(a, "That's not a Broker");
        if (glm::length(bc->position - p.sim.state.position) > kBrokerRange) return fail(a, "Too far away");
    }
    if (p.account.empty()) return fail(a, "The market needs a saved character");
    p.marketOpen = anywhere ? kAnyBroker : bid;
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
            if (!marketAllowance(p, false)) return fail(a, kSlowDown); // milestone 13
            takeMarketAllowance(p, false);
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
            if (!marketAllowance(p, false)) return fail(a, kSlowDown); // milestone 13: a search too
            takeMarketAllowance(p, false);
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
            if (!marketAllowance(p, true)) return fail(a, kSlowDown); // milestone 13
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
            const int yours = brokerListings(p.account); // milestone 13: counted as they come and go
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
            takeGold(p, fee, "market_fees");
            takeMarketAllowance(p, true);
            p.saveDirty = p.inventorySaveDirty = true;
            m_marketOps.listings.push_back({false, l});
            putListing(std::move(l));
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
            if (it->second.channel == 1) return fail(a, "Take it back at your stall");
            if (it->second.channel != 0) return fail(a, std::format("Take it back from the Consigner in {}", it->second.place.substr(it->second.place.find('@') + 1)));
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
            dropListing(it->first);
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
            if (l.channel == 2) return fail(a, std::format("Buy it from the Consigner in {}", l.place.substr(l.place.find('@') + 1)));
            if (l.channel != 0)
            {
                const auto s = m_stalls.find(l.place);
                return fail(a, s != m_stalls.end() ? std::format("Buy it at Stall {}, {}", s->second.number, s->second.town) : std::string("That sells at its stall"));
            }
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
            if (!npcSeller(l.seller)) // an NPC's takings leave the economy (milestones 10, 12)
                marketLetter(l.seller, std::format("Sold: {}", name),
                    std::format("{} bought your {} for {} gold. The Broker kept {} gold.", p.name, name, l.price, cut), proceeds, {});
            if (npcSeller(l.seller)) m_gold.sunk("npc_market", l.price); // milestone 11
            else m_gold.sunk("market_cuts", cut);
            marketSaleEvent(l, npcSeller(l.seller) ? l.price : cut, &p, p.name); // milestone 12
            persist::SaleRecord s{keyOf(l.item), unitsOf(l.item), l.price, now, l.channel};
            auto& kept = m_sales[s.key];
            kept.push_back(s);
            while (kept.size() > persist::kSalesKeptPerItem) kept.pop_front();
            m_marketOps.sales.push_back(std::move(s));
            m_marketOps.listings.push_back({true, l});
            dropListing(it->first);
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
        std::vector<const SearchRow*> found; // milestone 13: rows, so sorting reads side-by-side fields
        if (m.view == 0)
        {
            if (brokerListings(p.account) > 0)
                for (const SearchRow& r : m_searchRows)
                    if (r.channel == 0 && r.l->seller == p.account) found.push_back(&r);
            std::sort(found.begin(), found.end(), [](const auto* a, const auto* b)
            { return a->expires != b->expires ? a->expires < b->expires : a->id < b->id; });
        }
        else
        {
            // Milestone 13: each listing's name, kinds and tier are worked out once (marketEntry),
            // and only the rows up to the page asked for are put in order.
            const auto searchStart = Clock::now();
            const std::string q = lower(p.marketQuery);
            const auto& f = p.marketFilter;
            m.sort = f.sort;
            found.reserve(m_searchRows.size());
            for (const SearchRow& r : m_searchRows)
            {
                if (r.channel > 2) continue; // milestone 9: consigned goods show too
                if (f.priceMin && r.price < f.priceMin) continue;
                if (f.priceMax && r.price > f.priceMax) continue;
                const MarketEntry& e = r.e;
                if (!q.empty() && e.name.find(q) == std::string::npos) continue;
                if (!f.category.empty() && (e.kinds.empty() || e.kinds.front() != f.category)) continue;
                if (!f.kind.empty() && std::find(e.kinds.begin(), e.kinds.end(), f.kind) == e.kinds.end()) continue;
                if (f.slot > 0 && e.slot != f.slot) continue;
                if ((f.tierMin || f.tierMax) && (e.tier == 0 || (f.tierMin && e.tier < f.tierMin) || (f.tierMax && e.tier > f.tierMax)))
                    continue; // untiered things never match a tier
                if (r.channel == 1 && !m_stalls.contains(r.l->place)) continue; // milestone 8: stall goods show too, marked
                found.push_back(&r);
            }
            // Cheapest each first, the newest, or the soonest to run out; then the oldest listing.
            const size_t upTo = std::min(found.size(), (static_cast<size_t>(p.marketPage) + 1) * net::kMarketPageRows);
            std::partial_sort(found.begin(), found.begin() + static_cast<std::ptrdiff_t>(upTo), found.end(), [sort = f.sort](const auto* a, const auto* b)
            {
                if (sort == 1) return a->listed != b->listed ? a->listed > b->listed : a->id > b->id; // same second: the later listing
                if (sort == 2 && a->expires != b->expires) return a->expires < b->expires;
                if (sort == 0)
                {
                    const double ea = static_cast<double>(a->price) / a->e.units, eb = static_cast<double>(b->price) / b->e.units;
                    if (ea != eb) return ea < eb;
                }
                return a->id < b->id;
            });
            const double ms = secondsSince(searchStart) * 1000.0;
            ++m_marketSearches;
            m_marketSearchMs += ms;
            m_marketSearchMaxMs = std::max(m_marketSearchMaxMs, ms);
        }
        m.total = static_cast<u32>(found.size());
        const size_t pages = std::max<size_t>(1, (found.size() + net::kMarketPageRows - 1) / net::kMarketPageRows);
        m.page = static_cast<u16>(std::min<size_t>(p.marketPage, pages - 1));
        for (size_t i = m.page * net::kMarketPageRows; i < found.size() && m.rows.size() < net::kMarketPageRows; ++i)
        {
            const persist::ListingRecord& l = *found[i]->l;
            i64 ends = l.expires;
            std::string where;
            if (l.channel == 1)
                if (const auto s = m_stalls.find(l.place); s != m_stalls.end())
                {
                    ends = s->second.paidUntil; // a stall's goods last while its rent is paid
                    where = std::format("Stall {}, {}", s->second.number, s->second.town);
                }
            if (l.channel == 2) where = "the Consigner, " + l.place.substr(l.place.find('@') + 1);
            m.rows.push_back({static_cast<u32>(std::clamp<i64>(l.id, 0, 0xFFFFFFFFll)), l.item, static_cast<u32>(std::min<u64>(l.price, 0xFFFFFFFFull)),
                l.sellerName.substr(0, 32), static_cast<u32>(std::clamp<i64>(ends - now, 0, 0xFFFFFFFFll)), l.seller == p.account, std::move(where)});
        }
        m.yours = static_cast<u8>(std::min(255, brokerListings(p.account)));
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
    const auto bytes = net::encode(m);
    m_marketBytes += bytes.size(); // milestone 13: the load test reports it
    m_host.send(p.clientId, net::Channel::Control, bytes, true);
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
        if (l.channel != 1 && l.expires <= now) gone.push_back(id); // stall goods last while the rent is paid
    if (gone.empty()) return;
    for (const i64 id : gone)
    {
        const persist::ListingRecord l = m_listings.at(id);
        const std::string name = marketName(l.item, m_content.items);
        listingExpiredEvent(l); // milestone 12
        if (npcSeller(l.seller)) // milestones 10, 12: an NPC's unsold goods just go
        {
            m_marketOps.listings.push_back({true, l});
            dropListing(id);
            continue;
        }
        if (l.channel == 2) // milestone 9: consigned goods come back from the Consigner
            marketLetter(l.seller, "Unsold: " + name, std::format("Nobody bought this in {} days. Here it is back.", m_content.config.market.consignDays), 0, {l.item},
                "The Consigner");
        else
            marketLetter(l.seller, "Expired: " + name, "Your listing ran out unsold. Here it is back.", 0, {l.item});
        m_marketOps.listings.push_back({true, l});
        dropListing(id);
        if (Player* o = playerByName(l.seller))
        {
            systemChat(*o, std::format("Your listing of {} ran out. It waits at the mailbox.", name));
            if (o->marketOpen) sendMarketState(*o);
        }
    }
    for (auto& [_, o] : m_players)
        if (o.consignOpen) sendConsignState(o);
    flushCharacters(false);
    BQ_LOG_INFO("server", "market: {} listing(s) ran out and went back by mail", gone.size());
}

void GameServer::tickMarket(double now)
{
    if (now >= m_marketSweepAt)
    {
        m_marketSweepAt = now + 10.0;
        sweepMarket();
        sweepStalls(); // milestone 7: rent run out
    }
    if (m_goldHourAt == 0.0) // milestone 11: the gold ledger's hours
    {
        m_goldHourStart = now;
        m_goldHourAt = now + 3600.0;
    }
    else if (now >= m_goldHourAt)
    {
        endGoldHour();
        m_goldHourStart = now;
        m_goldHourAt = now + 3600.0;
    }
    if (m_content.config.market.npc.enabled)
    { // milestone 10: the Merchant Guild, an interval after the server starts and every interval after
        if (m_npcMarketAt == 0.0) m_npcMarketAt = now + m_content.config.market.npc.interval;
        else if (now >= m_npcMarketAt)
        {
            m_npcMarketAt = now + m_content.config.market.npc.interval;
            runNpcMarket();
        }
    }
    if (now >= m_stallShowAt)
    {
        m_stallShowAt = now + 1.0;
        sendStallShows(); // milestone 8
    }
    for (auto& [_, p] : m_players)
    {
        if (!p.marketOpen || p.marketOpen == kAnyBroker) continue;
        const auto vit = m_vendors.find(p.marketOpen);
        const VendorDef* def = vit != m_vendors.end() ? m_content.items.vendor(vit->second.vendor) : nullptr;
        const Combatant* bc = combatantOf(p.marketOpen);
        if (!def || !def->broker || !bc || bc->realm != p.realm || glm::length(bc->position - p.sim.state.position) > kBrokerKeep) closeMarket(p);
    }
    for (auto& [_, p] : m_players)
    { // milestone 7: the Bazaar window, likewise (and a stall merchant who left with the stall)
        if (!p.bazaarOpen) continue;
        const auto vit = m_vendors.find(p.bazaarOpen);
        const VendorDef* def = vit != m_vendors.end() ? m_content.items.vendor(vit->second.vendor) : nullptr;
        const Combatant* bc = combatantOf(p.bazaarOpen);
        if (!def || !(def->bazaar || def->stall) || !bc || bc->realm != p.realm || glm::length(bc->position - p.sim.state.position) > kBrokerKeep) closeBazaar(p);
    }
    for (auto& [_, p] : m_players)
    { // milestone 9: the Consigner's window, likewise
        if (!p.consignOpen) continue;
        const auto vit = m_vendors.find(p.consignOpen);
        const VendorDef* def = vit != m_vendors.end() ? m_content.items.vendor(vit->second.vendor) : nullptr;
        const Combatant* bc = combatantOf(p.consignOpen);
        if (!def || !def->consign || !bc || bc->realm != p.realm || glm::length(bc->position - p.sim.state.position) > kBrokerKeep) closeConsign(p);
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

// ---- Bazaar stalls (milestone 7; docs/SOCIAL.md#bazaar-stalls) -------------------------------
// A walled town's or city's Bazaar: a Steward rents its stalls (one per character, rent paid
// ahead), and a rented stall's merchant sells the renter's goods there for a small cut. Stall
// goods are market listings on channel 1 with the stall's place; they last while the rent is
// paid, and when it runs out (or the stall is given up) they go back by mail.

namespace
{
constexpr const char* kBazaar = "The Bazaar";
constexpr const char* kStallVendor = "stall_merchant";
constexpr float kStallTownReach = 64.0f; // a test stall post belongs to a Steward this close

std::string stallPlace(const glm::ivec3& p) { return std::format("stall@{},{},{}", p.x, p.y, p.z); }
std::string stallName(const persist::StallRecord& s) { return std::format("Stall {}, {}", s.number, s.town); }
} // namespace

net::NetId GameServer::stallMerchant(const std::string& place) const
{
    const auto it = m_stallMerchants.find(place);
    return it != m_stallMerchants.end() && combatantOf(it->second) ? it->second : 0;
}

std::string GameServer::debugAddStall(const std::string& town, glm::vec2 xz)
{
    const glm::vec3 at{xz.x, m_generator->surfaceHeight(floorToInt(xz.x), floorToInt(xz.y)) + 1.0f, xz.y};
    const std::string place = stallPlace({floorToInt(at.x), floorToInt(at.y), floorToInt(at.z)});
    m_debugStalls.push_back({town, place, at});
    m_stallPosts[place] = at;
    if (m_stalls.contains(place)) spawnStallMerchant(place, at);
    return place;
}

void GameServer::ageStalls(i64 seconds)
{
    for (auto& [_, s] : m_stalls)
    {
        s.rented -= seconds;
        s.paidUntil -= seconds;
        m_marketOps.stalls.push_back({false, s});
    }
    sweepStalls();
}

GameServer::TownBazaar GameServer::bazaarAt(const glm::vec3& pos) const
{
    TownBazaar out;
    for (const auto& d : m_debugStalls)
        if (glm::length(glm::vec2(d.at.x - pos.x, d.at.z - pos.z)) <= kStallTownReach && (out.town.empty() || out.town == d.town))
        {
            out.town = d.town;
            out.stalls.push_back({d.place, d.at});
        }
    if (!out.stalls.empty()) return out;
    const TownPlanner& planner = m_generator->placer().towns();
    if (!planner.enabled()) return out;
    const i32 x = floorToInt(pos.x), z = floorToInt(pos.z);
    for (const auto& plan : planner.plansTouching(x, z, x, z))
    {
        if (!plan || !plan->ok() || x < plan->minX || x > plan->maxX || z < plan->minZ || z > plan->maxZ) continue;
        for (const auto& part : plan->parts)
        {
            if (!part.stamp) continue;
            for (const auto& m : part.markers())
                if (const VendorDef* v = m.type == StampMarkerType::NpcAnchor ? m_content.items.vendor(m.tag) : nullptr; v && v->stall)
                    out.stalls.push_back({stallPlace(m.pos), glm::vec3(m.pos) + glm::vec3(0.5f, 0.0f, 0.5f)});
        }
        if (!out.stalls.empty())
        {
            out.town = plan->site.name;
            break;
        }
    }
    return out;
}

void GameServer::spawnStallMerchant(const std::string& place, const glm::vec3& at)
{
    if (stallMerchant(place)) return;
    if (const net::NetId id = spawnVendor(realm(kOverworld), kStallVendor, at, 0.0f)) m_stallMerchants[place] = id;
}

void GameServer::despawnStallMerchant(const std::string& place)
{
    if (const net::NetId id = stallMerchant(place))
    {
        m_scriptDespawns.push_back(id);
        m_vendors.erase(id); // its window closes on the next tick
    }
    m_stallMerchants.erase(place);
}

void GameServer::closeStall(const std::string& place, const std::string& why)
{
    const auto it = m_stalls.find(place);
    if (it == m_stalls.end()) return;
    const persist::StallRecord s = it->second;
    std::vector<SlotContent> back;
    for (auto l = m_listings.begin(); l != m_listings.end();)
    {
        if (l->second.channel != 1 || l->second.place != place)
        {
            ++l;
            continue;
        }
        back.push_back(l->second.item);
        m_marketOps.listings.push_back({true, l->second});
        const i64 gone = l->first;
        ++l;
        dropListing(gone);
    }
    marketLetter(s.renter, "Closed: " + stallName(s), why + (back.empty() ? std::string() : " Here are its goods."), 0, std::move(back), kBazaar);
    m_marketOps.stalls.push_back({true, s});
    m_stalls.erase(it);
    despawnStallMerchant(place);
    BQ_LOG_INFO("server", "bazaar: {} closed ({})", stallName(s), s.renterName);
    if (Player* o = playerByName(s.renter))
    {
        systemChat(*o, std::format("{} is closed. A letter waits at the mailbox.", stallName(s)));
        if (o->bazaarOpen) sendBazaarState(*o);
    }
}

void GameServer::sweepStalls()
{
    const i64 now = unixNow();
    std::vector<std::string> gone;
    for (const auto& [place, s] : m_stalls)
        if (s.paidUntil <= now) gone.push_back(place);
    for (const auto& place : gone) closeStall(place, "The rent ran out, so the stall was given up.");
    if (gone.empty()) return;
    flushCharacters(false);
    for (auto& [_, p] : m_players)
        if (p.bazaarOpen) sendBazaarState(p);
}

void GameServer::sendStallShows()
{
    constexpr float kStallShowRange = 160.0f; // the client draws counters and signs within 128 m
    // Each rented stall's anchor (from its place, "stall@x,y,z") and its goods, stocked order.
    struct Shown
    {
        glm::ivec3 anchor{0};
        const persist::StallRecord* stall = nullptr;
        std::vector<SlotContent> goods;
    };
    std::vector<Shown> rented;
    for (const auto& [place, s] : m_stalls)
    {
        Shown sh;
        if (std::sscanf(place.c_str(), "stall@%d,%d,%d", &sh.anchor.x, &sh.anchor.y, &sh.anchor.z) != 3) continue;
        sh.stall = &s;
        rented.push_back(std::move(sh));
    }
    if (!rented.empty())
        for (const auto& [_, l] : m_listings) // by listing id: the order they were stocked
            if (l.channel == 1)
                for (auto& sh : rented)
                    if (sh.stall->place == l.place && sh.goods.size() < net::kStallShowGoodsMax) sh.goods.push_back(l.item);
    for (auto& [_, p] : m_players)
    {
        net::StallShow m;
        if (p.realm == kOverworld)
            for (const auto& sh : rented)
            {
                const glm::vec3 at = glm::vec3(sh.anchor) + 0.5f;
                if (glm::length(glm::vec2(at.x - p.sim.state.position.x, at.z - p.sim.state.position.z)) > kStallShowRange) continue;
                if (m.stalls.size() >= net::kStallShowMax) break;
                m.stalls.push_back({sh.anchor, sh.stall->renterName, sh.goods});
            }
        net::Packet pk = net::encode(m);
        u64 hash = 1469598103934665603ull; // FNV-1a of what would be sent
        for (const u8 b : pk) hash = (hash ^ b) * 1099511628211ull;
        hash |= 1; // never 0 (0: nothing sent yet)
        if (p.stallShowHash == hash || (p.stallShowHash == 0 && m.stalls.empty())) continue; // nothing new (or nothing to clear)
        p.stallShowHash = hash;
        m_host.send(p.clientId, net::Channel::Control, std::move(pk), true);
    }
}

net::ActionResult GameServer::runBazaarAction(Player& p, const net::PlayerAction& a)
{
    if (a.kind == net::ActionKind::BazaarClose)
    {
        closeBazaar(p);
        return done(a);
    }
    const ItemDatabase& db = m_content.items;
    const auto& cfg = m_content.config.market;
    const net::NetId nid = static_cast<net::NetId>(a.intAt(0));
    const auto vit = m_vendors.find(nid);
    const VendorDef* def = vit != m_vendors.end() ? db.vendor(vit->second.vendor) : nullptr;
    const Combatant* nc = combatantOf(nid);
    if (!def || !(def->bazaar || def->stall) || !nc || nc->realm != p.realm) return fail(a, "That's not the Bazaar");
    if (glm::length(nc->position - p.sim.state.position) > kBrokerRange) return fail(a, "Too far away");
    if (p.account.empty()) return fail(a, "The Bazaar needs a saved character");
    std::string here; // the stall this merchant stands at
    if (def->stall)
    {
        for (const auto& [place, id] : m_stallMerchants)
            if (id == nid) here = place;
        if (!m_stalls.contains(here)) return fail(a, "This stall is closed");
    }
    p.bazaarOpen = nid;
    const i64 now = unixNow();
    const auto mineIt = std::find_if(m_stalls.begin(), m_stalls.end(), [&](const auto& s)
    { return s.second.renter == p.account; });
    const persist::StallRecord* mine = mineIt != m_stalls.end() ? &mineIt->second : nullptr;
    // A Steward deals with stalls of its own town.
    const TownBazaar bz = def->bazaar ? bazaarAt(nc->position) : TownBazaar{};
    const bool mineHere = mine && (def->stall ? here == mine->place : bz.town == mine->town);
    auto refresh = [this] { // every open Bazaar window: a stall's goods and renters show at its Steward too
        for (auto& [_, o] : m_players)
            if (o.bazaarOpen) sendBazaarState(o);
    };

    switch (a.kind)
    {
        case net::ActionKind::BazaarOpen:
            sendBazaarState(p);
            return done(a);

        case net::ActionKind::StallRent:
        {
            if (!def->bazaar) return fail(a, "Rent a stall from the Bazaar Steward");
            if (mine) return fail(a, std::format("You already rent {}", stallName(*mine)));
            const int number = a.intAt(1);
            const int days = a.intAt(2);
            if (number < 1 || number > static_cast<int>(bz.stalls.size())) return fail(a, "There's no such stall");
            const auto& [place, post] = bz.stalls[static_cast<size_t>(number - 1)];
            if (m_stalls.contains(place)) return fail(a, "Someone else rents that stall");
            if (days < 1 || days > cfg.stallMaxDays) return fail(a, std::format("Rent it for 1 to {} days", cfg.stallMaxDays));
            const u64 rent = cfg.stallRent * static_cast<u64>(days);
            if (p.gold < rent) return fail(a, std::format("The rent is {} gold", rent));
            takeGold(p, rent, "stall_rent");
            p.saveDirty = true;
            persist::StallRecord s{place, bz.town, static_cast<u32>(number), p.account, p.name, now, now + days * kDay};
            m_marketOps.stalls.push_back({false, s});
            m_stalls[place] = s;
            spawnStallMerchant(place, post);
            flushCharacters(false); // the rent and the stall, in one transaction
            BQ_LOG_INFO("server", "bazaar: {} rented {} for {} day(s), {} gold", p.name, stallName(s), days, rent);
            refresh();
            return done(a, std::format("You rent {} for {} day{}: {} gold", stallName(s), days, days == 1 ? "" : "s", rent));
        }

        case net::ActionKind::StallRenew:
        {
            if (!def->bazaar) return fail(a, "Renew your stall at the Bazaar Steward");
            if (!mine) return fail(a, "You rent no stall");
            if (!mineHere) return fail(a, std::format("Your stall is in {}", mine->town));
            const int days = a.intAt(1);
            if (days < 1 || days > cfg.stallMaxDays) return fail(a, std::format("Renew it for 1 to {} days", cfg.stallMaxDays));
            const i64 until = std::max(mine->paidUntil, now) + days * kDay;
            if (until - now > cfg.stallMaxDays * kDay) return fail(a, std::format("Rent is paid at most {} days ahead", cfg.stallMaxDays));
            const u64 rent = cfg.stallRent * static_cast<u64>(days);
            if (p.gold < rent) return fail(a, std::format("The rent is {} gold", rent));
            takeGold(p, rent, "stall_rent");
            p.saveDirty = true;
            persist::StallRecord& s = m_stalls.at(mine->place);
            s.paidUntil = until;
            m_marketOps.stalls.push_back({false, s});
            flushCharacters(false);
            refresh();
            return done(a, std::format("{} is paid for {} more day{}: {} gold", stallName(s), days, days == 1 ? "" : "s", rent));
        }

        case net::ActionKind::StallGiveUp:
        {
            if (!def->bazaar) return fail(a, "Give up your stall at the Bazaar Steward");
            if (!mine) return fail(a, "You rent no stall");
            if (!mineHere) return fail(a, std::format("Your stall is in {}", mine->town));
            const std::string place = mine->place, name = stallName(*mine);
            closeStall(place, "You gave up your stall. The rent isn't refunded.");
            flushCharacters(false);
            refresh();
            return done(a, std::format("You gave up {}; anything on it went to your mailbox", name));
        }

        case net::ActionKind::StallStock:
        {
            if (!mineHere) return fail(a, def->stall ? "This isn't your stall" : "You rent no stall here");
            const std::string place = mine->place;
            const int slot = a.intAt(1, -1);
            const i64 count = a.intAt(2);
            const i64 price = a.intAt(3);
            if (!marketAllowance(p, true)) return fail(a, kSlowDown); // milestone 13
            if (!Inventory::isBag(slot) || std::holds_alternative<std::monostate>(p.inv.at(slot))) return fail(a, "Stock it from your bag");
            if (price < 1 || static_cast<u64>(price) > cfg.maxPrice) return fail(a, std::format("Price it from 1 to {} gold", cfg.maxPrice));
            const auto on = std::count_if(m_listings.begin(), m_listings.end(), [&](const auto& l)
            { return l.second.channel == 1 && l.second.place == place; });
            if (on >= cfg.stallSlots) return fail(a, std::format("Your stall holds {} things", cfg.stallSlots));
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
            persist::ListingRecord l;
            l.id = m_nextListingId++;
            l.seller = p.account;
            l.sellerName = p.name;
            l.channel = 1;
            l.place = place;
            l.item = std::move(item);
            l.price = static_cast<u64>(price);
            l.listed = now;
            const std::string name = marketName(l.item, db);
            p.inv = std::move(bag);
            p.inv.markAllDirty();
            p.saveDirty = p.inventorySaveDirty = true;
            m_marketOps.listings.push_back({false, l});
            putListing(std::move(l));
            takeMarketAllowance(p, true);
            flushCharacters(false);
            refresh();
            return done(a, std::format("{} is on your stall for {} gold", name, price));
        }

        case net::ActionKind::StallTake:
        {
            if (!mineHere) return fail(a, def->stall ? "This isn't your stall" : "You rent no stall here");
            const auto it = m_listings.find(a.intAt(1));
            if (it == m_listings.end() || it->second.channel != 1 || it->second.place != mine->place) return fail(a, "That's not on your stall");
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
                marketLetter(p.account, "Taken back: " + name, "You took this off your stall.", 0, {l.item}, kBazaar);
                result = std::format("{} went to your mailbox: your bag is full", name);
            }
            m_marketOps.listings.push_back({true, l});
            dropListing(it->first);
            flushCharacters(false);
            refresh();
            return done(a, result);
        }

        case net::ActionKind::StallBuy:
        {
            if (!def->stall) return fail(a, "Buy at the stall");
            const auto it = m_listings.find(a.intAt(1));
            if (it == m_listings.end() || it->second.channel != 1 || it->second.place != here) return fail(a, "Already sold");
            const persist::ListingRecord l = it->second;
            if (l.seller == p.account) return fail(a, "That's yours: take it back instead");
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
                marketLetter(p.account, "Bought: " + name, std::format("You bought this at {}'s stall for {} gold.", l.sellerName, l.price), 0, {l.item}, kBazaar);
                mailed = true;
            }
            const u64 cut = static_cast<u64>(std::floor(static_cast<double>(l.price) * cfg.stallCut));
            const u64 proceeds = l.price - std::min(cut, l.price);
            const auto st = m_stalls.find(here);
            marketLetter(l.seller, std::format("Sold: {}", name),
                std::format("{} bought your {} at {} for {} gold. The Bazaar kept {} gold.", p.name, name, st != m_stalls.end() ? stallName(st->second) : "your stall",
                    l.price, cut),
                proceeds, {}, kBazaar);
            m_gold.sunk("market_cuts", cut);
            marketSaleEvent(l, npcSeller(l.seller) ? l.price : cut, &p, p.name); // milestone 12
            persist::SaleRecord s{keyOf(l.item), unitsOf(l.item), l.price, now, l.channel};
            auto& kept = m_sales[s.key];
            kept.push_back(s);
            while (kept.size() > persist::kSalesKeptPerItem) kept.pop_front();
            m_marketOps.sales.push_back(std::move(s));
            m_marketOps.listings.push_back({true, l});
            dropListing(it->first);
            flushCharacters(false); // the buyer's gold and goods, the seller's letter, the sale: one transaction
            BQ_LOG_INFO("server", "bazaar: {} bought {} from {} for {} gold (cut {})", p.name, name, l.sellerName, l.price, cut);
            if (Player* seller = playerByName(l.seller)) systemChat(*seller, std::format("Sold at your stall: {} for {} gold. Your gold waits at the mailbox.", name, proceeds));
            refresh();
            return done(a, mailed ? std::format("Bought {}: it went to your mailbox, your bag is full", name) : std::format("Bought {} for {} gold", name, l.price));
        }
        default: break;
    }
    return fail(a, "unknown action");
}

void GameServer::sendBazaarState(Player& p)
{
    net::BazaarState m;
    const auto vit = p.bazaarOpen ? m_vendors.find(p.bazaarOpen) : m_vendors.end();
    const VendorDef* def = vit != m_vendors.end() ? m_content.items.vendor(vit->second.vendor) : nullptr;
    const Combatant* nc = def ? combatantOf(p.bazaarOpen) : nullptr;
    if (nc && (def->bazaar || def->stall))
    {
        const auto& cfg = m_content.config.market;
        const i64 now = unixNow();
        m.npc = p.bazaarOpen;
        m.kind = def->stall ? 1 : 0;
        m.rentPerDay = static_cast<u32>(std::min<u64>(cfg.stallRent, 0xFFFFFFFFull));
        m.maxDays = static_cast<u8>(std::clamp(cfg.stallMaxDays, 1, 255));
        m.slots = static_cast<u8>(std::clamp<int>(cfg.stallSlots, 1, static_cast<int>(net::kBazaarGoodsMax)));
        m.cut = static_cast<f32>(cfg.stallCut);
        std::string here;
        if (def->stall)
            for (const auto& [place, id] : m_stallMerchants)
                if (id == p.bazaarOpen) here = place;
        const TownBazaar bz = bazaarAt(nc->position);
        m.town = bz.town.substr(0, 64);
        std::string focus;
        for (size_t i = 0; i < bz.stalls.size() && m.stalls.size() < net::kBazaarStallsMax; ++i)
        {
            const std::string& place = bz.stalls[i].first;
            if (m.kind == 1 && place != here) continue;
            net::BazaarState::Stall s;
            s.number = static_cast<u8>(std::min<size_t>(i + 1, 255));
            if (const auto it = m_stalls.find(place); it != m_stalls.end())
            {
                s.renter = it->second.renterName.substr(0, 32);
                s.secondsLeft = static_cast<u32>(std::clamp<i64>(it->second.paidUntil - now, 0, 0xFFFFFFFFll));
                s.goods = static_cast<u8>(std::count_if(m_listings.begin(), m_listings.end(), [&](const auto& l)
                { return l.second.channel == 1 && l.second.place == place; }));
                s.mine = it->second.renter == p.account;
            }
            if (m.kind == 1 || s.mine)
            {
                focus = place;
                m.focus = s.number;
            }
            m.stalls.push_back(std::move(s));
        }
        if (!focus.empty())
            for (const auto& [id, l] : m_listings)
                if (l.channel == 1 && l.place == focus && m.goods.size() < net::kBazaarGoodsMax)
                    m.goods.push_back({static_cast<u32>(id), l.item, static_cast<u32>(std::min<u64>(l.price, 0xFFFFFFFFull))});
        for (const auto& [_, s] : m_stalls)
            if (s.renter == p.account)
            {
                m.yourStall = stallName(s).substr(0, 96);
                m.yourSecondsLeft = static_cast<u32>(std::clamp<i64>(s.paidUntil - now, 0, 0xFFFFFFFFll));
            }
    }
    else
        p.bazaarOpen = 0;
    m_host.send(p.clientId, net::Channel::Control, net::encode(m), true);
}

void GameServer::closeBazaar(Player& p)
{
    if (!p.bazaarOpen) return;
    p.bazaarOpen = 0;
    sendBazaarState(p); // closes the window
}

// ---- Consignment (milestone 9; docs/SOCIAL.md#consignment) -------------------------------------
// A walled town's or city's Consigner takes goods to sell there for a cut, with nothing up front.
// They are market listings on channel 2 with the place "consign@<town>", and they last
// consign_days; unsold, they come back by mail (the market's sweep).

namespace
{
constexpr const char* kConsigner = "The Consigner";
std::string consignPlace(const std::string& town) { return "consign@" + town; }
} // namespace

net::ActionResult GameServer::runConsignAction(Player& p, const net::PlayerAction& a)
{
    if (a.kind == net::ActionKind::ConsignClose)
    {
        closeConsign(p);
        return done(a);
    }
    const ItemDatabase& db = m_content.items;
    const auto& cfg = m_content.config.market;
    const net::NetId nid = static_cast<net::NetId>(a.intAt(0));
    const auto vit = m_vendors.find(nid);
    const VendorDef* def = vit != m_vendors.end() ? db.vendor(vit->second.vendor) : nullptr;
    const Combatant* nc = combatantOf(nid);
    if (!def || !def->consign || !nc || nc->realm != p.realm) return fail(a, "That's not a Consigner");
    if (glm::length(nc->position - p.sim.state.position) > kBrokerRange) return fail(a, "Too far away");
    if (p.account.empty()) return fail(a, "Consignment needs a saved character");
    const std::string town = bazaarAt(nc->position).town;
    if (town.empty()) return fail(a, "This Consigner has no Bazaar to sell at");
    const std::string place = consignPlace(town);
    p.consignOpen = nid;
    const i64 now = unixNow();
    auto refresh = [this]
    {
        for (auto& [_, o] : m_players)
            if (o.consignOpen) sendConsignState(o);
    };

    switch (a.kind)
    {
        case net::ActionKind::ConsignOpen:
            p.consignPage = static_cast<u16>(std::clamp(a.intAt(1), 0, 0xFFFF));
            sendConsignState(p);
            return done(a);

        case net::ActionKind::ConsignLeave:
        {
            const int slot = a.intAt(1, -1);
            const i64 count = a.intAt(2);
            const i64 price = a.intAt(3);
            if (!marketAllowance(p, true)) return fail(a, kSlowDown); // milestone 13
            if (!Inventory::isBag(slot) || std::holds_alternative<std::monostate>(p.inv.at(slot))) return fail(a, "Leave something from your bag");
            if (price < 1 || static_cast<u64>(price) > cfg.maxPrice) return fail(a, std::format("Price it from 1 to {} gold", cfg.maxPrice));
            const auto left = std::count_if(m_listings.begin(), m_listings.end(), [&](const auto& l)
            { return l.second.channel == 2 && l.second.place == place && l.second.seller == p.account; });
            if (left >= cfg.consignMax) return fail(a, std::format("You have left {} things here, the most allowed", left));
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
            persist::ListingRecord l;
            l.id = m_nextListingId++;
            l.seller = p.account;
            l.sellerName = p.name;
            l.channel = 2;
            l.place = place;
            l.item = std::move(item);
            l.price = static_cast<u64>(price);
            l.listed = now;
            l.expires = now + cfg.consignDays * kDay;
            const std::string name = marketName(l.item, db);
            p.inv = std::move(bag);
            p.inv.markAllDirty();
            p.saveDirty = p.inventorySaveDirty = true;
            m_marketOps.listings.push_back({false, l});
            putListing(std::move(l));
            takeMarketAllowance(p, true);
            flushCharacters(false); // the listing and the bag, in one transaction
            BQ_LOG_INFO("server", "consign: {} left {} in {} for {} gold", p.name, name, town, price);
            refresh();
            return done(a, std::format("Left {} with the Consigner for {} gold", name, price));
        }

        case net::ActionKind::ConsignTake:
        {
            const auto it = m_listings.find(a.intAt(1));
            if (it == m_listings.end() || it->second.channel != 2 || it->second.seller != p.account) return fail(a, "That's not one of your goods here");
            if (it->second.place != place)
                return fail(a, std::format("That's with the Consigner in {}", it->second.place.substr(it->second.place.find('@') + 1)));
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
                marketLetter(p.account, "Taken back: " + name, "You took this back from the Consigner.", 0, {l.item}, kConsigner);
                result = std::format("{} went to your mailbox: your bag is full", name);
            }
            m_marketOps.listings.push_back({true, l});
            dropListing(it->first);
            flushCharacters(false);
            refresh();
            return done(a, result);
        }

        case net::ActionKind::ConsignBuy:
        {
            const auto it = m_listings.find(a.intAt(1));
            if (it == m_listings.end() || it->second.channel != 2) return fail(a, "Already sold");
            if (it->second.place != place)
                return fail(a, std::format("That sells at the Consigner in {}", it->second.place.substr(it->second.place.find('@') + 1)));
            const persist::ListingRecord l = it->second;
            if (l.seller == p.account) return fail(a, "That's yours: take it back instead");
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
                marketLetter(p.account, "Bought: " + name, std::format("You bought this from the Consigner in {} for {} gold.", town, l.price), 0, {l.item}, kConsigner);
                mailed = true;
            }
            const u64 cut = static_cast<u64>(std::floor(static_cast<double>(l.price) * cfg.consignCut));
            const u64 proceeds = l.price - std::min(cut, l.price);
            marketLetter(l.seller, std::format("Sold: {}", name),
                std::format("{} bought your {} from the Consigner in {} for {} gold. The Consigner kept {} gold.", p.name, name, town, l.price, cut), proceeds, {},
                kConsigner);
            m_gold.sunk("market_cuts", cut);
            marketSaleEvent(l, npcSeller(l.seller) ? l.price : cut, &p, p.name); // milestone 12
            persist::SaleRecord s{keyOf(l.item), unitsOf(l.item), l.price, now, l.channel};
            auto& kept = m_sales[s.key];
            kept.push_back(s);
            while (kept.size() > persist::kSalesKeptPerItem) kept.pop_front();
            m_marketOps.sales.push_back(std::move(s));
            m_marketOps.listings.push_back({true, l});
            dropListing(it->first);
            flushCharacters(false); // the buyer's gold and goods, the seller's letter, the sale: one transaction
            BQ_LOG_INFO("server", "consign: {} bought {} from {} in {} for {} gold (cut {})", p.name, name, l.sellerName, town, l.price, cut);
            if (Player* seller = playerByName(l.seller))
                systemChat(*seller, std::format("The Consigner in {} sold your {} for {} gold. Your gold waits at the mailbox.", town, name, proceeds));
            refresh();
            return done(a, mailed ? std::format("Bought {}: it went to your mailbox, your bag is full", name) : std::format("Bought {} for {} gold", name, l.price));
        }
        default: break;
    }
    return fail(a, "unknown action");
}

void GameServer::sendConsignState(Player& p)
{
    net::ConsignState m;
    const auto vit = p.consignOpen ? m_vendors.find(p.consignOpen) : m_vendors.end();
    const VendorDef* def = vit != m_vendors.end() ? m_content.items.vendor(vit->second.vendor) : nullptr;
    const Combatant* nc = def && def->consign ? combatantOf(p.consignOpen) : nullptr;
    const std::string town = nc ? bazaarAt(nc->position).town : std::string();
    if (nc && !town.empty())
    {
        const auto& cfg = m_content.config.market;
        const i64 now = unixNow();
        const std::string place = consignPlace(town);
        m.npc = p.consignOpen;
        m.town = town.substr(0, 64);
        m.cut = static_cast<f32>(cfg.consignCut);
        m.days = static_cast<u8>(std::clamp(cfg.consignDays, 1, 255));
        m.maxItems = static_cast<u8>(std::clamp(cfg.consignMax, 1, static_cast<int>(net::kConsignMineMax)));
        auto row = [&](const persist::ListingRecord& l) -> net::MarketRow
        {
            return {static_cast<u32>(std::clamp<i64>(l.id, 0, 0xFFFFFFFFll)), l.item, static_cast<u32>(std::min<u64>(l.price, 0xFFFFFFFFull)),
                l.sellerName.substr(0, 32), static_cast<u32>(std::clamp<i64>(l.expires - now, 0, 0xFFFFFFFFll)), l.seller == p.account, {}};
        };
        std::vector<const persist::ListingRecord*> here;
        for (const auto& [_, l] : m_listings)
            if (l.channel == 2 && l.place == place)
            {
                here.push_back(&l);
                if (l.seller == p.account && m.mine.size() < net::kConsignMineMax) m.mine.push_back(row(l));
            }
        // Cheapest each first, then the oldest.
        std::sort(here.begin(), here.end(), [](const auto* a, const auto* b)
        {
            const double ea = static_cast<double>(a->price) / unitsOf(a->item), eb = static_cast<double>(b->price) / unitsOf(b->item);
            return ea != eb ? ea < eb : a->id < b->id;
        });
        m.total = static_cast<u32>(here.size());
        const size_t pages = std::max<size_t>(1, (here.size() + net::kMarketPageRows - 1) / net::kMarketPageRows);
        m.page = static_cast<u16>(std::min<size_t>(p.consignPage, pages - 1));
        for (size_t i = m.page * net::kMarketPageRows; i < here.size() && m.rows.size() < net::kMarketPageRows; ++i) m.rows.push_back(row(*here[i]));
    }
    else
        p.consignOpen = 0;
    m_host.send(p.clientId, net::Channel::Control, net::encode(m), true);
}

void GameServer::closeConsign(Player& p)
{
    if (!p.consignOpen) return;
    p.consignOpen = 0;
    sendConsignState(p); // closes the window
}

// ---- The NPC market (milestone 10; docs/SOCIAL.md#the-npc-market) -------------------------------
// The Merchant Guild keeps a small server stocked and priced: it posts basket goods at Brokers
// around their reference price, and buys player listings of basket goods priced well below it.
// Its takings leave the economy; the gold it pays is new, so a day's spending is capped.

double GameServer::referencePrice(const std::string& key) const
{
    const NpcBasketItem* b = m_content.npcMarket.find(key);
    if (!b) return 0.0;
    const auto& n = m_content.config.market.npc;
    std::vector<double> units; // oldest first
    if (const auto it = m_sales.find(key); it != m_sales.end())
        for (const auto& s : it->second) units.push_back(static_cast<double>(s.price) / std::max<u32>(1, s.count));
    return bq::referencePrice(m_content.items.valueOf(b->item, b->variant), units, n.refStart, n.refMin, n.refMax, static_cast<size_t>(n.refSales));
}

GameServer::NpcMarketRun GameServer::runNpcMarket()
{
    NpcMarketRun run;
    const auto& cfg = m_content.config.market;
    const auto& n = cfg.npc;
    const NpcMarketData& data = m_content.npcMarket;
    if (data.basket.empty()) return run;
    const ItemDatabase& db = m_content.items;
    const i64 now = unixNow();
    if (m_npcDay.day != now / kDay) m_npcDay = {now / kDay};

    // Buying: player Broker listings of basket goods at or below buy_max x the reference price,
    // the best bargains first, while the day's gold and each item's volume last. These purchases
    // don't count in the price history (they would only drag it down).
    struct Bargain
    {
        i64 id = 0;
        double ratio = 0.0; // unit price / reference
    };
    std::vector<Bargain> bargains;
    for (const auto& [id, l] : m_listings)
    {
        if (l.channel != 0 || npcSeller(l.seller) || !std::holds_alternative<ItemStack>(l.item)) continue;
        const MarketEntry& e = marketEntry(l); // milestone 13: its key, worked out once
        if (!data.find(e.key)) continue;
        const double ref = referencePrice(e.key);
        if (ref <= 0.0) continue;
        const double ratio = static_cast<double>(l.price) / unitsOf(l.item) / ref;
        if (ratio <= n.buyMax + 1e-9) bargains.push_back({id, ratio});
    }
    std::sort(bargains.begin(), bargains.end(), [](const Bargain& a, const Bargain& b)
    { return a.ratio != b.ratio ? a.ratio < b.ratio : a.id < b.id; });
    for (const Bargain& bg : bargains)
    {
        const persist::ListingRecord l = m_listings.at(bg.id);
        const std::string key = keyOf(l.item);
        const NpcBasketItem* b = data.find(key);
        u32& bought = m_npcDay.bought[key];
        if (bought + unitsOf(l.item) > b->dailyVolume || m_npcDay.gold + l.price > n.dailyGold) continue;
        bought += unitsOf(l.item);
        m_npcDay.gold += l.price;
        const std::string name = marketName(l.item, db);
        const u64 cut = static_cast<u64>(std::floor(static_cast<double>(l.price) * cfg.cut));
        const u64 proceeds = l.price - std::min(cut, l.price);
        marketLetter(l.seller, std::format("Sold: {}", name),
            std::format("The {} bought your {} for {} gold. The Broker kept {} gold.", n.seller, name, l.price, cut), proceeds, {});
        m_gold.made("npc_market", proceeds); // new gold (milestone 11); the Broker's cut never existed
        marketSaleEvent(l, cut, nullptr, n.seller);                       // milestone 12
        m_marketOps.listings.push_back({true, l});
        dropListing(bg.id);
        ++run.bought;
        run.gold += l.price;
        if (Player* seller = playerByName(l.seller))
        {
            systemChat(*seller, std::format("Sold: {} for {} gold. Your gold waits at the mailbox.", name, proceeds));
            if (seller->marketOpen) sendMarketState(*seller);
        }
    }

    // Posting: a lot of each basket item at sell_min..sell_max x its reference price, while fewer
    // than max_lots of it are up and the day's volume allows.
    for (const NpcBasketItem& b : data.basket)
    {
        const std::string key = b.key();
        u32& posted = m_npcDay.posted[key];
        if (posted + b.lot > b.dailyVolume) continue;
        const auto up = std::count_if(m_listings.begin(), m_listings.end(), [&](const auto& e)
        { return e.second.seller == kNpcSeller && marketEntry(e.second).key == key; });
        if (up >= n.maxLots) continue;
        const double jitter = n.sellMin + (n.sellMax - n.sellMin) * (static_cast<double>(rollCount(0, 10000)) / 10000.0);
        persist::ListingRecord l;
        l.id = m_nextListingId++;
        l.seller = kNpcSeller;
        l.sellerName = n.seller.substr(0, 32);
        l.item = ItemStack{b.item, b.variant, b.lot};
        l.price = std::clamp<u64>(static_cast<u64>(std::llround(referencePrice(key) * b.lot * jitter)), 1, cfg.maxPrice);
        l.listed = now;
        l.expires = now + n.listDays * kDay;
        posted += b.lot;
        m_marketOps.listings.push_back({false, l});
        putListing(std::move(l));
        ++run.posted;
    }

    if (run.posted || run.bought)
    {
        flushCharacters(false);
        for (auto& [_, o] : m_players)
            if (o.marketOpen) sendMarketState(o);
    }
    BQ_LOG_INFO("server", "npc market: posted {} lot(s), bought {} for {} gold ({} of {} today)", run.posted, run.bought, run.gold, m_npcDay.gold, n.dailyGold);
    return run;
}

// ---- Gold in and out (milestone 11; docs/SOCIAL.md#gold-in-and-out) ------------------------------

void GameServer::endGoldHour()
{
    BQ_LOG_INFO("economy", "gold this hour: {}", m_gold.hour().describe());
    m_gold.endHour();
}

std::vector<std::string> GameServer::economySummary() const
{
    const int minutes = static_cast<int>((m_now - m_goldHourStart) / 60.0);
    std::vector<std::string> out{std::format("Gold since the server started: {}", m_gold.total().describe()),
        std::format("This hour ({} min): {}", std::max(0, minutes), m_gold.hour().describe())};
    const auto& last = m_gold.lastHour();
    if (!last.made.empty() || !last.sunk.empty()) out.push_back("Last hour: " + last.describe());
    u64 held = 0;
    for (const auto& [_, o] : m_players) held += o.gold;
    out.push_back(std::format("Online purses: {} gold across {} player{}. The Merchant Guild has spent {} of {} gold today.", held, m_players.size(),
        m_players.size() == 1 ? "" : "s", m_npcDay.gold, m_content.config.market.npc.dailyGold));
    return out;
}

// ---- Market events (milestone 12; docs/SOCIAL.md#scripting-the-market) -------------------------

namespace
{

const char* channelName(int channel) { return channel == 1 ? "stall" : channel == 2 ? "consign" :
                                                                                      "broker"; }

// The item fields of a market event: a stack's item, variant and count, or a gear template.
void putItem(script::ScriptTable& t, const SlotContent& c)
{
    if (const auto* g = std::get_if<GearInstance>(&c))
    {
        t["item"] = g->gear;
        t["variant"] = std::string();
        t["count"] = 1.0;
        t["gear"] = true;
        return;
    }
    const auto* st = std::get_if<ItemStack>(&c);
    t["item"] = st ? st->item : std::string();
    t["variant"] = st ? st->variant : std::string();
    t["count"] = st ? static_cast<double>(std::max<u32>(1, st->count)) : 1.0;
    t["gear"] = false;
}

} // namespace

void GameServer::marketSaleEvent(const persist::ListingRecord& l, u64 cut, const Player* buyer, const std::string& buyerName)
{
    script::ScriptTable t{{"listing", static_cast<double>(l.id)}, {"channel", std::string(channelName(l.channel))}, {"price", static_cast<double>(l.price)},
        {"cut", static_cast<double>(cut)}, {"seller", l.sellerName}, {"buyer", static_cast<double>(buyer ? buyer->id : 0)}, {"buyer_name", buyerName}};
    putItem(t, l.item);
    m_events.emit(GameEvent::OnMarketSale, std::move(t));
    // Stage 16: the audit log. An NPC has no character: its name goes in the detail.
    const SlotContent sold[] = {l.item};
    nlohmann::json d{{"items", auditItems(sold, m_content.items)}, {"price", l.price}, {"cut", cut}, {"where", channelName(l.channel)}, {"listing", l.id}};
    if (!buyer) d["other"] = buyerName;
    if (npcSeller(l.seller)) d["seller"] = l.sellerName;
    audit("sale", npcSeller(l.seller) ? std::string() : l.seller, buyer ? buyer->account : std::string(), auditDetail(d));
}

void GameServer::listingExpiredEvent(const persist::ListingRecord& l)
{
    script::ScriptTable t{{"listing", static_cast<double>(l.id)}, {"channel", std::string(channelName(l.channel))}, {"seller", l.sellerName}};
    putItem(t, l.item);
    m_events.emit(GameEvent::OnListingExpired, std::move(t));
}

// ---- Scale (milestone 13; docs/SOCIAL.md#market-limits) ------------------------------------------

bool GameServer::marketAllowance(Player& p, bool listing)
{
    const auto& cfg = m_content.config.market;
    const double burst = listing ? cfg.listBurst : cfg.searchBurst;
    const double every = listing ? cfg.listEvery : cfg.searchEvery;
    double& tokens = listing ? p.marketListTokens : p.marketSearchTokens;
    double& at = listing ? p.marketListAt : p.marketSearchAt;
    if (tokens < 0.0 || every <= 0.0) tokens = burst;
    else tokens = std::min(burst, tokens + (m_now - at) / every);
    at = m_now;
    return tokens >= 1.0;
}

void GameServer::takeMarketAllowance(Player& p, bool listing)
{
    double& tokens = listing ? p.marketListTokens : p.marketSearchTokens;
    tokens = std::max(0.0, tokens - 1.0);
}

void GameServer::putListing(persist::ListingRecord l)
{
    const i64 id = l.id;
    dropListing(id); // never in practice: ids aren't reused
    const persist::ListingRecord& kept = m_listings[id] = std::move(l);
    if (kept.channel == 0) ++m_brokerCount[kept.seller];
    SearchRow r;
    r.l = &kept;
    r.id = id;
    r.listed = kept.listed;
    r.expires = kept.expires;
    r.price = kept.price;
    r.channel = kept.channel;
    {
        const ItemDatabase& db = m_content.items;
        MarketEntry& e = r.e;
        e.name = lower(marketName(kept.item, db));
        e.key = keyOf(kept.item);
        e.kinds = tradeKinds(db, kept.item);
        e.tier = tradeTier(db, kept.item);
        if (const auto* g = std::get_if<GearInstance>(&kept.item))
            if (const GearDef* gd = db.gear(g->gear)) e.slot = static_cast<int>(gd->slot);
        e.units = unitsOf(kept.item);
    }
    m_searchAt[id] = m_searchRows.size();
    m_searchRows.push_back(std::move(r));
}

void GameServer::dropListing(i64 id)
{
    const auto it = m_listings.find(id);
    if (it == m_listings.end()) return;
    if (it->second.channel == 0)
        if (const auto c = m_brokerCount.find(it->second.seller); c != m_brokerCount.end() && --c->second <= 0) m_brokerCount.erase(c);
    if (const auto at = m_searchAt.find(id); at != m_searchAt.end())
    {
        const size_t i = at->second;
        m_searchAt.erase(at);
        if (i + 1 != m_searchRows.size())
        {
            m_searchRows[i] = std::move(m_searchRows.back());
            m_searchAt[m_searchRows[i].id] = i;
        }
        m_searchRows.pop_back();
    }
    m_listings.erase(it);
}

const GameServer::MarketEntry& GameServer::marketEntry(const persist::ListingRecord& l) const
{
    return m_searchRows[m_searchAt.at(l.id)].e;
}

int GameServer::brokerListings(const std::string& account) const
{
    const auto it = m_brokerCount.find(account);
    return it == m_brokerCount.end() ? 0 : it->second;
}

size_t GameServer::debugSeedMarket(int n, u32 seed)
{
    const ItemDatabase& db = m_content.items;
    std::vector<const StackItemDef*> stacks;
    for (const auto& d : db.items())
        if (d.value > 0) stacks.push_back(&d);
    if (stacks.empty() || n <= 0) return 0;
    std::mt19937 rng(seed);
    const auto unit = [&]
    { return static_cast<double>(rng() % 10000) / 10000.0; };
    static const char* kMetals[] = {"iron", "copper", "steel"};
    const i64 now = unixNow();
    size_t posted = 0;
    for (int i = 0; i < n; ++i)
    {
        persist::ListingRecord l;
        l.id = m_nextListingId++;
        l.seller = "#load_sellers";
        l.sellerName = "Load Sellers";
        l.listed = now - static_cast<i64>(rng() % 3600);
        l.expires = now + 3 * kDay - static_cast<i64>(rng() % 3600);
        if (rng() % 5 == 0) // a fifth are gear, for the slot and tier filters
        {
            const std::string metal = kMetals[rng() % 3];
            GearInstance g;
            g.uid = m_nextGearUid++;
            switch (rng() % 4)
            {
                case 0:
                    g.gear = "sword";
                    g.parts = {{"blade", "blade", metal}, {"hilt", "hilt", "oak"}, {"guard", "guard", metal}};
                    break;
                case 1:
                    g.gear = "helm";
                    g.parts = {{"shell", "helm_shell", metal}};
                    break;
                case 2:
                    g.gear = "chestplate";
                    g.parts = {{"plate", "chest_plate", metal}};
                    break;
                default:
                    g.gear = "ring";
                    g.parts = {{"band", "band", metal}, {"gem", "gem_setting", "ruby"}};
                    break;
            }
            if (db.gear(g.gear))
            {
                l.item = std::move(g);
                l.price = 50 + rng() % 2000;
            }
        }
        if (std::holds_alternative<std::monostate>(l.item))
        {
            const StackItemDef& d = *stacks[rng() % stacks.size()];
            const u32 count = 1 + static_cast<u32>(rng() % std::min<u32>(20, std::max<u32>(1, d.maxStack)));
            l.item = ItemStack{d.id, "", count};
            l.price = std::max<u64>(1, static_cast<u64>(std::llround(d.value * count * (0.8 + 1.2 * unit()))));
        }
        l.price = std::min<u64>(l.price, m_content.config.market.maxPrice);
        m_marketOps.listings.push_back({false, l});
        putListing(std::move(l));
        ++posted;
    }
    flushCharacters(false);
    BQ_LOG_INFO("server", "market: seeded {} listing(s) from Load Sellers ({} in all)", posted, m_listings.size());
    return posted;
}

} // namespace bq::sim
