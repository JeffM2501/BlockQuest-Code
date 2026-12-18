// The Consigner's window (Stage 13 milestone 9; docs/SOCIAL.md#consignment): E on a Consigner
// opens it, and it closes when you walk more than 7 blocks away (the server checks). Two tabs:
// - For Sale: everything left with this Consigner, cheapest each first, 50 a page; Buy.
// - Your Goods: what you left here, with Take back, and leaving more from the bag at a price.
#include "ClientApp.h"

#include "bq/net/SocialMessages.h"
#include "ui/UiHelpers.h"

#include <algorithm>
#include <charconv>
#include <format>

namespace bq::client
{

namespace
{

u64 typedGold(const ui::Node* n, u64 most)
{
    if (!n) return 0;
    const std::string& t = n->edit.text();
    unsigned long long v = 0;
    std::from_chars(t.data(), t.data() + t.size(), v);
    return std::min<u64>(v, most);
}

u32 unitsOf(const SlotContent& c)
{
    const auto* st = std::get_if<ItemStack>(&c);
    return st ? std::max<u32>(1, st->count) : 1;
}

std::string daysLeft(u32 s)
{
    if (s >= 86400) return std::format("{}d {}h left", s / 86400, s % 86400 / 3600);
    if (s >= 3600) return std::format("{}h left", s / 3600);
    return std::format("{}m left", std::max<u32>(1, s / 60));
}

} // namespace

void ClientApp::closeConsignWindow()
{
    if (!m_game.consign) return;
    m_game.consign.reset();
    sendAction(net::ActionKind::ConsignClose);
    m_ui.setFocus(nullptr);
}

void ClientApp::bindConsignUi()
{
    ui::Node* r = m_ui.screen("consign");
    if (!r) return;
    if (ui::Node* b = r->find("consign.close")) b->onClick = [this]
    { closeConsignWindow(); };
    const char* tabs[] = {"ctab.sale", "ctab.mine"};
    for (int i = 0; i < 2; ++i)
        if (ui::Node* b = r->find(tabs[i])) b->onClick = [this, i]
        { m_game.consignUi.tab = i; };
    auto page = [this](int step)
    {
        if (!m_game.consign) return;
        const int to = std::max(0, static_cast<int>(m_game.consign->page) + step);
        sendAction(net::ActionKind::ConsignOpen, {static_cast<i32>(m_game.consign->npc), to});
    };
    if (ui::Node* b = r->find("consign.prev")) b->onClick = [page]
    { page(-1); };
    if (ui::Node* b = r->find("consign.next")) b->onClick = [page]
    { page(1); };
    if (ui::Node* b = r->find("consign.leave.go")) b->onClick = [this, r]
    {
        auto& u = m_game.consignUi;
        if (!m_game.consign || u.leaveSlot < 0) return toast("Pick something from your bag", true);
        const u64 price = typedGold(r->find("consign.leave.price"), 0x7FFFFFFF);
        if (price == 0) return toast("What price for the lot?", true);
        const u64 count = typedGold(r->find("consign.leave.count"), 0xFFFF);
        m_ui.setFocus(nullptr);
        sendAction(net::ActionKind::ConsignLeave, {static_cast<i32>(m_game.consign->npc), u.leaveSlot, static_cast<i32>(count), static_cast<i32>(price)});
        u.leaveSlot = -1;
    };
    for (const char* id : {"consign.rows", "consign.mine.list", "consign.bag"})
        if (ui::Node* n = r->find(id)) n->userText.clear();
}

void ClientApp::updateConsignUi()
{
    auto& g = m_game;
    m_ui.show("consign", g.consign.has_value());
    ui::Node* r = m_ui.screen("consign");
    if (!r || !g.consign) return;
    const net::ConsignState& m = *g.consign;
    auto& u = g.consignUi;
    const i32 npc = static_cast<i32>(m.npc);
    const u64 have = g.character ? g.character->gold : 0;

    if (ui::Node* n = r->find("consign.title")) n->text = m.town.empty() ? std::string("Consigner") : "Consigner of " + m.town;
    if (ui::Node* n = r->find("consign.gold")) n->text = std::format("{} g", have);
    if (ui::Node* n = r->find("consign.info"))
        n->text = std::format("Leave up to {} things here, free. They sell to whoever comes by for {} days; the Consigner keeps {:.0f}% of a sale, and "
                              "unsold goods come back by mail.",
            m.maxItems, m.days, m.cut * 100.0f);
    const char* tabs[] = {"ctab.sale", "ctab.mine"};
    for (int i = 0; i < 2; ++i)
        if (ui::Node* t = r->find(tabs[i])) t->style = u.tab == i ? "tab_active" : "tab";
    if (ui::Node* n = r->find("consign.sale")) n->visible = u.tab == 0;
    if (ui::Node* n = r->find("consign.mine")) n->visible = u.tab == 1;

    // One row: the item, its name, seller and time left, the price, and a button.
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
        name->size.x = 330;
        col->add(std::move(name));
        auto who = uih::label(std::format("{}, {}", l.mine ? std::string("You") : l.seller, daysLeft(l.secondsLeft)), "small", 0x9A9A9AFF);
        who->size.x = 330;
        col->add(std::move(who));
        line->add(std::move(col));
        auto p = uih::label(std::format("{} g", l.price), "bold", 0xF2D27AFF);
        p->size.x = 90;
        p->textAlign = ui::Align::End;
        line->add(std::move(p));
        const u32 n = unitsOf(l.item);
        auto each = uih::label(n > 1 ? std::format("{:.1f} each", static_cast<double>(l.price) / n) : "", "small", 0x9A9A9AFF);
        each->size.x = 80;
        line->add(std::move(each));
        line->add(std::move(button));
        list.add(std::move(line));
    };

