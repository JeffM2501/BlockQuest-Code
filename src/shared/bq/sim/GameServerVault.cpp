// GameServer: the company vault (Stage 12 milestone 10; docs/SOCIAL.md#the-company-vault). The
// company_vault block in a company's leased hall opens it, to members only. Like the personal bank
// (GameServerBank.cpp) it has tabs of 36 slots (game.json companies.vault_tabs); anyone in the
// company puts things in, and taking things or gold out counts against their rank's daily limits
// (companies.ranks withdraw_items, withdraw_gold; -1 = none, the Leader has none). Each move
// changes the bag and the vault together and is written in one transaction with the character
// rows; the log keeps the newest kCompanyLogKept lines.
#include "bq/sim/GameServer.h"

#include "bq/sim/AuditDetail.h"
#include "bq/core/Log.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <format>

namespace bq::sim
{

namespace
{

constexpr float kVaultReach = 5.0f;   // to open it
constexpr float kVaultKeep = 7.0f;    // walking farther closes it
constexpr float kHallReach = 16.0f;   // a vault belongs to the hall whose clerk's post is this close
constexpr size_t kCompanyLogKept = 100;

net::ActionResult fail(const net::PlayerAction& a, std::string msg) { return {a.requestId, false, std::move(msg)}; }
net::ActionResult done(const net::PlayerAction& a, std::string msg = {}) { return {a.requestId, true, std::move(msg)}; }

i64 unixNow() { return static_cast<i64>(std::time(nullptr)); }
i64 today() { return unixNow() / 86400; }

std::optional<glm::vec3> hallPos(const std::string& key)
{
    int x = 0, y = 0, z = 0;
    if (std::sscanf(key.c_str(), "%d,%d,%d", &x, &y, &z) != 3) return std::nullopt;
    return glm::vec3(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)) + glm::vec3(0.5f);
}

glm::vec3 cellCentre(const glm::ivec3& c) { return glm::vec3(c) + glm::vec3(0.5f); }

bool nearHall(const std::string& key, const glm::ivec3& vault)
{
    const auto at = hallPos(key);
    if (!at) return false;
    const glm::vec3 d = *at - cellCentre(vault);
    return std::hypot(d.x, d.z) <= kHallReach && std::abs(d.y) <= kHallReach;
}

// What a slot holds, for the log: "20 Oak Log", "Iron Sword".
std::string whatOf(const SlotContent& c, const ItemDatabase& db)
{
    if (const auto* st = std::get_if<ItemStack>(&c))
    {
        const StackItemDef* d = db.item(st->item);
        return std::format("{} {}", st->count, d ? d->name : st->item);
    }
    if (const auto* g = std::get_if<GearInstance>(&c))
    {
        const GearDef* d = db.gear(g->gear);
        return d ? d->name : g->gear;
    }
    return {};
}

// A member's withdrawals so far today (counts from an earlier day start over).
void rollDay(persist::CompanyMemberRecord& m)
{
    if (m.outDay == today()) return;
    m.outDay = today();
    m.goldOut = 0;
    m.itemsOut = 0;
}

} // namespace

void GameServer::logCompany(persist::CompanyRecord& c, std::string text)
{
    if (text.size() > net::kCompanyLogTextMax) text.resize(net::kCompanyLogTextMax);
    c.log.push_back({unixNow(), std::move(text)});
    if (c.log.size() > kCompanyLogKept) c.log.erase(c.log.begin(), c.log.begin() + static_cast<std::ptrdiff_t>(c.log.size() - kCompanyLogKept));
    vaultChanged(c);
}

void GameServer::vaultChanged(const persist::CompanyRecord& c)
{
    for (auto& [_, o] : m_players)
        if (o.vaultCompany == c.id) o.vaultDirty = true;
}

