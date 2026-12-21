// The inventory window in the game UI (Stage 6B): equipment paper doll, stats, the bag, a discard
// bin and gold. Dragging slots moves, splits (shift), equips and unequips; right click opens a
// menu; double click equips.
#include "ClientApp.h"

#include "GameText.h"
#include "ui/UiHelpers.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace bq::client
{

namespace
{
// Paper doll, 3 x 3: amulet helm ring1 / weapon chest offhand / ring2 legs boots.
constexpr int kDoll[3][3] = {{8, 2, 6}, {0, 3, 1}, {7, 4, 5}};
constexpr int kBagColumns = 9;

} // namespace

int ClientApp::inventoryRefOf(const ui::Node& n)
{
    const auto dot = n.id.find('.');
    if (dot == std::string::npos) return -1;
    const std::string kind = n.id.substr(0, dot);
    return kind == "bag" || kind == "equip" || kind == "bank" || kind == "vault" ? std::stoi(n.id.substr(dot + 1)) : -1;
}

void ClientApp::bindInventoryUi()
{
    ui::Node* root = m_ui.screen("inventory");
    if (!root) return;
    if (ui::Node* b = root->find("inv.close")) b->onClick = [this]
    { m_game.showInventory = false; };

    // What a slot does when something is dropped on it, or it's clicked.
    auto makeSlot = [this](int ref)
    {
        auto s = uih::node(ui::NodeType::Slot, "slot");
        s->id = (Inventory::isEquip(ref) ? "equip." : "bag.") + std::to_string(ref);
        s->size = {44, 44};
        s->user = ref;
        s->onDrop = [this, ref](ui::Node& from)
        {
            const int src = inventoryRefOf(from);
            if (src < 0 || src == ref) return;
            if (isVaultRef(src))
            { // out of the open company vault (Stage 12 milestone 10)
                if (!Inventory::isBag(ref)) return;
                u32 n = 0;
                if (SDL_GetModState() & SDL_KMOD_SHIFT)
                    if (const auto* st = std::get_if<ItemStack>(&vaultAt(src))) n = std::max<u32>(1, st->count / 2);
                sendAction(net::ActionKind::CompanyVaultMove, {src, ref, static_cast<i32>(n)});
            }
            else if (Bank::isBankRef(src))
            { // out of the open bank (Stage 9)
                if (!Inventory::isBag(ref)) return;
                u32 n = 0;
                if (SDL_GetModState() & SDL_KMOD_SHIFT)
                    if (const auto* st = std::get_if<ItemStack>(&bankAt(src))) n = std::max<u32>(1, st->count / 2);
                sendAction(net::ActionKind::BankMove, {src, ref, static_cast<i32>(n)});
            }
            else if (Inventory::isBag(src) && Inventory::isBag(ref))
            {
                u32 n = 0;
                if (SDL_GetModState() & SDL_KMOD_SHIFT)
                    if (const auto* st = std::get_if<ItemStack>(&m_game.inv.at(src))) n = std::max<u32>(1, st->count / 2);
                sendAction(net::ActionKind::Move, {src, ref, static_cast<i32>(n)});
            }
            else if (Inventory::isBag(src) && Inventory::isEquip(ref)) sendAction(net::ActionKind::Equip, {src});
            else if (Inventory::isEquip(src) && Inventory::isBag(ref)) sendAction(net::ActionKind::Unequip, {src});
        };
        s->onDoubleClick = [this, ref]
        {
            if (m_game.vault && Inventory::isBag(ref))
            { // the company vault is open: double click puts it in (milestone 10)
                const SlotContent& c = m_game.inv.at(ref);
                if (std::holds_alternative<std::monostate>(c)) return;
                const int to = vaultSlotFor(c);
                if (to < 0) return toast("The vault is full", true);
                sendAction(net::ActionKind::CompanyVaultMove, {ref, to, 0});
                return;
            }
            if (m_game.bank && Inventory::isBag(ref))
            { // the bank is open: double click deposits (Stage 9)
                if (!std::holds_alternative<std::monostate>(m_game.inv.at(ref))) sendAction(net::ActionKind::BankDeposit, {ref});
                return;
            }
            if (Inventory::isEquip(ref)) sendAction(net::ActionKind::Unequip, {ref});
            else if (std::holds_alternative<GearInstance>(m_game.inv.at(ref))) sendAction(net::ActionKind::Equip, {ref});
            else if (const auto* st = std::get_if<ItemStack>(&m_game.inv.at(ref)); st && !m_content.quests.givenBy(QuestSourceKind::Item, st->item).empty())
                sendAction(net::ActionKind::UseItem, {ref}); // a letter: read it
            else if (const auto* sd = st ? m_content.items.item(st->item) : nullptr; sd && (sd->consumable || sd->mount || !sd->teaches.empty()))
                sendAction(net::ActionKind::UseItem, {ref}); // a potion or food: use it; a recipe scroll: learn it
        };
        s->onRightClick = [this, ref]
        {
            const SlotContent& c = m_game.inv.at(ref);
            if (std::holds_alternative<std::monostate>(c)) return;
            const ItemDatabase& db = m_content.items;
            const auto lines = describeSlot(c);
            MenuItems items;
            if (Inventory::isEquip(ref)) items.emplace_back("Unequip", [this, ref]
            {
                sendAction(net::ActionKind::Unequip, {ref});
            });
            else
            {
                const auto* st = std::get_if<ItemStack>(&c);
                const StackItemDef* sd = st ? db.item(st->item) : nullptr;
                if (sd && (sd->category == ItemCategory::Prop || sd->consumable || sd->mount) && m_game.bar)
                {
                    const ActionBar& bar = *m_game.bar;
                    const bool onBar = std::find(bar.begin(), bar.end(), BarSlot{BarKind::Item, sd->id}) != bar.end();
                    int free = -1;
                    for (int i = 0; i < kActionBarSlots && free < 0; ++i)
                        if (bar[static_cast<size_t>(i)].kind == BarKind::Empty) free = i;
                    items.emplace_back(onBar ? "On the action bar" : "Add to action bar",
                        !onBar && free >= 0 ? std::function<void()>([this, free, id = sd->id]
                    { setBarSlot(free, BarKind::Item, id); }) :
                                              nullptr);
                    if (sd->category == ItemCategory::Prop) items.emplace_back("Place", [this, id = sd->id]
                    {
                        m_game.armedItem = id;
                    });
                }
                if (sd && sd->mount) items.emplace_back("Ride", [this, ref] // Stage 15
                {
                    sendAction(net::ActionKind::UseItem, {ref});
                });
                if (sd && sd->consumable) items.emplace_back("Use", [this, ref]
                {
                    sendAction(net::ActionKind::UseItem, {ref});
                });
                if (sd && !sd->teaches.empty()) items.emplace_back("Learn", [this, ref] // Stage 10: a recipe scroll
                {
                    sendAction(net::ActionKind::UseItem, {ref});
                });
                if (st && !m_content.quests.givenBy(QuestSourceKind::Item, st->item).empty()) items.emplace_back("Read", [this, ref]
                {
                    sendAction(net::ActionKind::UseItem, {ref});
                });
                if (std::holds_alternative<GearInstance>(c)) items.emplace_back("Equip", [this, ref]
                {
                    sendAction(net::ActionKind::Equip, {ref});
                });
                if (st && st->count > 1)
                {
                    int free = -1;
                    for (int i = 0; i < kInventorySlots && free < 0; ++i)
                        if (std::holds_alternative<std::monostate>(m_game.inv.at(i))) free = i;
                    items.emplace_back("Split stack", free >= 0 ? std::function<void()>([this, ref, free, n = st->count / 2]
                    { sendAction(net::ActionKind::Move, {ref, free, static_cast<i32>(n)}); }) :
                                                                  nullptr);
                }
                if (const auto* g = std::get_if<GearInstance>(&c); g && m_game.vendor && m_game.vendor->repairRate > 0.0f && g->durability < kMaxDurability)
                    items.emplace_back(std::format("Repair ({} g)", repairCost(db, *g, m_game.vendor->repairRate)), [this, ref]
                    {
                        if (m_game.vendor) sendAction(net::ActionKind::VendorRepair, {static_cast<i32>(m_game.vendor->vendor), ref});
                    });
                if (m_game.vault)
                    if (const int to = vaultSlotFor(c); to >= 0) items.emplace_back("Put in the company vault", [this, ref, to]
                    { sendAction(net::ActionKind::CompanyVaultMove, {ref, to, 0}); });
                if (m_game.bank) items.emplace_back("Deposit in bank", [this, ref]
                {
                    sendAction(net::ActionKind::BankDeposit, {ref});
                });
                // While a merchant's window is open, selling is one click away.
                if (m_game.vendor)
                {
                    const auto& v = *m_game.vendor;
                    if (merchantRate(db, c, v.buys, v.sellRate, v.prefers, v.preferRate)) // Stage 13: its own kinds too
                        items.emplace_back("Sell", [this, ref]
                        {
                            sendAction(net::ActionKind::VendorSell, {static_cast<i32>(m_game.vendor ? m_game.vendor->vendor : 0), ref, 0});
                        });
                }
                if (m_game.trade && m_game.trade->phase == net::TradePhase::Open && m_game.tradeSlots.size() < net::kMaxTradeSlots &&
                    std::find(m_game.tradeSlots.begin(), m_game.tradeSlots.end(), ref) == m_game.tradeSlots.end())
                    items.emplace_back("Offer in trade", [this, ref]
                    {
                        m_game.tradeSlots.push_back(ref);
                        m_game.tradeCounts.push_back(0);
                        sendTradeOffer();
                    });
            }
            items.emplace_back("Discard", [this, ref]
            {
                sendAction(net::ActionKind::Discard, {ref, 0});
            });
            openMenu(lines.empty() ? std::string() : lines.front(), std::move(items));
        };
        return s;
    };

    if (ui::Node* doll = root->find("inv.doll"))
    {
        doll->clearChildren();
        for (const auto& r : kDoll)
        {
            auto row = uih::row(4);
            for (int e : r) row->add(makeSlot(kEquipBase + e));
            doll->add(std::move(row));
        }
    }
    if (ui::Node* bag = root->find("inv.bag"))
    {
        bag->clearChildren();
        for (int r = 0; r < kInventorySlots / kBagColumns; ++r)
        {
            auto row = uih::row(4);
            for (int c = 0; c < kBagColumns; ++c) row->add(makeSlot(r * kBagColumns + c));
            bag->add(std::move(row));
        }
    }
    if (ui::Node* bin = root->find("inv.discard"))
        bin->onDrop = [this](ui::Node& from)
        {
            if (const int ref = inventoryRefOf(from); Inventory::valid(ref)) sendAction(net::ActionKind::Discard, {ref, 0});
        };
}

void ClientApp::updateInventoryUi()
{
    m_ui.show("inventory", m_game.showInventory && m_game.haveInventory);
    if (!m_game.showInventory) return;
    ui::Node* root = m_ui.screen("inventory");
    if (!root) return;
    for (ui::Node* box : {root->find("inv.doll"), root->find("inv.bag")})
        if (box)
            for (auto& row : box->children)
                for (auto& s : row->children)
                {
                    fillSlot(*s, m_game.inv.at(s->user));
                    if (Inventory::isEquip(s->user) && std::holds_alternative<std::monostate>(m_game.inv.at(s->user)))
                    {
                        s->text = std::string(equipSlotName(s->user - kEquipBase)).substr(0, 4);
                        s->tooltip = equipSlotName(s->user - kEquipBase);
                    }
                    else s->tooltip.clear();
                }
    if (ui::Node* g = root->find("inv.gold")) g->text = std::to_string(m_game.character ? m_game.character->gold : 0);
    if (ui::Node* stats = root->find("inv.stats"))
    {
        const StatMap& base = m_content.config.playerStats;
        std::string key;
        for (const auto& [k, v] : m_game.stats) key += k + "=" + formatStat(v) + ";";
        if (uih::changed(*stats, key))
            for (const auto& [k, v] : m_game.stats)
            {
                const double b = base.contains(k) ? base.at(k) : 0.0;
                auto row = uih::row(6);
                auto name = uih::label(statLabel(k), "small");
                name->size.x = 120;
                row->add(std::move(name));
                const ui::Color c = v > b + 1e-6 ? 0x8CE08CFF : v < b - 1e-6 ? 0xFF8C8CFF :
                                                                               0xEDE3CFFF;
                auto val = uih::label(formatStat(v), "small", c);
                val->size.x = 50;
                val->textAlign = ui::Align::End;
                row->add(std::move(val));
                stats->add(std::move(row));
            }
    }
}

} // namespace bq::client
