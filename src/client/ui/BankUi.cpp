// The bank window in the game UI (Stage 9; docs/ITEMS_AND_CRAFTING.md#bank): opens when a banker
// sends BankState, next to the inventory. Tabs of 36 slots; dragging between bank and bag moves
// (shift: half a stack); double click moves a slot across (bag -> bank deposits, bank -> bag
// withdraws); right click opens a menu. Buying a tab asks first.
#include "ClientApp.h"

#include "ui/UiHelpers.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <format>

namespace bq::client
{

namespace
{
constexpr int kBankColumns = 9;
const SlotContent kEmpty;
} // namespace

const SlotContent& ClientApp::bankAt(int ref) const
{
    if (!m_game.bank) return kEmpty;
    for (const auto& s : m_game.bank->slots)
        if (s.ref == ref) return s.content;
    return kEmpty;
}

void ClientApp::closeBankWindow()
{
    if (!m_game.bank) return;
    sendAction(net::ActionKind::BankClose);
    m_game.bank.reset();
}

// Where a withdrawn slot goes: a bag stack of the same kind with room, else the first empty slot.
int ClientApp::bagSlotFor(const SlotContent& c) const
{
    if (const auto* st = std::get_if<ItemStack>(&c))
        for (int i = 0; i < kInventorySlots; ++i)
            if (const auto* b = std::get_if<ItemStack>(&m_game.inv.at(i)); b && b->sameKind(*st) && b->count < m_content.items.maxStack(b->item)) return i;
    for (int i = 0; i < kInventorySlots; ++i)
        if (std::holds_alternative<std::monostate>(m_game.inv.at(i))) return i;
    return -1;
}

void ClientApp::bindBankUi()
{
    ui::Node* root = m_ui.screen("bank");
    if (!root) return;
    if (ui::Node* b = root->find("bank.close")) b->onClick = [this]
    { closeBankWindow(); };
    for (int t = 0; t < kBankMaxTabs; ++t)
        if (ui::Node* b = root->find("btab." + std::to_string(t))) b->onClick = [this, t]
        {
            if (m_game.bank && t < m_game.bank->tabs) m_game.bankTab = t;
        };
    if (ui::Node* b = root->find("bank.buy")) b->onClick = [this]
    {
        if (!m_game.bank || m_game.bank->nextTabPrice == 0) return;
        const int tab = m_game.bank->tabs + 1;
        openMenu(std::format("Buy bank tab {} for {} gold?", tab, m_game.bank->nextTabPrice), {{"Buy it", [this]
        { sendAction(net::ActionKind::BankBuyTab); }},
                                                                                                  {"Not now", [] {}}});
    };
    ui::Node* grid = root->find("bank.grid");
    if (!grid) return;
    grid->clearChildren();
    for (int r = 0; r < kBankTabSlots / kBankColumns; ++r)
    {
        auto row = uih::row(4);
        for (int c = 0; c < kBankColumns; ++c)
        {
            const int index = r * kBankColumns + c; // within the tab
            auto s = uih::node(ui::NodeType::Slot, "slot");
            s->size = {44, 44};
            s->user = kBankBase + index; // updateBankUi adds the tab
            ui::Node* self = s.get();
            s->onDrop = [this, self](ui::Node& from)
            {
                const int src = inventoryRefOf(from);
                const int ref = self->user;
                if (src < 0 || src == ref || !(Inventory::isBag(src) || Bank::isBankRef(src))) return;
                const SlotContent& c = Inventory::isBag(src) ? m_game.inv.at(src) : bankAt(src);
                u32 n = 0;
                if (SDL_GetModState() & SDL_KMOD_SHIFT)
                    if (const auto* st = std::get_if<ItemStack>(&c)) n = std::max<u32>(1, st->count / 2);
                sendAction(net::ActionKind::BankMove, {src, ref, static_cast<i32>(n)});
            };
            s->onDoubleClick = [this, self]
            {
                const int ref = self->user;
                const SlotContent& c = bankAt(ref);
                if (std::holds_alternative<std::monostate>(c)) return;
                const int to = bagSlotFor(c);
                if (to < 0) return toast("Your bag is full", true);
                sendAction(net::ActionKind::BankMove, {ref, to, 0});
            };
            s->onRightClick = [this, self]
            {
                const int ref = self->user;
                const SlotContent& c = bankAt(ref);
                if (std::holds_alternative<std::monostate>(c)) return;
                const auto lines = describeSlot(c);
                MenuItems items;
                const int to = bagSlotFor(c);
                items.emplace_back("Withdraw", to >= 0 ? std::function<void()>([this, ref, to]
                { sendAction(net::ActionKind::BankMove, {ref, to, 0}); }) :
                                                         nullptr);
                if (const auto* st = std::get_if<ItemStack>(&c); st && st->count > 1)
                {
                    int free = -1;
                    for (int i = 0; i < kInventorySlots && free < 0; ++i)
                        if (std::holds_alternative<std::monostate>(m_game.inv.at(i))) free = i;
                    items.emplace_back("Withdraw half", free >= 0 ? std::function<void()>([this, ref, free, n = st->count / 2]
                    { sendAction(net::ActionKind::BankMove, {ref, free, static_cast<i32>(n)}); }) :
                                                                    nullptr);
                }
                openMenu(lines.empty() ? std::string() : lines.front(), std::move(items));
            };
            row->add(std::move(s));
        }
        grid->add(std::move(row));
    }
}

void ClientApp::updateBankUi()
{
    m_ui.show("bank", m_game.bank.has_value());
    if (!m_game.bank) return;
    ui::Node* root = m_ui.screen("bank");
    if (!root) return;
    const net::BankState& b = *m_game.bank;
    m_game.bankTab = std::clamp(m_game.bankTab, 0, std::max(0, b.tabs - 1));
    for (int t = 0; t < kBankMaxTabs; ++t)
        if (ui::Node* n = root->find("btab." + std::to_string(t)))
        {
            n->visible = t < b.maxTabs;
            n->enabled = t < b.tabs;
            n->style = t == m_game.bankTab ? "tab_active" : "tab";
            n->tooltip = t < b.tabs ? std::string() : "Not bought yet";
        }
    const u64 gold = m_game.character ? m_game.character->gold : 0;
    if (ui::Node* n = root->find("bank.buy"))
    {
        n->visible = b.nextTabPrice > 0;
        n->text = std::format("Buy tab ({} g)", b.nextTabPrice);
        n->enabled = gold >= b.nextTabPrice;
        n->tooltip = gold >= b.nextTabPrice ? "Another tab of 36 slots" : std::format("You need {} gold", b.nextTabPrice);
    }
    if (ui::Node* n = root->find("bank.used")) n->text = std::format("{} / {} used", b.slots.size(), b.tabs * kBankTabSlots);
    if (ui::Node* n = root->find("bank.gold")) n->text = std::to_string(gold);
    if (ui::Node* grid = root->find("bank.grid"))
    {
        int index = 0;
        for (auto& row : grid->children)
            for (auto& s : row->children)
            {
                const int ref = kBankBase + m_game.bankTab * kBankTabSlots + index++;
                s->user = ref;
                s->id = "bank." + std::to_string(ref);
                fillSlot(*s, bankAt(ref));
            }
    }
}

} // namespace bq::client
