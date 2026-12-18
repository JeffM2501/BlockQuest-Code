// The Bazaar window (Stage 13 milestone 7; docs/SOCIAL.md#bazaar-stalls): E on a Bazaar Steward or
// a stall merchant opens it, and it closes when you walk more than 7 blocks away (the server
// checks). At a Steward: the town's stalls, with Rent (for the days picked), Renew and Give up for
// your own, and your stall's goods with stocking from the bag. At a stall merchant: that stall's
// goods, with Buy; at your own stall, Take back and stocking.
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

u64 typedNumber(const ui::Node* n, u64 most)
{
    if (!n) return 0;
    const std::string& t = n->edit.text();
    unsigned long long v = 0;
    std::from_chars(t.data(), t.data() + t.size(), v);
    return std::min<u64>(v, most);
}

std::string rentLeft(u32 s)
{
    if (s >= 86400) return std::format("{}d {}h paid", s / 86400, s % 86400 / 3600);
    if (s >= 3600) return std::format("{}h paid", s / 3600);
    return std::format("{}m paid", std::max<u32>(1, s / 60));
}

} // namespace

void ClientApp::closeBazaarWindow()
{
    if (!m_game.bazaar) return;
    m_game.bazaar.reset();
    sendAction(net::ActionKind::BazaarClose);
    m_ui.setFocus(nullptr);
}

void ClientApp::bindBazaarUi()
{
    ui::Node* r = m_ui.screen("bazaar");
    if (!r) return;
    if (ui::Node* b = r->find("bazaar.close")) b->onClick = [this]
    { closeBazaarWindow(); };
    if (ui::Node* b = r->find("bazaar.stock.go")) b->onClick = [this, r]
    {
        auto& s = m_game.bazaarUi;
        if (!m_game.bazaar || s.stockSlot < 0) return toast("Pick something from your bag", true);
        const u64 price = typedNumber(r->find("bazaar.stock.price"), 0x7FFFFFFF);
        if (price == 0) return toast("What price for the lot?", true);
        const u64 count = typedNumber(r->find("bazaar.stock.count"), 0xFFFF);
        m_ui.setFocus(nullptr);
        sendAction(net::ActionKind::StallStock, {static_cast<i32>(m_game.bazaar->npc), s.stockSlot, static_cast<i32>(count), static_cast<i32>(price)});
        s.stockSlot = -1;
    };
    for (const char* id : {"bazaar.stalls", "bazaar.goods", "bazaar.bag", "bazaar.days"})
        if (ui::Node* n = r->find(id)) n->userText.clear();
}

