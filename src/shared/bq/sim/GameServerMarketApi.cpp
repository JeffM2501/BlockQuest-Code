// Stage 13 milestone 12 (docs/SOCIAL.md#scripting-the-market): Lua for the market. bq.market reads
// reference prices and recent sales, and posts Broker listings as a named NPC seller. The events
// (OnMarketSale, OnListingExpired) are emitted in GameServerMarket.cpp.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"

#include <sol/sol.hpp>

#include <algorithm>
#include <cctype>
#include <ctime>
#include <format>

namespace bq::sim
{

namespace
{
constexpr size_t kSellerMax = 32; // an NPC seller's name ("Temple Stores")

// An NPC seller's account: '#' and the name folded ("Temple Stores" -> "#temple stores").
std::string npcAccount(const std::string& name)
{
    std::string a = "#";
    for (char c : name) a += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return a;
}

std::string saleKey(const std::string& item, const std::string& variant) { return variant.empty() ? item : item + ":" + variant; }
} // namespace

void GameServer::bindMarketApi()
{
    sol::state& lua = m_scripts->lua();
    sol::table bq = lua["bq"];
    sol::table market = lua.create_table();
    bq["market"] = market;
    const ItemDatabase& db = m_content.items;

    // bq.market.reference(item [, variant]) -> gold per unit | nil: the Merchant Guild's reference
    // price (milestone 10); nil for an item outside its basket.
    market.set_function("reference", [this](const std::string& item, sol::optional<std::string> variant) -> sol::object
    {
        const double ref = referencePrice(saleKey(item, variant.value_or("")));
        return ref > 0.0 ? sol::make_object(m_scripts->lua(), ref) : sol::make_object(m_scripts->lua(), sol::lua_nil);
    });

    // bq.market.sales(item [, variant]) -> { {count, price, at, channel}, ... }: its newest sales
    // (at most 20), oldest first. Gear goes by its template id.
    market.set_function("sales", [this](const std::string& item, sol::optional<std::string> variant)
    {
        sol::table out = m_scripts->lua().create_table();
        if (const auto it = m_sales.find(saleKey(item, variant.value_or(""))); it != m_sales.end())
        {
            int i = 1;
            for (const auto& s : it->second)
                out[i++] = m_scripts->lua().create_table_with("count", s.count, "price", static_cast<double>(s.price), "at", static_cast<double>(s.at), "channel",
                    s.channel == 1 ? "stall" : s.channel == 2 ? "consign" :
                                                                "broker");
        }
        return out;
    });

    // bq.market.post(seller, item, count, price [, {variant, days}]) -> listing id | nil, why.
    //   A Broker listing by an NPC seller: no fee; what players pay for it sinks; unsold, it just
    //   goes. Bad arguments are errors; a full market is not.
    market.set_function("post", [this, &db](const std::string& seller, const std::string& item, double count, double price, sol::optional<sol::table> opts) -> std::tuple<sol::object, sol::object>
    {
        sol::state& L = m_scripts->lua();
        const auto& cfg = m_content.config.market;
        if (seller.empty() || seller.size() > kSellerMax) throw sol::error(std::format("bq.market.post: seller must be 1..{} bytes", kSellerMax));
        std::string variant;
        int days = cfg.npc.listDays;
        if (opts)
        {
            variant = opts->get_or("variant", std::string());
            days = static_cast<int>(opts->get_or("days", static_cast<double>(days)));
        }
        const bool known = variant.empty() ? db.item(item) != nullptr : (db.part(item) && db.material(variant));
        if (!known) throw sol::error("bq.market.post: unknown item '" + saleKey(item, variant) + "'");
        const u32 most = variant.empty() ? db.maxStack(item) : 1u;
        if (count < 1 || count > most || count != static_cast<double>(static_cast<u32>(count)))
            throw sol::error(std::format("bq.market.post: {} count must be 1..{}", item, most));
        if (price < 1 || price > static_cast<double>(cfg.maxPrice) || price != static_cast<double>(static_cast<u64>(price)))
            throw sol::error(std::format("bq.market.post: price must be a whole 1..{}", cfg.maxPrice));
        if (days < 1 || days > 30) throw sol::error("bq.market.post: days must be 1..30");
        const std::string account = npcAccount(seller);
        const auto mine = std::count_if(m_listings.begin(), m_listings.end(), [&](const auto& e)
        { return e.second.seller == account; });
        if (mine >= 200) return {sol::make_object(L, sol::lua_nil), sol::make_object(L, std::string("that seller has 200 listings up"))};
        const i64 now = static_cast<i64>(std::time(nullptr));
        persist::ListingRecord l;
        l.id = m_nextListingId++;
        l.seller = account;
        l.sellerName = seller;
        l.item = ItemStack{item, variant, static_cast<u32>(count)};
        l.price = static_cast<u64>(price);
        l.listed = now;
        l.expires = now + static_cast<i64>(days) * 86400;
        const i64 id = l.id;
        m_marketOps.listings.push_back({false, l});
        m_listings[id] = std::move(l);
        flushCharacters(false);
        BQ_LOG_INFO("script", "market: {} posted {} x{} for {} gold (listing {})", seller, saleKey(item, variant), count, price, id);
        return {sol::make_object(L, static_cast<double>(id)), sol::make_object(L, sol::lua_nil)};
    });

    // bq.market.cancel(listing) -> true | false: takes an NPC's listing down (false for a
    // player's listing, or none).
    market.set_function("cancel", [this](double id) -> bool
    {
        const auto it = m_listings.find(static_cast<i64>(id));
        if (it == m_listings.end() || !npcSeller(it->second.seller)) return false;
        m_marketOps.listings.push_back({true, it->second});
        m_listings.erase(it);
        flushCharacters(false);
        return true;
    });

    // bq.market.listings([seller]) -> { {id, seller, channel, item, variant, count, price, expires}, ... }:
    // NPC sellers' listings (that seller's, or every NPC's), by id.
    market.set_function("listings", [this](sol::optional<std::string> seller)
    {
        sol::state& L = m_scripts->lua();
        sol::table out = L.create_table();
        int i = 1;
        const std::string account = seller ? npcAccount(*seller) : std::string();
        for (const auto& [id, l] : m_listings)
        {
            if (!npcSeller(l.seller) || (seller && l.seller != account)) continue;
            const auto* st = std::get_if<ItemStack>(&l.item);
            if (!st) continue;
            sol::table t = L.create_table();
            t["id"] = static_cast<double>(id);
            t["seller"] = l.sellerName;
            t["channel"] = "broker";
            t["item"] = st->item;
            t["variant"] = st->variant;
            t["count"] = st->count;
            t["price"] = static_cast<double>(l.price);
            t["expires"] = static_cast<double>(l.expires);
            out[i++] = t;
        }
        return out;
    });
}

} // namespace bq::sim
