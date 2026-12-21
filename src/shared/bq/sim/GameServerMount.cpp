// Stage 15 milestone 9: mounts (docs/ITEMS_AND_CRAFTING.md#mounts).
//   A Bridle (an item, `mount` category) names a riding status: a status with a mount look and a
//   move_speed bonus. Using it stands you still for 2 s out of combat (the consumable cast:
//   moving or being hit interrupts it), then you ride. Using any Bridle while riding gets off.
//   Riding: no climbing or gathering. Being hit, attacking or casting, swimming, leaving the
//   overworld or dying gets you off. Other players see the mount through EntityAppearance.
#include "bq/sim/GameServer.h"

#include "bq/items/ItemData.h"

#include <format>

namespace bq::sim
{

namespace
{

net::ActionResult fail(const net::PlayerAction& a, std::string msg) { return {a.requestId, false, std::move(msg)}; }
net::ActionResult done(const net::PlayerAction& a, std::string msg = {}) { return {a.requestId, true, std::move(msg)}; }

} // namespace

const StatusDef* GameServer::mountOf(net::NetId id) const
{
    const Combatant* c = combatantOf(id);
    if (!c) return nullptr;
    for (const ActiveStatus& a : c->statuses.active())
        if (a.def && a.def->mount) return a.def;
    return nullptr;
}

std::string GameServer::mountBlocker(const Player& p, const StackItemDef& d) const
{
    const Combatant* me = combatantOf(p.id);
    if (!me || !me->alive()) return "You can't do that while dead";
    if (me->statuses.stunned()) return "You are stunned";
    if (p.use.active) return "You're already using something";
    if (p.cast.ability) return "You're busy casting";
    if (p.realm != kOverworld) return "You can't ride here";
    if (me->inCombat(m_now)) return "You can't ride in combat";
    if (p.sim.state.swimming()) return "You can't ride in water";
    if (p.sim.state.climbing) return "You can't ride while climbing";
    if (p.level < d.mount->level) return std::format("You need level {} to ride {}", d.mount->level, d.name);
    return {};
}

std::optional<net::ActionResult> GameServer::useMount(Player& p, const net::PlayerAction& a)
{
    const int slot = a.intAt(0, -1);
    const auto* st = Inventory::isBag(slot) ? std::get_if<ItemStack>(&p.inv.at(slot)) : nullptr;
    const StackItemDef* d = st ? m_content.items.item(st->item) : nullptr;
    if (!d || !d->mount) return std::nullopt;
    if (mountOf(p.id))
    {
        dismount(p, nullptr);
        return done(a, "You get off");
    }
    if (const std::string why = mountBlocker(p, *d); !why.empty()) return fail(a, why);
    const Combatant* me = combatantOf(p.id);
    p.use = {};
    p.use.item = d->id;
    p.use.slot = slot;
    p.use.from = p.sim.state.position;
    p.use.health = me->vitals.health;
    p.use.end = m_now + d->mount->castTime;
    p.use.active = true;
    if (d->mount->castTime <= 0.0)
    {
        if (const std::string why = finishMount(p, *d); !why.empty()) return fail(a, why);
        return done(a);
    }
    return done(a, "Summoning " + d->name + "...");
}

std::string GameServer::finishMount(Player& p, const StackItemDef& d)
{
    p.use.active = false;
    if (!p.inv.count(d.id)) return "You don't have " + d.name + " any more";
    if (const std::string why = mountBlocker(p, d); !why.empty()) return why;
    const StatusDef* s = m_content.combat.status(d.mount->status);
    if (!s || !s->mount) return "That mount is missing";
    applyStatus(p.id, *s, p.id);
    breakHidden(p.id);
    p.statsDirty = true; // EntityAppearance carries the mount
    return {};
}

void GameServer::dismount(Player& p, const char* why)
{
    const StatusDef* s = mountOf(p.id);
    if (!s) return;
    Combatant* c = combatantOf(p.id);
    std::vector<ActiveStatus> gone;
    if (c && c->statuses.remove(s->id, 0, &gone)) statusesEnded(p.id, gone, "dismounted");
    p.statsDirty = true;
    if (why && *why) message(p, why);
}

void GameServer::dismountEntity(net::NetId id, const char* why)
{
    if (Player* p = playerByEntity(id); p && mountOf(id)) dismount(*p, why);
}

void GameServer::tickMounts()
{
    for (auto& [_, p] : m_players)
    {
        const StatusDef* s = mountOf(p.id);
        if (s)
        {
            const Combatant* c = combatantOf(p.id);
            if (!c || !c->alive()) dismount(p, nullptr);
            else if (p.realm != kOverworld) dismount(p, nullptr);
            else if (p.sim.state.swimming()) dismount(p, "You slide off into the water");
            s = mountOf(p.id);
        }
        // Statuses can also end elsewhere (dying, a purge): the appearance follows either way.
        if ((s ? ItemDatabase::hashId(s->id) : 0u) != p.appearanceData.mount) p.statsDirty = true;
    }
}

} // namespace bq::sim