    if (u.tab == 0)
    {
        const u32 pages = std::max<u32>(1, (m.total + static_cast<u32>(net::kMarketPageRows) - 1) / static_cast<u32>(net::kMarketPageRows));
        if (ui::Node* n = r->find("consign.page")) n->text = std::format("Page {} of {} ({} for sale)", m.page + 1, pages, m.total);
        if (ui::Node* n = r->find("consign.prev")) n->enabled = m.page > 0;
        if (ui::Node* n = r->find("consign.next")) n->enabled = m.page + 1u < pages;
        if (ui::Node* list = r->find("consign.rows"))
        {
            std::string key = std::format("{}:{}:{}:", m.page, m.total, have);
            for (const auto& l : m.rows) key += std::format("{}/{},", l.id, l.price);
            if (uih::changed(*list, key))
            {
                if (m.rows.empty()) list->add(uih::label("Nothing has been left here to sell.", "small"));
                for (const auto& l : m.rows)
                {
                    auto buy = uih::button(l.mine ? "Yours" : "Buy", [this, npc, id = l.id, price = l.price]
                    { sendAction(net::ActionKind::ConsignBuy, {npc, static_cast<i32>(id), static_cast<i32>(price)}); }, "tab");
                    buy->enabled = !l.mine && have >= l.price;
                    buy->tooltip = l.mine ? "Take it back under Your Goods" : have < l.price ? std::format("You need {} gold", l.price) :
                                                                                               "";
                    row(*list, l, std::move(buy));
                }
            }
        }
        return;
    }

    if (ui::Node* n = r->find("consign.mine.title")) n->text = std::format("Left here ({} of {})", m.mine.size(), m.maxItems);
    if (ui::Node* list = r->find("consign.mine.list"))
    {
        std::string key;
        for (const auto& l : m.mine) key += std::format("{}/{},", l.id, l.secondsLeft / 3600);
        if (uih::changed(*list, key))
        {
            if (m.mine.empty()) list->add(uih::label("You have left nothing here. Pick something from your bag below.", "small"));
            for (const auto& l : m.mine)
                row(*list, l, uih::button("Take back", [this, npc, id = l.id]
                { sendAction(net::ActionKind::ConsignTake, {npc, static_cast<i32>(id)}); }, "tab"));
        }
    }
    if (u.leaveSlot >= 0 && std::holds_alternative<std::monostate>(g.inv.at(u.leaveSlot))) u.leaveSlot = -1;
    if (ui::Node* bag = r->find("consign.bag"))
    {
        std::string key = std::to_string(u.leaveSlot) + ":";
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
                slot->checked = s == u.leaveSlot;
                slot->enabled = !std::holds_alternative<std::monostate>(g.inv.at(s));
                slot->onClick = [this, s]
                {
                    m_game.consignUi.leaveSlot = s;
                    if (ui::Node* r2 = m_ui.screen("consign"))
                    {
                        const auto* st = std::get_if<ItemStack>(&m_game.inv.at(s));
                        if (ui::Node* n = r2->find("consign.leave.count")) n->edit.setText(st ? std::to_string(st->count) : "1");
                        if (ui::Node* n = r2->find("consign.leave.price")) n->edit.setText("");
                    }
                };
                line->add(std::move(slot));
            }
            if (line) bag->add(std::move(line));
        }
    }
    const SlotContent* picked = u.leaveSlot >= 0 ? &g.inv.at(u.leaveSlot) : nullptr;
    const auto* pickedStack = picked ? std::get_if<ItemStack>(picked) : nullptr;
    if (ui::Node* n = r->find("consign.leave.name"))
    {
        const auto d = picked ? describeSlot(*picked) : std::vector<std::string>{};
        n->text = d.empty() ? std::string("Nothing picked") : d.front();
    }
    if (ui::Node* n = r->find("consign.leave.count"))
    {
        n->enabled = pickedStack && pickedStack->count > 1;
        n->text = "All";
    }
    if (ui::Node* n = r->find("consign.leave.price")) n->text = "Gold";
    if (ui::Node* go = r->find("consign.leave.go"))
    {
        const u64 price = typedGold(r->find("consign.leave.price"), 0x7FFFFFFF);
        const bool full = m.mine.size() >= m.maxItems;
        go->enabled = picked && price > 0 && !full;
        go->tooltip = !picked ? "Pick something from your bag" : price == 0 ? "Set a price" :
            full                                                            ? std::format("You may leave {} things here", m.maxItems) :
                                                                              "";
    }
}

} // namespace bq::client
