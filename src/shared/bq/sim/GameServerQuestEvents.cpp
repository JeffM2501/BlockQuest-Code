// GameServer, Stage 11: what Lua needs to run escort and defend objectives (docs/QUESTS.md#escort-and-defend).
// Scripts move and aim creatures, remove them, and find the ground and places in the world;
// assets/scripts/lib/quest_events.lua builds escorts and defences from these.
#include "bq/sim/GameServer.h"

#include "bq/worldgen/StampPlacer.h"
#include "bq/worldgen/TownPlanner.h"
#include "bq/worldgen/WorldGenerator.h"

#include <glm/geometric.hpp>
#include <sol/sol.hpp>

#include <algorithm>
#include <cmath>

namespace bq::sim
{

namespace
{
constexpr float kMoveToReach = 60.0f;   // one leg of bq.moveTo (a path search stays bounded)
constexpr double kPlacesReach = 1000.0; // bq.places radius
constexpr size_t kPlacesMax = 32;
} // namespace

void GameServer::despawnScripted(std::vector<net::NetId>& out)
{
    auto add = [&](net::NetId id)
    {
        if (std::find(out.begin(), out.end(), id) == out.end()) out.push_back(id);
    };
    for (net::NetId id : m_scriptDespawns)
        if (const Combatant* c = combatantOf(id); c && !c->isPlayer) add(id);
    m_scriptDespawns.clear();
    // Overworld script spawns outlive nothing: once their summoner (a player who left, an escort
    // that was removed) is gone and they're out of the fight, they leave. Dungeons reset their own.
    for (const auto [e, c, cr] : m_reg.view<const Combatant, const Creature>().each())
        if (cr.summoner && c.realm == kOverworld && !combatantOf(cr.summoner) && cr.state != AiState::Combat && !c.inCombat(m_now)) add(c.id);
}

void GameServer::bindQuestEventApi()
{
    sol::state& lua = m_scripts->lua();
    sol::table bq = lua["bq"];
    auto creatureAt = [this](double id) -> std::pair<Combatant*, Creature*>
    {
        const entt::entity e = entityOf(static_cast<net::NetId>(id));
        if (e == entt::null) return {nullptr, nullptr};
        return {m_reg.try_get<Combatant>(e), m_reg.try_get<Creature>(e)};
    };

    // bq.moveTo(creature, x, y, z) -> true if it will walk there: its home moves, so an idle
    // creature walks to it and a fight's leash runs from it. At most 60 m away (walk in legs).
    // Not npcs (staff and townsfolk keep their routines) or wanderers.
    bq.set_function("moveTo", [creatureAt](double id, double x, double y, double z) -> bool
    {
        auto [c, cr] = creatureAt(id);
        if (!c || !cr || !c->alive() || cr->def->npc || cr->wanderer || cr->folk || cr->def->dummy) return false;
        const glm::vec3 to{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
        if (!std::isfinite(to.x) || !std::isfinite(to.y) || !std::isfinite(to.z)) return false;
        if (glm::length(glm::vec2(to.x - c->position.x, to.z - c->position.z)) > kMoveToReach) return false;
        cr->home = to;
        cr->path.clear();
        return true;
    });
    // bq.attack(creature, target) -> true if it now fights the target: a creature it's hostile to
    // (an escort, a guard) or a player. It keeps to that target until it dies or leashes.
    bq.set_function("attack", [this, creatureAt](double id, double target) -> bool
    {
        auto [c, cr] = creatureAt(id);
        const Combatant* t = combatantOf(static_cast<net::NetId>(target));
        if (!c || !cr || !t || !c->alive() || !t->alive() || t->id == c->id || t->realm != c->realm) return false;
        if (cr->def->dummy || cr->def->passive || cr->evading || !hostile(*c, *t)) return false;
        if (cr->state == AiState::Idle) creatureAggro(*c, *cr, t->id);
        cr->target = t->id;
        cr->threat[t->id] += 1.0;
        cr->lastCloser = m_now;
        cr->bestDistance = 1e9f;
        return true;
    });
    // bq.despawn(creature) -> true if it will leave at the end of this tick (no loot, no XP, no
    // OnCreatureKilled). Players can't be despawned.
    bq.set_function("despawn", [this, creatureAt](double id) -> bool
    {
        auto [c, cr] = creatureAt(id);
        if (!c || !cr) return false;
        m_scriptDespawns.push_back(c->id);
        return true;
    });
    // bq.groundY(x, z) -> y, wet: where to stand at (x, z) in the overworld, and whether water
    // covers it there.
    bq.set_function("groundY", [this](double x, double z) -> std::tuple<double, bool>
    {
        if (!std::isfinite(x) || !std::isfinite(z) || !m_realms.contains(kOverworld)) return {0.0, false};
        const Realm& w = realm(kOverworld);
        const i32 ix = static_cast<i32>(std::floor(x)), iz = static_cast<i32>(std::floor(z));
        return {static_cast<double>(w.source->surfaceHeight(ix, iz)), w.source->wetAt(ix, iz)};
    });
    // bq.places(x, z, radius [, kind]) -> { {kind, type, town, tags, unique, x, y, z, distance} }
    // nearest first: POIs and town parts (kind: the stamp id, e.g. "shrine") and towns (kind: the
    // town type, town = true) whose centre is within radius (<= 1000 m) of (x, z) in the overworld.
    // At most 32.
    auto collectPlaces = [this](sol::this_state s, double x, double z, double radius,
                             const std::optional<std::string>& kind, const std::optional<std::string>& tag) -> sol::table
    {
        sol::state_view L(s);
        sol::table out = L.create_table();
        if (!m_generator || !std::isfinite(x) || !std::isfinite(z) || !(radius > 0.0)) return out;
        const double r = std::min(radius, kPlacesReach);
        struct Found
        {
            std::string kind;
            std::string type;
            bool town;
            bool unique;
            std::vector<std::string> tags;
            double x, y, z, d;
        };
        std::vector<Found> found;
        auto consider = [&](const std::string& k, const std::string& type, bool town, bool unique,
                            const std::vector<std::string>& tags, double px, double py, double pz)
        {
            if (kind && *kind != k) return;
            if (tag && std::find(tags.begin(), tags.end(), *tag) == tags.end()) return;
            const double d = std::hypot(px - x, pz - z);
            if (d <= r) found.push_back({k, type, town, unique, tags, px, py, pz, d});
        };
        const i32 x0 = static_cast<i32>(std::floor(x - r)), z0 = static_cast<i32>(std::floor(z - r));
        const i32 x1 = static_cast<i32>(std::ceil(x + r)), z1 = static_cast<i32>(std::ceil(z + r));
        const StampPlacer& placer = m_generator->placer();
        for (const auto& ps : placer.placementsTouching(x0, z0, x1, z1))
            if (ps.stamp)
                consider(ps.stamp->meta.id, ps.stamp->meta.type, false, ps.stamp->meta.placement.unique,
                    ps.stamp->meta.tags, ps.minX + ps.sizeX * 0.5, ps.groundY, ps.minZ + ps.sizeZ * 0.5);
        if (!tag && placer.towns().enabled())
            for (const auto& plan : placer.towns().plansTouching(x0, z0, x1, z1))
                if (plan && plan->site.def)
                {
                    const double cx = plan->site.centerX + 0.5, cz = plan->site.centerZ + 0.5;
                    consider(plan->site.def->id, "town", true, false, {}, cx,
                        m_generator->surfaceHeight(plan->site.centerX, plan->site.centerZ), cz);
                }
        std::sort(found.begin(), found.end(), [](const Found& a, const Found& b)
        { return a.d < b.d; });
        if (found.size() > kPlacesMax) found.resize(kPlacesMax);
        int n = 1;
        for (const auto& f : found)
        {
            sol::table t = L.create_table();
            t["kind"] = f.kind;
            t["type"] = f.type;
            t["town"] = f.town;
            t["unique"] = f.unique;
            sol::table tagsT = L.create_table();
            for (size_t i = 0; i < f.tags.size(); ++i) tagsT[i + 1] = f.tags[i];
            t["tags"] = tagsT;
            t["x"] = f.x;
            t["y"] = f.y;
            t["z"] = f.z;
            t["distance"] = f.d;
            out[n++] = t;
        }
        return out;
    };

    bq.set_function("places", [collectPlaces](sol::this_state s, double x, double z, double radius, sol::optional<std::string> kind)
    {
        std::optional<std::string> k;
        if (kind) k = *kind;
        return collectPlaces(s, x, z, radius, k, std::nullopt);
    });

    // bq.placesByTag(x, z, radius, tag) -> { {kind, type, town, tags, unique, x, y, z, distance} }
    // nearest first: placed POIs within radius (<= 1000 m) of (x, z) whose stamp carries `tag`.
    bq.set_function("placesByTag", [collectPlaces](sol::this_state s, double x, double z, double radius, const std::string& tag)
    {
        if (tag.empty()) return sol::state_view(s).create_table();
        return collectPlaces(s, x, z, radius, std::nullopt, tag);
    });

    // bq.stampsWithTag([tag]) -> { {id, type, tags, unique, min_distance, min_distance_from_tags} }
    // lists loaded stamps matching `tag` (or all loaded stamps when `tag` is omitted/empty).
    bq.set_function("stampsWithTag", [this](sol::this_state s, sol::optional<std::string> tag)
    {
        sol::state_view L(s);
        sol::table out = L.create_table();
        if (!m_generator) return out;
        int n = 1;
        for (const auto& st : m_generator->placer().library().stamps())
        {
            if (tag && !tag->empty() && !st.meta.hasTag(*tag)) continue;
            sol::table t = L.create_table();
            t["id"] = st.meta.id;
            t["type"] = st.meta.type;
            t["unique"] = st.meta.placement.unique;
            t["min_distance"] = st.meta.placement.minDistance;
            sol::table tagsT = L.create_table();
            for (size_t i = 0; i < st.meta.tags.size(); ++i) tagsT[i + 1] = st.meta.tags[i];
            t["tags"] = tagsT;
            sol::table distsT = L.create_table();
            for (const auto& [dt, dv] : st.meta.placement.minDistanceFromTags) distsT[dt] = dv;
            t["min_distance_from_tags"] = distsT;
            out[n++] = t;
        }
        return out;
    });
}

} // namespace bq::sim
