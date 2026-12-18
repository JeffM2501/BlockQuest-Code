// The Broker window (Stage 13 milestone 6; docs/SOCIAL.md#the-broker-window): E on a Broker opens
// the market, and it closes when you walk more than 7 blocks away (the server checks). Three tabs:
// - Browse: search by name, kind, slot, tier and highest price; sort by cheapest each, newest or
//   ending soonest; 50 a page; Buy.
// - My Listings: what you have for sale, with time left and Cancel.
// - Sell: pick a bag item, how many, the price for the lot and how long; the fee, and what the
//   same item sold for lately (MarketPrices).
#include "ClientApp.h"

#include "bq/net/SocialMessages.h"
#include "ui/UiHelpers.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>

namespace bq::client
{

namespace
{

// The Browse tab's "what kind" menu: a label, then a trade category or kind ("" = any).
struct KindChoice
{
    const char* label;
    const char* category;
    const char* kind;
};
constexpr KindChoice kKinds[] = {{"Anything", "", ""}, {"Weapons", "", "weapon"}, {"Armour", "", "armour"}, {"Tools", "", "tool"},
    {"Jewellery", "", "jewellery"}, {"Gear with affixes", "", "affixed"}, {"Any gear", "gear", ""}, {"Parts", "part", ""}, {"Materials", "material", ""},
    {"Refined goods", "refined", ""}, {"Runes", "rune", ""}, {"Consumables", "consumable", ""}, {"Props", "prop", ""}, {"Other", "misc", ""}};
constexpr const char* kSlots[] = {"Any slot", "Weapon", "Off hand", "Head", "Chest", "Legs", "Feet", "Ring", "Neck"}; // EquipSlot order
constexpr const char* kSorts[] = {"Cheapest", "Newest", "Ending soonest"};
constexpr int kTiers = 5;

u64 typedNumber(const ui::Node* n, u64 most)
{
    if (!n) return 0;
    const std::string& t = n->edit.text();
    unsigned long long v = 0;
    std::from_chars(t.data(), t.data() + t.size(), v);
    return std::min<u64>(v, most);
}

std::string timeLeft(u32 s)
{
    if (s >= 86400) return std::format("{}d {}h left", s / 86400, s % 86400 / 3600);
    if (s >= 3600) return std::format("{}h left", s / 3600);
    return std::format("{}m left", std::max<u32>(1, s / 60));
}

std::string ago(u32 s)
{
    if (s >= 86400) return std::format("{}d ago", s / 86400);
    if (s >= 3600) return std::format("{}h ago", s / 3600);
    return std::format("{}m ago", s / 60);
}

u32 unitsOf(const SlotContent& c)
{
    const auto* st = std::get_if<ItemStack>(&c);
    return st ? std::max<u32>(1, st->count) : 1;
}

} // namespace

void ClientApp::closeBrokerWindow()
{
    if (!m_game.market) return;
    m_game.market.reset();
    sendAction(net::ActionKind::MarketClose);
    m_ui.setFocus(nullptr);
}

void ClientApp::sendBrokerSearch()
{
    auto& b = m_game.broker;
    if (!m_game.market) return;
    ui::Node* r = m_ui.screen("broker");
    const ui::Node* q = r ? r->find("broker.search") : nullptr;
    const KindChoice& k = kKinds[std::clamp(b.kind, 0, static_cast<int>(std::size(kKinds)) - 1)];
    const i32 maxPrice = static_cast<i32>(typedNumber(r ? r->find("broker.maxprice") : nullptr, 0x7FFFFFFF));
    sendAction(net::ActionKind::MarketSearch,
        {static_cast<i32>(m_game.market->broker), b.page, b.sort, b.slot > 0 ? b.slot : -1, b.tier, b.tier, 0, maxPrice},
        {q ? q->edit.text() : std::string(), k.category, k.kind});
    b.searched = true;
}

void ClientApp::bindBrokerUi()
{
    ui::Node* r = m_ui.screen("broker");
    if (!r) return;
    if (ui::Node* b = r->find("broker.close")) b->onClick = [this]
    { closeBrokerWindow(); };
    const char* tabs[] = {"btab.browse", "btab.mine", "btab.sell"};
    for (int i = 0; i < 3; ++i)
        if (ui::Node* b = r->find(tabs[i])) b->onClick = [this, i]
        {
            m_game.broker.tab = i;
            if (!m_game.market) return;
            if (i == 0) sendBrokerSearch();
            else if (i == 1) sendAction(net::ActionKind::MarketOpen, {static_cast<i32>(m_game.market->broker)});
        };
    auto search = [this]
    {
        m_game.broker.page = 0;
        m_ui.setFocus(nullptr);
        sendBrokerSearch();
    };
    if (ui::Node* b = r->find("broker.go")) b->onClick = search;
    for (const char* id : {"broker.search", "broker.maxprice"})
        if (ui::Node* n = r->find(id)) n->onSubmit = [search](const std::string&)
        { search(); };
    if (ui::Node* b = r->find("broker.category")) b->onClick = [this, search]
    {
        MenuItems items;
        for (int i = 0; i < static_cast<int>(std::size(kKinds)); ++i)
            items.push_back({kKinds[i].label, [this, i, search]
            {
                m_game.broker.kind = i;
                search();
            }});
        openMenu("What kind?", std::move(items));
    };
    if (ui::Node* b = r->find("broker.slot")) b->onClick = [this, search]
    {
        MenuItems items;
        for (int i = 0; i < static_cast<int>(std::size(kSlots)); ++i)
            items.push_back({kSlots[i], [this, i, search]
            {
                m_game.broker.slot = i;
                search();
            }});
        openMenu("Worn where?", std::move(items));
    };
    if (ui::Node* b = r->find("broker.tier")) b->onClick = [this, search]
    {
        MenuItems items{{"Any tier", [this, search]
        {
            m_game.broker.tier = 0;
            search();
        }}};
        for (int t = 1; t <= kTiers; ++t)
            items.push_back({std::format("Tier {}", t), [this, t, search]
            {
                m_game.broker.tier = t;
                search();
            }});
        openMenu("Material tier", std::move(items));
    };
    if (ui::Node* b = r->find("broker.sort")) b->onClick = [this, search]
    {
        MenuItems items;
        for (int i = 0; i < static_cast<int>(std::size(kSorts)); ++i)
            items.push_back({kSorts[i], [this, i, search]
            {
                m_game.broker.sort = i;
                search();
            }});
        openMenu("Sort by", std::move(items));
    };
    if (ui::Node* b = r->find("broker.prev")) b->onClick = [this]
    {
        if (m_game.broker.page == 0) return;
        --m_game.broker.page;
        sendBrokerSearch();
    };
    if (ui::Node* b = r->find("broker.next")) b->onClick = [this]
    {
        ++m_game.broker.page;
        sendBrokerSearch();
    };
    if (ui::Node* b = r->find("broker.sell.go")) b->onClick = [this, r]
    {
        auto& s = m_game.broker;
        if (!m_game.market || s.sellSlot < 0) return toast("Pick something from your bag", true);
        const u64 price = typedNumber(r->find("broker.sell.price"), 0x7FFFFFFF);
        if (price == 0) return toast("What price for the lot?", true);
        const u64 count = typedNumber(r->find("broker.sell.count"), 0xFFFF);
        m_ui.setFocus(nullptr);
        sendAction(net::ActionKind::MarketList, {static_cast<i32>(m_game.market->broker), s.sellSlot, static_cast<i32>(count), static_cast<i32>(price), s.days});
        s.sellSlot = -1;
    };
    for (const char* id : {"broker.results", "broker.mine.list", "broker.bag", "broker.sell.days", "broker.sell.prices"})
        if (ui::Node* n = r->find(id)) n->userText.clear();
}

void ClientApp::updateBrokerUi()
{
    auto& g = m_game;
    m_ui.show("broker", g.market.has_value());
    ui::Node* r = m_ui.screen("broker");
    if (!r || !g.market) return;
    const net::MarketState& m = *g.market;
    auto& b = g.broker;
    const i32 bid = static_cast<i32>(m.broker);
    const u64 have = g.character ? g.character->gold : 0;
    if (b.days == 0 || std::find(m.days.begin(), m.days.end(), static_cast<u8>(b.days)) == m.days.end()) b.days = m.defaultDays;
    if (b.tab == 0 && !b.searched) sendBrokerSearch();

    if (ui::Node* n = r->find("broker.gold")) n->text = std::format("{} g", have);
    const char* tabs[] = {"btab.browse", "btab.mine", "btab.sell"};
    for (int i = 0; i < 3; ++i)
        if (ui::Node* t = r->find(tabs[i])) t->style = b.tab == i ? "tab_active" : "tab";
    if (ui::Node* n = r->find("broker.browse")) n->visible = b.tab == 0;
    if (ui::Node* n = r->find("broker.mine")) n->visible = b.tab == 1;
    if (ui::Node* n = r->find("broker.sell")) n->visible = b.tab == 2;

    // One row of a listing: the item, its name, seller and time left, the price, and a button.
    auto row = [&](ui::Node& list, const net::MarketRow& l, std::unique_ptr<ui::Node> button)
    {
        auto line = uih::row(8);
        auto s = uih::node(ui::NodeType::Slot, "slot");
        s->size = {36, 36};
        fillSlot(*s, l.item);
        line->add(std::move(s));
        auto col = uih::column(0);
        const auto d = describeSlot(l.item);
        auto name = uih::label(d.empty() ? "?" : d.front(), "small");
        name->size.x = 360;
        col->add(std::move(name));
        // Milestone 8: a stall's goods say where they are sold.
        auto who = uih::label(l.where.empty() ? std::format("{}, {}", l.mine ? std::string("You") : l.seller, timeLeft(l.secondsLeft)) :
                                                std::format("{}, at {}", l.mine ? std::string("You") : l.seller, l.where),
            "small", l.where.empty() ? 0x9A9A9AFFu : 0xC9B27AFFu);
        who->size.x = 360;
        col->add(std::move(who));
        line->add(std::move(col));
        auto p = uih::label(std::format("{} g", l.price), "bold", 0xF2D27AFF);
        p->size.x = 90;
        p->textAlign = ui::Align::End;
        line->add(std::move(p));
        const u32 n = unitsOf(l.item);
        auto each = uih::label(n > 1 ? std::format("{:.1f} each", static_cast<double>(l.price) / n) : "", "small", 0x9A9A9AFF);
        each->size.x = 90;
        line->add(std::move(each));
        line->add(std::move(button));
        list.add(std::move(line));
    };

    if (b.tab == 0)
    {
        if (ui::Node* n = r->find("broker.search")) n->text = "Name";
        if (ui::Node* n = r->find("broker.maxprice")) n->text = "Max price";
        if (ui::Node* n = r->find("broker.category")) n->text = kKinds[std::clamp(b.kind, 0, static_cast<int>(std::size(kKinds)) - 1)].label;
        if (ui::Node* n = r->find("broker.slot")) n->text = kSlots[std::clamp(b.slot, 0, static_cast<int>(std::size(kSlots)) - 1)];
        if (ui::Node* n = r->find("broker.tier")) n->text = b.tier ? std::format("Tier {}", b.tier) : std::string("Any tier");
        if (ui::Node* n = r->find("broker.sort")) n->text = kSorts[std::clamp(b.sort, 0, 2)];
        const bool results = m.view == 1;
        const u32 pages = results ? std::max<u32>(1, (m.total + static_cast<u32>(net::kMarketPageRows) - 1) / static_cast<u32>(net::kMarketPageRows)) : 1;
        if (results) b.page = m.page;
        if (ui::Node* n = r->find("broker.page")) n->text = results ? std::format("Page {} of {} ({} found)", m.page + 1, pages, m.total) : "";
        if (ui::Node* n = r->find("broker.prev")) n->enabled = results && m.page > 0;
        if (ui::Node* n = r->find("broker.next")) n->enabled = results && m.page + 1u < pages;
        if (ui::Node* n = r->find("broker.hint"))
            n->text = std::format("Sold anywhere, bought at any Broker (Bazaar stall goods at their stall). The seller gets the price less {:.0f}%.", m.cut * 100.0f);
        if (ui::Node* list = r->find("broker.results"))
        {
            std::string key = std::format("{}:{}:{}:{}:", m.view, m.page, m.total, have);
            for (const auto& l : m.rows) key += std::format("{}/{},", l.id, l.price);
            if (uih::changed(*list, key))
            {
                if (!results) list->add(uih::label("Searching...", "small"));
                else if (m.rows.empty()) list->add(uih::label("Nothing listed matches.", "small"));
                for (const auto& l : m.rows)
                {
                    const bool stall = !l.where.empty(); // milestone 8: bought at the stall, not here
                    auto buy = uih::button(l.mine ? "Yours" : stall ? "At stall" :
                                                                      "Buy",
                        [this, bid, id = l.id, price = l.price]
                    { sendAction(net::ActionKind::MarketBuy, {bid, static_cast<i32>(id), static_cast<i32>(price)}); }, "tab");
                    buy->enabled = !l.mine && !stall && have >= l.price;
                    buy->tooltip = l.mine ? (stall ? "Take it back at your stall" : "Cancel it under My Listings") :
                        stall             ? std::format("Sold at {}: buy it from the stall merchant there", l.where) :
                        have < l.price    ? std::format("You need {} gold", l.price) :
                                            "";
                    row(*list, l, std::move(buy));
                }
            }
        }
        return;
    }

    if (b.tab == 1)
    {
        if (ui::Node* n = r->find("broker.mine.count")) n->text = std::format("{} of {} listings. Unsold ones come back by mail when they run out.", m.yours, m.maxListings);
        if (ui::Node* list = r->find("broker.mine.list"))
        {
            std::string key = std::format("{}:", m.view);
            for (const auto& l : m.rows) key += std::format("{}/{},", l.id, l.secondsLeft / 3600);
            if (uih::changed(*list, key))
            {
                if (m.view != 0) list->add(uih::label("Loading...", "small"));
                else if (m.rows.empty()) list->add(uih::label("You have nothing for sale. List something from the Sell tab.", "small"));
                if (m.view == 0)
                    for (const auto& l : m.rows)
                    {
                        auto cancel = uih::button("Cancel", [this, bid, id = l.id]
                        { sendAction(net::ActionKind::MarketCancel, {bid, static_cast<i32>(id)}); }, "tab");
                        cancel->tooltip = "Take it back; the fee isn't refunded";
                        row(*list, l, std::move(cancel));
                    }
            }
        }
        return;
    }

    // Sell. The picked slot follows the bag: emptied, it drops.
    if (b.sellSlot >= 0 && std::holds_alternative<std::monostate>(g.inv.at(b.sellSlot))) b.sellSlot = -1;
    const SlotContent* picked = b.sellSlot >= 0 ? &g.inv.at(b.sellSlot) : nullptr;
    if (ui::Node* bag = r->find("broker.bag"))
    {
        std::string key = std::to_string(b.sellSlot) + ":";
        for (int s = 0; s < kInventorySlots; ++s)
            if (const auto* st = std::get_if<ItemStack>(&g.inv.at(s))) key += st->item + std::to_string(st->count) + ";";
            else key += std::holds_alternative<GearInstance>(g.inv.at(s)) ? "G;" : "-;";
        if (uih::changed(*bag, key))
        {
            std::unique_ptr<ui::Node> line;
            for (int s = 0; s < kInventorySlots; ++s)
            {
                if (s % 12 == 0)
                {
                    if (line) bag->add(std::move(line));
                    line = uih::row(3);
                }
                auto slot = uih::node(ui::NodeType::Slot, "slot");
                slot->size = {38, 38};
                fillSlot(*slot, g.inv.at(s));
                slot->checked = s == b.sellSlot;
                slot->enabled = !std::holds_alternative<std::monostate>(g.inv.at(s));
                slot->onClick = [this, s, bid]
                {
                    m_game.broker.sellSlot = s;
                    if (ui::Node* r2 = m_ui.screen("broker"))
                    {
                        const auto* st = std::get_if<ItemStack>(&m_game.inv.at(s));
                        if (ui::Node* n = r2->find("broker.sell.count")) n->edit.setText(st ? std::to_string(st->count) : "1");
                        if (ui::Node* n = r2->find("broker.sell.price")) n->edit.setText("");
                    }
                    sendAction(net::ActionKind::MarketPrices, {bid, s});
                };
                line->add(std::move(slot));
            }
            if (line) bag->add(std::move(line));
        }
    }
    const auto* pickedStack = picked ? std::get_if<ItemStack>(picked) : nullptr;
    if (ui::Node* n = r->find("broker.sell.name"))
    {
        const auto d = picked ? describeSlot(*picked) : std::vector<std::string>{};
        n->text = d.empty() ? std::string("Nothing picked") : d.front();
    }
    if (ui::Node* n = r->find("broker.sell.count"))
    {
        n->enabled = pickedStack && pickedStack->count > 1;
        n->text = "All";
    }
    if (ui::Node* n = r->find("broker.sell.price")) n->text = "Gold";
    if (ui::Node* days = r->find("broker.sell.days"))
        if (uih::changed(*days, std::format("{}:{}", b.days, m.days.size())))
            for (const u8 d : m.days)
                days->add(uih::button(std::format("{} day{}", d, d == 1 ? "" : "s"), [this, d]
                { m_game.broker.days = d; }, d == b.days ? "tab_active" : "tab"));
    const u64 price = typedNumber(r->find("broker.sell.price"), 0x7FFFFFFF);
    const u64 fee = std::max<u64>(m.feeMin, static_cast<u64>(std::ceil(static_cast<double>(price) * m.feePerDay * b.days - 1e-9)));
    if (ui::Node* n = r->find("broker.sell.fee"))
    {
        n->text = price ? std::format("Fee {} gold now ({:.0f}% a day, at least {}); if it sells you get {} gold.", fee, m.feePerDay * 100.0f, m.feeMin,
                              price - static_cast<u64>(std::floor(static_cast<double>(price) * m.cut))) :
                          std::format("The fee is {:.0f}% of the price a day (at least {} gold), paid now; the Broker keeps {:.0f}% of a sale.",
                              m.feePerDay * 100.0f, m.feeMin, m.cut * 100.0f);
        n->color = price && have < fee ? 0xE07A5FFFu : 0u;
    }
    if (ui::Node* prices = r->find("broker.sell.prices"))
    {
        std::string key = std::format("{}:{}:", b.sellSlot, m.historyName);
        for (const auto& s : m.history) key += std::format("{}/{},", s.price, s.count);
        if (uih::changed(*prices, key) && picked)
        {
            if (m.history.empty()) prices->add(uih::label(m.historyName.empty() ? "" : "No recent sales of " + m.historyName + ".", "small"));
            else
            {
                std::vector<double> each;
                for (const auto& s : m.history) each.push_back(static_cast<double>(s.price) / std::max<u32>(1, s.count));
                std::vector<double> sorted = each;
                std::sort(sorted.begin(), sorted.end());
                const double median = sorted.size() % 2 ? sorted[sorted.size() / 2] : (sorted[sorted.size() / 2 - 1] + sorted[sorted.size() / 2]) / 2.0;
                prices->add(uih::label(std::format("Last {} sale{} of {}: {:.1f} g each in the middle, {:.1f} to {:.1f}.", m.history.size(),
                                           m.history.size() == 1 ? "" : "s", m.historyName, median, sorted.front(), sorted.back()),
                    "small", 0x9CCB86FF));
                std::string recent;
                for (size_t i = 0; i < m.history.size() && i < 5; ++i)
                    recent += (i ? ", " : "") + std::format("{} for {} g ({})", m.history[i].count, m.history[i].price, ago(m.history[i].secondsAgo));
                prices->add(uih::label(recent, "small", 0x9A9A9AFF));
            }
        }
    }
    if (ui::Node* go = r->find("broker.sell.go"))
    {
        go->enabled = picked && price > 0 && have >= fee && m.yours < m.maxListings;
        go->tooltip = !picked ? "Pick something from your bag" : price == 0 ? "Set a price" :
            have < fee                                                      ? std::format("The fee is {} gold", fee) :
            m.yours >= m.maxListings                                        ? std::format("You have {} listings, the most allowed", m.yours) :
                                                                              "";
    }
}

} // namespace bq::client
