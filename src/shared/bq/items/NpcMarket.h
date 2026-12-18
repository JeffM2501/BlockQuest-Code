#pragma once
// The NPC market (Stage 13 milestone 10; docs/SOCIAL.md#the-npc-market): what the Merchant Guild
// posts at Brokers and buys from them, and the reference price it trades around.
#include "bq/core/Types.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bq
{

class ItemDatabase;

// One item the market deals in (assets:/data/market/npc_market.json "basket"): a stack item, or
// a part made of `variant`. It is posted `lot` at a time, and at most `daily_volume` of it is
// posted, and at most that many bought, in a server day.
struct NpcBasketItem
{
    std::string item, variant;
    u32 lot = 1;          // 1..1000
    u32 dailyVolume = 0;  // 1..100000
    std::string key() const { return variant.empty() ? item : item + ":" + variant; } // the price history's key
};

struct NpcMarketData
{
    std::vector<NpcBasketItem> basket;
    const NpcBasketItem* find(std::string_view key) const;
};

// Parses npc_market.json, checking every entry against `db`. nullopt with `error` on bad data.
std::optional<NpcMarketData> parseNpcMarket(std::string_view json, const ItemDatabase& db, std::string* error = nullptr);

// A unit's reference price: with no sales, `value` x `start`; otherwise the median unit price of
// the newest `window` sales (`unitPrices` oldest first), kept within `low` x and `high` x `value`.
// At least 1 gold.
double referencePrice(u32 value, std::span<const double> unitPrices, double start, double low, double high, size_t window);

} // namespace bq
