// GameServer: caravans (Stage 10; docs/WORLD_MAP_AND_TRAVEL.md#caravans). Every town gets a
// Caravan Master (game.json travel.master) at its arrival point when a player comes near. Talking
// to one offers Travel; the travel window lists the towns this character has visited with a fee
// for each (base plus a price per started 100 m, capped). Paying takes the player to the
// destination town's arrival point, next to its Caravan Master. Walking away closes the window.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"
#include "bq/net/MapMessages.h"
#include "bq/worldgen/TownPlanner.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace bq::sim
{

namespace
{

constexpr float kCaravanRange = 5.0f;    // to open the window
constexpr float kCaravanKeep = 7.0f;     // walking farther from the master closes it
constexpr float kActivateRange = 128.0f; // a town gets its master when a player is this close to its bounds
constexpr float kArriveOffset = 3.0f;    // travellers arrive this far south of the master

net::ActionResult fail(const net::PlayerAction& a, std::string msg) { return {a.requestId, false, std::move(msg)}; }
net::ActionResult done(const net::PlayerAction& a, std::string msg = {}) { return {a.requestId, true, std::move(msg)}; }

u64 keyOf(i32 x, i32 z) { return (static_cast<u64>(static_cast<u32>(x)) << 32) | static_cast<u32>(z); }

glm::vec2 centreOf(const TownSite& s) { return {static_cast<float>(s.centerX) + 0.5f, static_cast<float>(s.centerZ) + 0.5f}; }

} // namespace

u32 GameServer::caravanFee(float metres) const
{
    const auto& t = m_content.config.travel;
    const u64 steps = static_cast<u64>(std::ceil(std::max(0.0f, metres) / 100.0f));
    return static_cast<u32>(std::min<u64>(t.maxFee, t.baseFee + steps * t.feePer100m));
}

void GameServer::activateCaravans(const glm::vec3& near)
{
    if (!m_generator) return;
    const TownPlanner& planner = m_generator->placer().towns();
    const CreatureDef* def = m_content.combat.creature(m_content.config.travel.master);
    if (!planner.enabled() || !def) return;
    const i32 x = floorToInt(near.x), z = floorToInt(near.z), r = static_cast<i32>(kActivateRange);
    for (const auto& plan : planner.plansTouching(x - r, z - r, x + r, z + r))
    {
        if (!plan || !plan->site.def) continue;
        const u64 key = keyOf(plan->site.regionX, plan->site.regionZ);
        if (m_caravanTowns.contains(key)) continue;
        Realm& world = realm(kOverworld);
        const float mx = static_cast<float>(plan->spawnX) + 0.5f, mz = static_cast<float>(plan->spawnZ) + 0.5f;
        const glm::vec3 at{mx, world.source->surfaceHeight(plan->spawnX, plan->spawnZ), mz};
        net::NetId id = addServicePost(at, 3.14159f, *def, {}, true); // Stage 11: day and night staff
        if (!id) id = spawnCreatureAt(world, *def, at, 3.14159f, -1); // facing south, where travellers arrive
        m_caravanTowns[key] = id;
        if (!id) continue;
        if (Combatant* c = combatantOf(id)) c->npc = true;
        m_caravanMasters[id] = {plan->site.regionX, plan->site.regionZ};
        BQ_LOG_DEBUG("server", "caravan master for {} at {:.0f}, {:.0f}", plan->site.name, mx, mz);
    }
}

void GameServer::sendCaravanState(Player& p)
{
    net::CaravanState st;
    const auto it = p.caravanOpen ? m_caravanMasters.find(p.caravanOpen) : m_caravanMasters.end();
    if (it != m_caravanMasters.end() && m_generator)
    {
        const TownPlanner& planner = m_generator->placer().towns();
        st.master = p.caravanOpen;
        const auto here = planner.siteInRegion(it->second.regionX, it->second.regionZ);
        if (here)
        {
            st.from = here->name;
            for (const TownKey& t : p.map.explored.towns())
            {
                if (t == it->second) continue;
                const auto site = planner.siteInRegion(t.regionX, t.regionZ);
                if (!site) continue;
                const float metres = glm::length(centreOf(*site) - centreOf(*here));
                st.destinations.push_back({t, site->name, caravanFee(metres), static_cast<u32>(metres)});
            }
            std::sort(st.destinations.begin(), st.destinations.end(), [](const auto& a, const auto& b)
            { return a.metres != b.metres ? a.metres < b.metres : a.name < b.name; });
            if (st.destinations.size() > net::kMaxCaravanDestinations) st.destinations.resize(net::kMaxCaravanDestinations);
        }
    }
    m_host.send(p.clientId, net::Channel::Control, net::encode(st), true);
}

void GameServer::closeCaravan(Player& p)
{
    if (!p.caravanOpen) return;
    p.caravanOpen = 0;
    sendCaravanState(p); // master 0 closes the window
}

net::ActionResult GameServer::runCaravanAction(Player& p, const net::PlayerAction& a)
{
    if (a.kind == net::ActionKind::CaravanClose)
    {
        closeCaravan(p);
        return done(a);
    }
    const Combatant* me = combatantOf(p.id);
    if (!me || !me->alive()) return fail(a, "Not now");
    if (a.kind == net::ActionKind::CaravanOpen)
    {
        const auto id = static_cast<net::NetId>(a.intAt(0));
        const Combatant* mc = combatantOf(id);
        if (!m_caravanMasters.contains(id) || !mc || mc->realm != p.realm) return fail(a, "That's not a Caravan Master");
        if (glm::length(mc->position - p.sim.state.position) > kCaravanRange) return fail(a, "Too far away");
        p.caravanOpen = id;
        sendCaravanState(p);
        return done(a);
    }
    if (a.kind != net::ActionKind::CaravanTravel) return fail(a, "unknown action");
    if (!p.caravanOpen) return fail(a, "Talk to a Caravan Master first");
    const auto from = m_caravanMasters.find(p.caravanOpen);
    const Combatant* mc = combatantOf(p.caravanOpen);
    if (from == m_caravanMasters.end() || !mc || mc->realm != p.realm || glm::length(mc->position - p.sim.state.position) > kCaravanKeep)
    {
        closeCaravan(p);
        return fail(a, "Too far away");
    }
    if (me->inCombat(m_now)) return fail(a, "Not while you're fighting");
    const TownKey to{a.intAt(0), a.intAt(1)};
    if (to == from->second) return fail(a, "You're here already");
    if (!p.map.explored.visited(to)) return fail(a, "You haven't been there yet");
    const TownPlanner& planner = m_generator->placer().towns();
    const auto here = planner.siteInRegion(from->second.regionX, from->second.regionZ);
    const auto plan = planner.planInRegion(to.regionX, to.regionZ);
    if (!here || !plan) return fail(a, "The caravans don't go there");
    const u32 fee = caravanFee(glm::length(centreOf(plan->site) - centreOf(*here)));
    if (p.gold < fee) return fail(a, std::format("You need {} gold", fee));
    if (fee) takeGold(p, fee, "travel");
    p.caravanOpen = 0;
    sendCaravanState(p);
    const Realm& world = realm(kOverworld);
    const float x = static_cast<float>(plan->spawnX) + 0.5f, z = static_cast<float>(plan->spawnZ) + 0.5f + kArriveOffset;
    debugTeleport(p.id, {x, world.source->surfaceHeight(floorToInt(x), floorToInt(z)) + 1.0f, z});
    saveCharacter(p, true); // gold spent and moved: written now
    m_events.emit(GameEvent::OnNpcInteracted, {{"player", static_cast<double>(p.id)}, {"npc", m_content.config.travel.master}});
    return done(a, std::format("The caravan takes you to {} for {} gold", plan->site.name, fee));
}

void GameServer::tickCaravans()
{
    for (auto& [_, p] : m_players)
    {
        if (!p.caravanOpen) continue;
        const Combatant* mc = combatantOf(p.caravanOpen);
        const Combatant* me = combatantOf(p.id);
        if (!mc || mc->realm != p.realm || !me || !me->alive() || glm::length(mc->position - p.sim.state.position) > kCaravanKeep) closeCaravan(p);
    }
}

} // namespace bq::sim
