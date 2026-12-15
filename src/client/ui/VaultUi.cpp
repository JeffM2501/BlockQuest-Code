// The company vault window (Stage 12 milestone 10; docs/SOCIAL.md#the-company-vault): opens when
// the server sends an open CompanyVault (E at the company_vault block in your company's hall),
// next to the inventory. Like the bank window: tabs of 36 slots, drag between vault and bag (shift:
// half a stack), double click to move a slot across. The purse with Take and Pay in, what your
// rank may still take today, and the log. The server checks every move and limit.
#include "ClientApp.h"

#include "ui/UiHelpers.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <format>

namespace bq::client
{

namespace
{
constexpr int kVaultColumns = 9;
const SlotContent kEmpty;

std::string agoText(u32 s)
{
    if (s < 60) return "now";
    if (s < 3600) return std::format("{}m", s / 60);
    if (s < 86400) return std::format("{}h", s / 3600);
    return std::format("{}d", s / 86400);
}

// A whole number typed in a box (0 if it isn't one).
i32 amountIn(const ui::Node* n)
{
    if (!n) return 0;
    const std::string& t = n->edit.text();
    if (t.empty() || t.size() > 9 || !std::all_of(t.begin(), t.end(), [](char c)
    { return c >= '0' && c <= '9'; }))
        return 0;
    return std::stoi(t);
}
} // namespace

const SlotContent& ClientApp::vaultAt(int ref) const
{
    if (!m_game.vault) return kEmpty;
    for (const auto& s : m_game.vault->slots)
        if (s.ref == ref) return s.content;
    return kEmpty;
}

void ClientApp::closeVaultWindow()
{
    if (!m_game.vault) return;
    sendAction(net::ActionKind::CompanyVaultClose);
    m_game.vault.reset();
}

// Where a bag slot goes in the vault: a stack of the same kind with room, else the first empty slot.
int ClientApp::vaultSlotFor(const SlotContent& c) const
{
    if (!m_game.vault) return -1;
    const int slots = m_game.vault->tabs * kBankTabSlots;
    if (const auto* st = std::get_if<ItemStack>(&c))
        for (int i = 0; i < slots; ++i)
            if (const auto* v = std::get_if<ItemStack>(&vaultAt(kVaultBase + i)); v && v->sameKind(*st) && v->count < m_content.items.maxStack(v->item)) return kVaultBase + i;
    for (int i = 0; i < slots; ++i)
        if (std::holds_alternative<std::monostate>(vaultAt(kVaultBase + i))) return kVaultBase + i;
    return -1;
}

void ClientApp::bindVaultUi()
{
    ui::Node* root = m_ui.screen("vault");
    if (!root) return;
    if (ui::Node* b = root->find("vault.close")) b->onClick = [this]
    { closeVaultWindow(); };
    for (int t = 0; t < kVaultMaxTabs; ++t)
        if (ui::Node* b = root->find("vtab." + std::to_string(t))) b->onClick = [this, t]
        {
            if (m_game.vault && t < m_game.vault->tabs) m_game.vaultTab = t;
        };
    if (ui::Node* b = root->find("vault.take")) b->onClick = [this, root]
    {
        ui::Node* in = root->find("vault.amount");
        const i32 n = amountIn(in);
        if (n <= 0) return toast("How much gold? A whole number", true);
        sendAction(net::ActionKind::CompanyWithdraw, {n});
        in->edit.setText("");
        m_ui.setFocus(nullptr);
    };
    if (ui::Node* b = root->find("vault.pay")) b->onClick = [this, root]
    {
        ui::Node* in = root->find("vault.amount");
        const i32 n = amountIn(in);
        if (n <= 0) return toast("How much gold? A whole number", true);
        sendAction(net::ActionKind::CompanyDeposit, {n});
        in->edit.setText("");
        m_ui.setFocus(nullptr);
    };
    ui::Node* grid = root->find("vault.grid");
    if (!grid) return;
    grid->clearChildren();
    for (int r = 0; r < kBankTabSlots / kVaultColumns; ++r)
    {
        auto row = uih::row(4);
        for (int c = 0; c < kVaultColumns; ++c)
        {
            auto s = uih::node(ui::NodeType::Slot, "slot");
            s->size = {44, 44};
            s->user = kVaultBase + r * kVaultColumns + c; // updateVaultUi adds the tab
            ui::Node* self = s.get();
            s->onDrop = [this, self](ui::Node& from)
            {
                const int src = inventoryRefOf(from);
                const int ref = self->user;
                if (src < 0 || src == ref || !(Inventory::isBag(src) || isVaultRef(src))) return;
                const SlotContent& c = Inventory::isBag(src) ? m_game.inv.at(src) : vaultAt(src);
                u32 n = 0;
                if (SDL_GetModState() & SDL_KMOD_SHIFT)
                    if (const auto* st = std::get_if<ItemStack>(&c)) n = std::max<u32>(1, st->count / 2);
                sendAction(net::ActionKind::CompanyVaultMove, {src, ref, static_cast<i32>(n)});
            };
            s->onDoubleClick = [this, self]
            {
                const int ref = self->user;
                const SlotContent& c = vaultAt(ref);
                if (std::holds_alternative<std::monostate>(c)) return;
                const int to = bagSlotFor(c);
                if (to < 0) return toast("Your bag is full", true);
                sendAction(net::ActionKind::CompanyVaultMove, {ref, to, 0});
            };
            s->onRightClick = [this, self]
            {
                const int ref = self->user;
                const SlotContent& c = vaultAt(ref);
                if (std::holds_alternative<std::monostate>(c)) return;
                const auto lines = describeSlot(c);
                MenuItems items;
                const int to = bagSlotFor(c);
                items.emplace_back("Take", to >= 0 ? std::function<void()>([this, ref, to]
                { sendAction(net::ActionKind::CompanyVaultMove, {ref, to, 0}); }) :
                                                     nullptr);
                if (const auto* st = std::get_if<ItemStack>(&c); st && st->count > 1)
                {
                    int free = -1;
                    for (int i = 0; i < kInventorySlots && free < 0; ++i)
                        if (std::holds_alternative<std::monostate>(m_game.inv.at(i))) free = i;
                    items.emplace_back("Take one", free >= 0 ? std::function<void()>([this, ref, free]
                    { sendAction(net::ActionKind::CompanyVaultMove, {ref, free, 1}); }) :
                                                               nullptr);
                }
                openMenu(lines.empty() ? std::string() : lines.front(), std::move(items));
            };
            row->add(std::move(s));
        }
        grid->add(std::move(row));
    }
    if (ui::Node* n = root->find("vault.log")) n->userText.clear();
}

void ClientApp::updateVaultUi()
{
    m_ui.show("vault", m_game.vault.has_value());
    if (!m_game.vault) return;
    ui::Node* root = m_ui.screen("vault");
    if (!root) return;
    const net::CompanyVault& v = *m_game.vault;
    m_game.vaultTab = std::clamp(m_game.vaultTab, 0, std::max(0, v.tabs - 1));
    for (int t = 0; t < kVaultMaxTabs; ++t)
        if (ui::Node* n = root->find("vtab." + std::to_string(t)))
        {
            n->visible = t < v.tabs && v.tabs > 1;
            n->style = t == m_game.vaultTab ? "tab_active" : "tab";
        }
    if (ui::Node* n = root->find("vault.title"))
        n->text = m_game.company.id ? std::format("<{}> Company Vault", m_game.company.tag) : std::string("Company Vault");
    if (ui::Node* n = root->find("vault.used")) n->text = std::format("{} / {} used", v.slots.size(), v.tabs * kBankTabSlots);
    if (ui::Node* n = root->find("vault.gold")) n->text = std::format("{} in the purse", v.gold);
    if (ui::Node* n = root->find("vault.limits"))
    {
        auto left = [](i32 n, const char* what)
        { return n < 0 ? std::format("any {}", what) : std::format("{} more {}", n, what); };
        n->text = v.goldLeft < 0 && v.itemsLeft < 0 ? std::string("Your rank may take what it needs.") :
                                                      std::format("Today your rank may take {} and {}.", left(v.goldLeft, "gold"), left(v.itemsLeft, v.itemsLeft == 1 ? "thing" : "things"));
    }
    if (ui::Node* n = root->find("vault.take")) n->enabled = v.goldLeft != 0 && v.gold > 0;
    if (ui::Node* grid = root->find("vault.grid"))
    {
        int index = 0;
        for (auto& row : grid->children)
            for (auto& s : row->children)
            {
                const int ref = kVaultBase + m_game.vaultTab * kBankTabSlots + index++;
                s->user = ref;
                s->id = "vault." + std::to_string(ref);
                fillSlot(*s, vaultAt(ref));
            }
    }
    if (ui::Node* list = root->find("vault.log"))
    {
        std::string key;
        for (const auto& l : v.log) key += agoText(l.ago) + l.text + "|";
        if (uih::changed(*list, key))
        {
            if (v.log.empty()) list->add(uih::label("Nothing yet.", "small"));
            for (const auto& l : v.log)
            {
                auto row = uih::row(6);
                auto when = uih::label(agoText(l.ago), "small", 0x9A8A70FFu);
                when->size.x = 34;
                row->add(std::move(when));
                row->add(uih::wrapped(l.text, 270, "small"));
                list->add(std::move(row));
            }
        }
    }
}

} // namespace bq::client
