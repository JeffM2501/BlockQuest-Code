#include "bq/items/NpcMarket.h"

#include "bq/items/ItemData.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <format>

namespace bq
{

const NpcBasketItem* NpcMarketData::find(std::string_view key) const
{
    for (const auto& b : basket)
        if (b.key() == key) return &b;
    return nullptr;
}

std::optional<NpcMarketData> parseNpcMarket(std::string_view text, const ItemDatabase& db, std::string* error)
{
    auto fail = [&](std::string msg) -> std::optional<NpcMarketData>
    {
        if (error) *error = "npc_market.json: " + std::move(msg);
        return std::nullopt;
    };
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return fail("not a JSON object");
    if (!j.contains("basket") || !j["basket"].is_array()) return fail("\"basket\" must be a list");
    NpcMarketData out;
    for (const auto& e : j["basket"])
    {
        if (!e.is_object() || !e.contains("item") || !e["item"].is_string()) return fail("every basket entry needs an \"item\"");
        NpcBasketItem b;
        b.item = e["item"].get<std::string>();
        b.variant = e.value("variant", std::string());
        const long long lot = e.value("lot", 1ll), volume = e.value("daily_volume", 0ll);
        if (b.variant.empty() ? !db.item(b.item) : (!db.part(b.item) || !db.material(b.variant)))
            return fail(std::format("basket: '{}' is no stack item, or part and material", b.key()));
        if (db.valueOf(b.item, b.variant) == 0) return fail(std::format("basket: '{}' has no value", b.key()));
        if (lot < 1 || lot > 1000) return fail(std::format("basket: '{}': lot must be 1..1000", b.key()));
        if (volume < 1 || volume > 100000) return fail(std::format("basket: '{}': daily_volume must be 1..100000", b.key()));
        if (lot > volume) return fail(std::format("basket: '{}': lot is more than daily_volume", b.key()));
        if (out.find(b.key())) return fail(std::format("basket: '{}' is listed twice", b.key()));
        b.lot = static_cast<u32>(lot);
        b.dailyVolume = static_cast<u32>(volume);
        out.basket.push_back(std::move(b));
    }
    return out;
}

double referencePrice(u32 value, std::span<const double> unitPrices, double start, double low, double high, size_t window)
{
    const double v = static_cast<double>(value);
    double price = v * start;
    if (!unitPrices.empty() && window > 0)
    {
        const size_t n = std::min(window, unitPrices.size());
        std::vector<double> recent(unitPrices.end() - static_cast<std::ptrdiff_t>(n), unitPrices.end());
        std::sort(recent.begin(), recent.end());
        price = n % 2 ? recent[n / 2] : (recent[n / 2 - 1] + recent[n / 2]) * 0.5;
        price = std::clamp(price, v * low, v * high);
    }
    return std::max(1.0, price);
}

} // namespace bq
