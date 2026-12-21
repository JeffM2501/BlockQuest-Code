// GameServer: consumables (Stage 9; docs/ITEMS_AND_CRAFTING.md#consumables). UseItem on a bag
// slot holding a consumable checks its rules (cooldown group, in or out of combat, stunned, dead),
// then either uses it at once or starts a cast that moving or taking damage interrupts. One item
// is taken from the stack when it lands. Cooldowns are per player and cooldown group, and are not
// saved.
#include "bq/sim/GameServer.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace bq::sim
{

namespace
{

constexpr float kUseMoveTolerance = 0.5f; // metres a cast may drift before it is interrupted

net::ActionResult fail(const net::PlayerAction& a, std::string msg) { return {a.requestId, false, std::move(msg)}; }
net::ActionResult done(const net::PlayerAction& a, std::string msg = {}) { return {a.requestId, true, std::move(msg)}; }

const StackItemDef* consumableAt(const Inventory& inv, const ItemDatabase& db, int slot, const ItemStack** stack = nullptr)
{
    const auto* st = Inventory::isBag(slot) ? std::get_if<ItemStack>(&inv.at(slot)) : nullptr;
    if (!st || st->count == 0 || (!st->variant.empty() && db.part(st->item))) return nullptr; // Stage 10: consumables may carry an add-in variant
    const StackItemDef* d = db.item(st->item);
    if (!d || !d->consumable) return nullptr;
    if (stack) *stack = st;
    return d;
}

} // namespace

std::string GameServer::consumeBlocker(Player& p, const StackItemDef& d) const
{
    const ConsumableDef& c = *d.consumable;
    const Combatant* me = combatantOf(p.id);
    if (!me || !me->alive()) return "You can't do that while dead";
    if (me->statuses.stunned()) return "You are stunned";
    if (p.use.active) return "You're already using something";
    if (p.cast.ability) return "You're busy casting";
    if (const auto it = p.itemCooldownUntil.find(c.cooldownGroup); it != p.itemCooldownUntil.end() && it->second.until > m_now)
        return std::format("{} isn't ready yet ({:.0f}s)", d.name, std::ceil(it->second.until - m_now));
    const bool fighting = me->inCombat(m_now);
    if (c.when == ConsumableDef::When::OutOfCombat && fighting) return "You can't use that in combat";
    if (c.when == ConsumableDef::When::Combat && !fighting) return "You can only use that in combat";
    return {};
}

std::optional<net::ActionResult> GameServer::useConsumable(Player& p, const net::PlayerAction& a)
{
    const int slot = a.intAt(0, -1);
    const StackItemDef* d = consumableAt(p.inv, m_content.items, slot);
    if (!d) return std::nullopt; // not a consumable: quest items and the rest
    if (const std::string why = consumeBlocker(p, *d); !why.empty()) return fail(a, why);
    const Combatant* me = combatantOf(p.id);
    p.use = {};
    p.use.item = d->id;
    p.use.variant = std::get<ItemStack>(p.inv.at(slot)).variant;
    p.use.slot = slot;
    p.use.from = p.sim.state.position;
    p.use.health = me->vitals.health;
    p.use.end = m_now + d->consumable->castTime;
    p.use.active = true;
    if (d->consumable->castTime <= 0.0)
    {
        if (const std::string why = finishConsumable(p); !why.empty()) return fail(a, why);
        return done(a);
    }
    return done(a, "Using " + d->name + "...");
}

std::string GameServer::finishConsumable(Player& p)
{
    p.use.active = false;
    const StackItemDef* d = m_content.items.item(p.use.item);
    if (d && d->mount) return finishMount(p, *d); // Stage 15: a Bridle's summoning
    Combatant* me = combatantOf(p.id);
    if (!d || !d->consumable || !me || !me->alive()) return "You can't do that now";
    // Take one: from the slot it was used from if it is still there (the bag may have moved).
    const ItemStack* st = nullptr;
    if (consumableAt(p.inv, m_content.items, p.use.slot, &st) == d && st->variant == p.use.variant)
    {
        ItemStack left = *st;
        --left.count;
        p.inv.set(p.use.slot, left.count ? SlotContent{left} : SlotContent{});
    }
    else if (!p.inv.take(d->id, p.use.variant, 1))
        return "You don't have " + m_content.items.displayName(d->id, p.use.variant) + " any more";

    const ConsumableDef c = m_content.items.consumable(*d, p.use.variant); // with the variant's bonuses (Stage 10)
    if (c.cooldown > 0.0)
    {
        p.itemCooldownUntil[c.cooldownGroup] = {m_now + c.cooldown, c.cooldown};
        p.characterSent = false; // CharacterState carries the cooldown to the action bar
    }
    if (c.heal > 0.0)
    {
        const double before = me->vitals.health;
        me->vitals.health = std::min(me->vitals.maxHealth, me->vitals.health + c.heal);
        m_combatEvents.push_back({p.id, p.id, ItemDatabase::hashId(d->id), static_cast<u8>(HitKind::Hit), static_cast<f32>(me->vitals.health - before)});
    }
    me->vitals.mana = std::min(me->vitals.maxMana, me->vitals.mana + c.mana);
    me->vitals.stamina = std::min(me->vitals.maxStamina, me->vitals.stamina + c.stamina);
    for (const std::string& id : c.clearStatus)
    {
        if (id == "harmful")
        {
            purgeStatuses(*me, true, "cured");
            continue;
        }
        std::vector<ActiveStatus> gone;
        if (me->statuses.remove(id, 0, &gone)) statusesEnded(me->id, gone, "cured");
    }
    for (const std::string& id : c.applyStatus)
        if (const StatusDef* s = m_content.combat.status(id)) applyStatus(p.id, *s, p.id);
    return {};
}

void GameServer::tickConsumables(double now)
{
    for (auto& [_, p] : m_players)
    {
        if (!p.use.active) continue;
        const Combatant* me = combatantOf(p.id);
        const char* interrupted = nullptr;
        if (!me || !me->alive()) interrupted = "";
        else if (glm::distance(p.sim.state.position, p.use.from) > kUseMoveTolerance) interrupted = "You moved";
        else if (me->vitals.health < p.use.health) interrupted = "You were hit";
        else if (me->statuses.stunned()) interrupted = "You were stunned";
        if (interrupted)
        {
            p.use.active = false;
            if (*interrupted)
                if (const StackItemDef* d = m_content.items.item(p.use.item)) message(p, std::string(interrupted) + ": " + d->name + " interrupted");
            continue;
        }
        if (now < p.use.end) continue;
        if (const std::string why = finishConsumable(p); !why.empty()) message(p, why);
    }
}

double GameServer::itemCooldownLeft(net::NetId player, const std::string& group) const
{
    for (const auto& [_, p] : m_players)
        if (p.id == player)
        {
            const auto it = p.itemCooldownUntil.find(group);
            return it == p.itemCooldownUntil.end() ? 0.0 : std::max(0.0, it->second.until - m_now);
        }
    return 0.0;
}

bool GameServer::usingItem(net::NetId player) const
{
    for (const auto& [_, p] : m_players)
        if (p.id == player) return p.use.active;
    return false;
}

} // namespace bq::sim