void GameServer::sendCompanyVault(Player& p)
{
    p.vaultDirty = false;
    net::CompanyVault v;
    persist::CompanyRecord* c = p.vaultCompany ? companyOf(p.account) : nullptr;
    if (c && c->id == p.vaultCompany)
    {
        const auto& cfg = m_content.config.companies;
        v.open = true;
        v.tabs = static_cast<u8>(cfg.vaultTabs);
        const size_t slots = static_cast<size_t>(cfg.vaultTabs * kBankTabSlots);
        for (size_t i = 0; i < std::min(slots, c->vault.size()); ++i)
            if (!std::holds_alternative<std::monostate>(c->vault[i])) v.slots.push_back({kVaultBase + static_cast<int>(i), c->vault[i]});
        v.gold = static_cast<u32>(std::min<u64>(c->gold, 0xFFFFFFFFu));
        for (auto& m : c->members)
            if (m.account == p.account)
            {
                const auto& perms = cfg.ranks[std::min<u8>(m.rank, 3)];
                rollDay(m);
                if (m.rank != 0 && perms.withdrawGold >= 0)
                    v.goldLeft = static_cast<i32>(std::clamp<i64>(perms.withdrawGold - static_cast<i64>(m.goldOut), 0, 0x7FFFFFFF));
                if (m.rank != 0 && perms.withdrawItems >= 0)
                    v.itemsLeft = static_cast<i32>(std::clamp<i64>(perms.withdrawItems - static_cast<i64>(m.itemsOut), 0, 0x7FFFFFFF));
            }
        const i64 now = unixNow();
        for (auto it = c->log.rbegin(); it != c->log.rend() && v.log.size() < net::kCompanyLogSent; ++it)
            v.log.push_back({static_cast<u32>(std::clamp<i64>(now - it->at, 0, 0xFFFFFFFF)), it->text});
    }
    else
        p.vaultCompany = 0;
    m_host.send(p.clientId, net::Channel::Control, net::encode(v), true);
}

void GameServer::closeVault(Player& p)
{
    if (!p.vaultCompany) return;
    p.vaultCompany = 0;
    sendCompanyVault(p); // open = false closes the window
}

void GameServer::tickVaults()
{
    for (auto& [_, p] : m_players)
    {
        if (!p.vaultCompany) continue;
        const persist::CompanyRecord* c = companyOf(p.account);
        const Combatant* me = combatantOf(p.id);
        const bool keep = c && c->id == p.vaultCompany && nearHall(c->hall, p.vaultAt) && me && me->alive() && p.realm == kOverworld &&
            glm::length(cellCentre(p.vaultAt) - p.sim.state.position) <= kVaultKeep;
        if (!keep) closeVault(p);
        else if (p.vaultDirty) sendCompanyVault(p);
    }
}

