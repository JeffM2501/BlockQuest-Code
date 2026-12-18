// GameServer: the personal bank (Stage 9; docs/ITEMS_AND_CRAFTING.md#bank). A banker NPC (a vendor
// with "bank": true) opens the window; while it is open the player moves things between bag and
// bank, deposits a stack in one click, and buys more tabs with gold. Walking away closes it. The
// bank is saved with the inventory rows (refs kBankBase + index) and its tab count (schema v5).
#include "bq/sim/GameServer.h"

#include <glm/geometric.hpp>

#include <format>

namespace bq::sim
{

namespace
{

constexpr float kBankRange = 5.0f; // to open the bank
constexpr float kBankKeep = 7.0f;  // walking farther from the banker closes it

net::ActionResult fail(const net::PlayerAction& a, std::string msg) { return {a.requestId, false, std::move(msg)}; }
net::ActionResult done(const net::PlayerAction& a, std::string msg = {}) { return {a.requestId, true, std::move(msg)}; }

} // namespace

const Bank* GameServer::bankOf(net::NetId id) const
{
    const Player* p = const_cast<GameServer*>(this)->playerByEntity(id);
    return p ? &p->bank : nullptr;
}

void GameServer::sendBankState(Player& p)
{
    net::BankState st;
    if (p.bankOpen)
    {
        const auto& prices = m_content.config.bankTabPrices;
        st.banker = p.bankOpen;
        st.tabs = static_cast<u8>(p.bank.tabs());
        st.maxTabs = static_cast<u8>(std::min<int>(kBankMaxTabs, kBankStartTabs + static_cast<int>(prices.size())));
        const size_t next = static_cast<size_t>(p.bank.tabs() - kBankStartTabs);
        st.nextTabPrice = next < prices.size() && p.bank.tabs() < kBankMaxTabs ? static_cast<u32>(std::min<u64>(prices[next], 0xFFFFFFFFull)) : 0;
        for (int i = 0; i < p.bank.slots(); ++i)
            if (!std::holds_alternative<std::monostate>(p.bank.at(kBankBase + i))) st.slots.push_back({kBankBase + i, p.bank.at(kBankBase + i)});
    }
    m_host.send(p.clientId, net::Channel::Control, net::encode(st), true);
}

void GameServer::closeBank(Player& p)
{
    if (!p.bankOpen) return;
    p.bankOpen = 0;
    sendBankState(p); // banker 0 closes the window
}

net::ActionResult GameServer::runBankAction(Player& p, const net::PlayerAction& a)
{
    const ItemDatabase& db = m_content.items;
    if (a.kind == net::ActionKind::BankClose)
    {
        closeBank(p);
        return done(a);
    }
    const Combatant* me = combatantOf(p.id);
    if (!me || !me->alive()) return fail(a, "Not now");
    if (a.kind == net::ActionKind::BankOpen)
    {
        const net::NetId id = static_cast<net::NetId>(a.intAt(0));
        auto vit = m_vendors.find(id);
        const VendorDef* def = vit != m_vendors.end() ? db.vendor(vit->second.vendor) : nullptr;
        const Combatant* bc = combatantOf(id);
        if (!def || !def->bank || !bc || bc->realm != p.realm) return fail(a, "That's not a banker");
        if (glm::length(bc->position - p.sim.state.position) > kBankRange) return fail(a, "Too far away");
        if (p.vendorOpen)
        {
            p.vendorOpen = 0;
            sendVendorStock(p, 0);
        }
        p.bankOpen = id;
        sendBankState(p);
        m_events.emit(GameEvent::OnNpcInteracted, {{"player", static_cast<double>(p.id)}, {"npc", def->id}});
        return done(a);
    }
    if (!p.bankOpen) return fail(a, "Talk to a banker first");

    std::string result;
    switch (a.kind)
    {
        case net::ActionKind::BankMove:
        {
            const int from = a.intAt(0, -1), to = a.intAt(1, -1);
            const auto usable = [&](int ref)
            { return Inventory::isBag(ref) || p.bank.isBank(ref); };
            if (!usable(from) || !usable(to)) return fail(a, "Pick a bag or bank slot");
            if (from == to) return done(a);
            SlotContent src = Inventory::isBag(from) ? p.inv.at(from) : p.bank.at(from);
            SlotContent dst = Inventory::isBag(to) ? p.inv.at(to) : p.bank.at(to);
            if (auto e = moveContents(src, dst, static_cast<u32>(std::max(0, a.intAt(2))), db); !e.empty()) return fail(a, e);
            for (const auto& [ref, c] : {std::pair<int, SlotContent*>{from, &src}, std::pair<int, SlotContent*>{to, &dst}})
            {
                if (Inventory::isBag(ref)) p.inv.set(ref, std::move(*c));
                else p.bank.set(ref, std::move(*c));
            }
            break;
        }
        case net::ActionKind::BankDeposit:
        {
            const int slot = a.intAt(0, -1);
            if (!Inventory::isBag(slot) || std::holds_alternative<std::monostate>(p.inv.at(slot))) return fail(a, "Deposit something from your bag");
            SlotContent item = p.inv.at(slot);
            // Top up stacks of the same kind first, then the first empty slot.
            if (auto* st = std::get_if<ItemStack>(&item))
                for (int i = 0; i < p.bank.slots() && st->count > 0; ++i)
                {
                    SlotContent dst = p.bank.at(kBankBase + i);
                    const auto* d = std::get_if<ItemStack>(&dst);
                    if (!d || !d->sameKind(*st)) continue;
                    if (moveContents(item, dst, 0, db).empty()) p.bank.set(kBankBase + i, std::move(dst));
                    st = std::get_if<ItemStack>(&item);
                    if (!st) break;
                }
            if (!std::holds_alternative<std::monostate>(item))
                for (int i = 0; i < p.bank.slots(); ++i)
                    if (std::holds_alternative<std::monostate>(p.bank.at(kBankBase + i)))
                    {
                        p.bank.set(kBankBase + i, std::move(item));
                        item = std::monostate{};
                        break;
                    }
            if (item == p.inv.at(slot)) return fail(a, "Your bank is full");
            p.inv.set(slot, std::move(item));
            break;
        }
        case net::ActionKind::BankBuyTab:
        {
            const auto& prices = m_content.config.bankTabPrices;
            const size_t next = static_cast<size_t>(p.bank.tabs() - kBankStartTabs);
            if (p.bank.tabs() >= kBankMaxTabs || next >= prices.size()) return fail(a, "Your bank has every tab already");
            const u64 price = prices[next];
            if (p.gold < price) return fail(a, std::format("You need {} gold", price));
            takeGold(p, price, "bank_tabs");
            p.bank.setTabs(p.bank.tabs() + 1);
            result = std::format("Bought bank tab {} for {} gold", p.bank.tabs(), price);
            saveCharacter(p, true); // gold spent: written now
            break;
        }
        default: return fail(a, "unknown action");
    }
    p.inventorySaveDirty = true;
    sendBankState(p);
    return done(a, result);
}

void GameServer::tickBank()
{
    for (auto& [_, p] : m_players)
    {
        if (!p.bankOpen) continue;
        const Combatant* bc = combatantOf(p.bankOpen);
        const Combatant* me = combatantOf(p.id);
        if (!bc || bc->realm != p.realm || !me || !me->alive() || glm::length(bc->position - p.sim.state.position) > kBankKeep) closeBank(p);
    }
}

} // namespace bq::sim