void ClientApp::updateBazaarUi()
{
    auto& g = m_game;
    m_ui.show("bazaar", g.bazaar.has_value());
    ui::Node* r = m_ui.screen("bazaar");
    if (!r || !g.bazaar) return;
    const net::BazaarState& m = *g.bazaar;
    auto& u = g.bazaarUi;
    const i32 npc = static_cast<i32>(m.npc);
    const u64 have = g.character ? g.character->gold : 0;
    const bool steward = m.kind == 0;
    u.days = std::clamp(u.days, 1, std::max<int>(1, m.maxDays));
    const net::BazaarState::Stall* focus = nullptr;
    for (const auto& s : m.stalls)
        if (s.number == m.focus) focus = &s;
    const bool mine = focus && focus->mine;

    if (ui::Node* n = r->find("bazaar.title"))
        n->text = steward                   ? (m.town.empty() ? std::string("Bazaar") : "Bazaar of " + m.town) :
            focus && !focus->renter.empty() ? std::format("{}'s stall", focus->renter) :
                                              std::string("A stall");
    if (ui::Node* n = r->find("bazaar.gold")) n->text = std::format("{} g", have);
    if (ui::Node* n = r->find("bazaar.info"))
        n->text = steward ? std::format("Rent a stall for {} gold a day, paid up to {} days ahead; one stall each. It holds {} things, and "
                                        "the Bazaar keeps {:.0f}% of a sale.{}",
                                m.rentPerDay, m.maxDays, m.slots, m.cut * 100.0f,
                                m.yourStall.empty() ? std::string() : std::format(" You rent {} ({}).", m.yourStall, rentLeft(m.yourSecondsLeft))) :
            mine          ? std::format("Your stall: {}. It holds {} things.", rentLeft(focus->secondsLeft), m.slots) :
                            std::string("Pay here; the goods go to your bag.");
    if (ui::Node* n = r->find("bazaar.steward")) n->visible = steward;

    if (steward)
    {
        if (ui::Node* days = r->find("bazaar.days"))
            if (uih::changed(*days, std::format("{}:{}", u.days, m.maxDays)))
                for (int d = 1; d <= m.maxDays; ++d)
                    days->add(uih::button(std::to_string(d), [this, d]
                    { m_game.bazaarUi.days = d; }, d == u.days ? "tab_active" : "tab"));
        const u64 rent = static_cast<u64>(m.rentPerDay) * static_cast<u64>(u.days);
        if (ui::Node* n = r->find("bazaar.cost"))
        {
            n->text = std::format("day{}: {} gold", u.days == 1 ? "" : "s", rent);
            n->color = have < rent ? 0xE07A5FFFu : 0u;
        }
        if (ui::Node* list = r->find("bazaar.stalls"))
        {
            std::string key = std::format("{}:{}:{}:{}:", u.days, have >= rent, m.yourStall.empty(), m.yourSecondsLeft / 3600);
            for (const auto& s : m.stalls) key += std::format("{}/{}/{}/{}/{},", s.number, s.renter, s.goods, s.mine, s.secondsLeft / 3600);
            if (uih::changed(*list, key))
            {
                if (m.stalls.empty()) list->add(uih::label("This town has no stalls to rent.", "small"));
                for (const auto& s : m.stalls)
                {
                    auto line = uih::row(8);
                    auto name = uih::label(std::format("Stall {}", s.number), "bold");
                    name->size.x = 70;
                    line->add(std::move(name));
                    auto who = uih::label(s.renter.empty() ? std::string("Free") :
                            s.mine                         ? std::format("Yours, {}, {} thing{} on it", rentLeft(s.secondsLeft), s.goods, s.goods == 1 ? "" : "s") :
                                                             std::format("{}'s, {} thing{}", s.renter, s.goods, s.goods == 1 ? "" : "s"),
                        "small", s.renter.empty() ? 0x9CCB86FFu : 0u);
                    who->size.x = 300;
                    line->add(std::move(who));
                    if (s.renter.empty())
                    {
                        auto rentB = uih::button("Rent", [this, npc, n = s.number]
                        { sendAction(net::ActionKind::StallRent, {npc, n, m_game.bazaarUi.days}); }, "tab");
                        rentB->enabled = m.yourStall.empty() && have >= rent;
                        rentB->tooltip = !m.yourStall.empty() ? "You already rent " + m.yourStall : have < rent ? std::format("The rent is {} gold", rent) :
                                                                                                                  "";
                        line->add(std::move(rentB));
                    }
                    else if (s.mine)
                    {
                        auto renew = uih::button("Renew", [this, npc]
                        { sendAction(net::ActionKind::StallRenew, {npc, m_game.bazaarUi.days}); }, "tab");
                        const bool fits = s.secondsLeft + static_cast<u64>(u.days) * 86400 <= static_cast<u64>(m.maxDays) * 86400;
                        renew->enabled = have >= rent && fits;
                        renew->tooltip = !fits ? std::format("Rent is paid at most {} days ahead", m.maxDays) : std::format("{} more day{} for {} gold", u.days, u.days == 1 ? "" : "s", rent);
                        line->add(std::move(renew));
                        auto giveUp = uih::button("Give up", [this, npc]
                        {
                            openMenu("Give up your stall? Its goods come back by mail; the rent isn't refunded.",
                                {{"Give it up", [this, npc]
                            { sendAction(net::ActionKind::StallGiveUp, {npc}); }},
                                    {"Keep it", [] {}}});
                        }, "tab");
                        line->add(std::move(giveUp));
                    }
                    list->add(std::move(line));
                }
            }
        }
    }

    // The goods: your own stall's (Take back), or the stall's here (Buy).
    const bool showGoods = focus != nullptr;
    if (ui::Node* n = r->find("bazaar.goods.title"))
    {
        n->visible = showGoods;
        n->text = mine ? std::format("Your goods ({} of {})", m.goods.size(), m.slots) : "On sale";
    }
    if (ui::Node* list = r->find("bazaar.goods"))
    {
        list->visible = showGoods;
        std::string key = std::format("{}:{}:{}:", mine, have, m.focus);
        for (const auto& gd : m.goods) key += std::format("{}/{},", gd.id, gd.price);
        if (showGoods && uih::changed(*list, key))
        {
            if (m.goods.empty()) list->add(uih::label(mine ? "Nothing on your stall yet. Put something on it from your bag below." : "Nothing for sale.", "small"));
            for (const auto& gd : m.goods)
            {
                auto line = uih::row(8);
                auto s = uih::node(ui::NodeType::Slot, "slot");
                s->size = {36, 36};
                fillSlot(*s, gd.item);
                line->add(std::move(s));
                const auto d = describeSlot(gd.item);
                auto name = uih::label(d.empty() ? "?" : d.front(), "small");
                name->size.x = 330;
                line->add(std::move(name));
                auto p = uih::label(std::format("{} g", gd.price), "bold", 0xF2D27AFF);
                p->size.x = 90;
                p->textAlign = ui::Align::End;
                line->add(std::move(p));
                if (mine)
                    line->add(uih::button("Take back", [this, npc, id = gd.id]
                    { sendAction(net::ActionKind::StallTake, {npc, static_cast<i32>(id)}); }, "tab"));
                else
                {
                    auto buy = uih::button("Buy", [this, npc, id = gd.id, price = gd.price]
                    { sendAction(net::ActionKind::StallBuy, {npc, static_cast<i32>(id), static_cast<i32>(price)}); }, "tab");
                    buy->enabled = have >= gd.price;
                    buy->tooltip = have < gd.price ? std::format("You need {} gold", gd.price) : "";
                    line->add(std::move(buy));
                }
                list->add(std::move(line));
            }
        }
    }

    // Stocking your own stall from the bag.
    if (ui::Node* n = r->find("bazaar.stock")) n->visible = mine;
    if (!mine) return;
    if (u.stockSlot >= 0 && std::holds_alternative<std::monostate>(g.inv.at(u.stockSlot))) u.stockSlot = -1;
    if (ui::Node* bag = r->find("bazaar.bag"))
    {
        std::string key = std::to_string(u.stockSlot) + ":";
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
                slot->checked = s == u.stockSlot;
                slot->enabled = !std::holds_alternative<std::monostate>(g.inv.at(s));
                slot->onClick = [this, s]
                {
                    m_game.bazaarUi.stockSlot = s;
                    if (ui::Node* r2 = m_ui.screen("bazaar"))
                    {
                        const auto* st = std::get_if<ItemStack>(&m_game.inv.at(s));
                        if (ui::Node* n = r2->find("bazaar.stock.count")) n->edit.setText(st ? std::to_string(st->count) : "1");
                        if (ui::Node* n = r2->find("bazaar.stock.price")) n->edit.setText("");
                    }
                };
                line->add(std::move(slot));
            }
            if (line) bag->add(std::move(line));
        }
    }
    const SlotContent* picked = u.stockSlot >= 0 ? &g.inv.at(u.stockSlot) : nullptr;
    const auto* pickedStack = picked ? std::get_if<ItemStack>(picked) : nullptr;
    if (ui::Node* n = r->find("bazaar.stock.name"))
    {
        const auto d = picked ? describeSlot(*picked) : std::vector<std::string>{};
        n->text = d.empty() ? std::string("Nothing picked") : d.front();
    }
    if (ui::Node* n = r->find("bazaar.stock.count"))
    {
        n->enabled = pickedStack && pickedStack->count > 1;
        n->text = "All";
    }
    if (ui::Node* n = r->find("bazaar.stock.price")) n->text = "Gold";
    if (ui::Node* go = r->find("bazaar.stock.go"))
    {
        const u64 price = typedNumber(r->find("bazaar.stock.price"), 0x7FFFFFFF);
        const bool full = m.goods.size() >= m.slots;
        go->enabled = picked && price > 0 && !full;
        go->tooltip = !picked ? "Pick something from your bag" : price == 0 ? "Set a price" :
            full                                                            ? std::format("Your stall holds {} things", m.slots) :
                                                                              "";
    }
}

} // namespace bq::client