net::ActionResult GameServer::runVaultAction(Player& p, const net::PlayerAction& a)
{
    if (a.kind == net::ActionKind::CompanyVaultClose)
    {
        closeVault(p);
        return done(a);
    }
    persist::CompanyRecord* c = companyOf(p.account);
    const Combatant* me = combatantOf(p.id);
    if (!me || !me->alive()) return fail(a, "Not now");
    const auto& cfg = m_content.config.companies;
    const ItemDatabase& db = m_content.items;
    if (a.kind == net::ActionKind::CompanyVaultOpen)
    {
        const glm::ivec3 cell{a.intAt(0), a.intAt(1), a.intAt(2)};
        const auto id = m_content.blockRegistry.find("company_vault");
        if (!id || p.realm != kOverworld || realmOf(p).world->voxelAt(cell.x, cell.y, cell.z).material() != *id) return fail(a, "That's not a company vault");
        if (glm::length(cellCentre(cell) - p.sim.state.position) > kVaultReach) return fail(a, "Too far away");
        if (!c || c->hall.empty() || !nearHall(c->hall, cell))
        {
            for (const auto& [_, other] : m_companies)
                if (!other.hall.empty() && nearHall(other.hall, cell)) return fail(a, std::format("This vault belongs to {}", other.name));
            return fail(a, "Only a company that leases this hall can open its vault");
        }
        if (p.bankOpen) closeBank(p);
        p.vaultCompany = c->id;
        p.vaultAt = cell;
        sendCompanyVault(p);
        return done(a);
    }
    if (!c || p.vaultCompany != c->id) return fail(a, "Open your company's vault first");
    auto me_ = std::find_if(c->members.begin(), c->members.end(), [&](const auto& m)
    { return m.account == p.account; });
    if (me_ == c->members.end()) return fail(a, "You're not in the company");
    rollDay(*me_);
    const auto& perms = cfg.ranks[std::min<u8>(me_->rank, 3)];
    const bool leader = me_->rank == 0;
    const size_t slots = static_cast<size_t>(cfg.vaultTabs * kBankTabSlots);
    if (c->vault.size() < slots) c->vault.resize(slots);
    std::string result;
    switch (a.kind)
    {
        case net::ActionKind::CompanyVaultMove:
        {
            const int from = a.intAt(0, -1), to = a.intAt(1, -1);
            const auto inVault = [&](int ref)
            { return ref >= kVaultBase && ref < kVaultBase + static_cast<int>(slots); };
            const auto usable = [&](int ref)
            { return Inventory::isBag(ref) || inVault(ref); };
            if (!usable(from) || !usable(to)) return fail(a, "Pick a bag or vault slot");
            if (from == to) return done(a);
            auto get = [&](int ref) -> SlotContent
            { return Inventory::isBag(ref) ? p.inv.at(ref) : c->vault[static_cast<size_t>(ref - kVaultBase)]; };
            const SlotContent before = get(from), beforeTo = get(to);
            SlotContent src = before, dst = beforeTo;
            if (auto e = moveContents(src, dst, static_cast<u32>(std::max(0, a.intAt(2))), db); !e.empty()) return fail(a, e);
            // What moved, and what came back if it was a swap (moveContents: into an empty slot,
            // onto a stack of the same kind, or a swap of whole slots).
            SlotContent moved = before, back;
            if (const auto* left = std::get_if<ItemStack>(&src))
            {
                const auto* was = std::get_if<ItemStack>(&before);
                if (was && was->sameKind(*left)) std::get<ItemStack>(moved).count -= left->count; // part of a stack
                else back = src;                                                                // a swap
            }
            else if (!std::holds_alternative<std::monostate>(src))
                back = src; // gear swapped back
            SlotContent out, in; // out of the vault into the bag; into the vault from the bag
            if (inVault(from) && Inventory::isBag(to))
            {
                out = moved;
                in = back;
            }
            else if (Inventory::isBag(from) && inVault(to))
            {
                in = moved;
                out = back;
            }
            const bool takes = !std::holds_alternative<std::monostate>(out);
            if (takes && !leader && perms.withdrawItems >= 0 && static_cast<i64>(me_->itemsOut) >= perms.withdrawItems)
                return fail(a, perms.withdrawItems == 0 ? std::string("Your rank can't take things from the vault") : std::format("Your rank may take {} thing{} a day from the vault", perms.withdrawItems, perms.withdrawItems == 1 ? "" : "s"));
            for (const auto& [ref, content] : {std::pair<int, SlotContent*>{from, &src}, std::pair<int, SlotContent*>{to, &dst}})
            {
                if (Inventory::isBag(ref)) p.inv.set(ref, std::move(*content));
                else c->vault[static_cast<size_t>(ref - kVaultBase)] = std::move(*content);
            }
            if (takes) ++me_->itemsOut;
            if (!std::holds_alternative<std::monostate>(in)) logCompany(*c, std::format("{} put {} in the vault.", p.name, whatOf(in, db)));
            if (takes) logCompany(*c, std::format("{} took {} from the vault.", p.name, whatOf(out, db)));
            for (const auto& [kind, content] : {std::pair<const char*, const SlotContent&>{"vault_in", in}, std::pair<const char*, const SlotContent&>{"vault_out", out}})
                if (!std::holds_alternative<std::monostate>(content))
                    audit(kind, p.account, {}, auditDetail({{"company", c->name}, {"items", auditItems({&content, 1}, m_content.items)}}));
            p.inventorySaveDirty = true;
            break;
        }
        case net::ActionKind::CompanyWithdraw:
        {
            const i64 amount = a.intAt(0);
            if (amount <= 0) return fail(a, "How much gold?");
            if (static_cast<u64>(amount) > c->gold) return fail(a, std::format("The purse holds {} gold", c->gold));
            if (!leader && perms.withdrawGold >= 0 && static_cast<i64>(me_->goldOut) + amount > perms.withdrawGold)
                return fail(a, perms.withdrawGold == 0 ? std::string("Your rank can't take gold from the purse") : std::format("Your rank may take {} gold a day from the purse ({} left today)", perms.withdrawGold, std::max<i64>(0, perms.withdrawGold - static_cast<i64>(me_->goldOut))));
            c->gold -= static_cast<u64>(amount);
            me_->goldOut += static_cast<u64>(amount);
            p.gold += static_cast<u64>(amount);
            p.characterSent = false;
            p.saveDirty = true;
            logCompany(*c, std::format("{} took {} gold from the purse.", p.name, amount));
            audit("vault_out", p.account, {}, auditDetail({{"company", c->name}, {"gold", amount}}));
            result = std::format("Took {} gold from the company purse", amount);
            break;
        }
        default: return fail(a, "Not a vault action");
    }
    vaultChanged(*c);
    saveCompany(*c);
    flushCharacters(false); // the bag (or gold) and the vault, in one transaction
    return done(a, result);
}

} // namespace bq::sim
