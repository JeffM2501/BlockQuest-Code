// GameServer: wandering mobs (docs/AI_AND_NAVIGATION.md, "Wandering mobs").
//
// Every few seconds each overworld player may get a group of creatures from the mob table of the
// biome where they spawn: the surface list, or the cave list when the player is underground (they
// then spawn in the caves around the player). They spawn out of sight (game.json
// wandering_mobs.spawn_min .. spawn_max away), never in or near a town, and roam with no fixed
// home, so they drift across biome borders. Nobody near (despawn) and not fighting: they leave.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"
#include "bq/items/GearRoller.h"
#include "bq/schema/Definitions.h"
#include "bq/worldgen/TownPlanner.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace bq::sim
{

namespace
{

constexpr int kTries = 10;            // spots tried per spawn attempt
constexpr float kCaveScan = 10.0f;    // metres above and below the player searched for a cave floor
constexpr float kCaveRoof = 3.0f;     // a cave spot is at least this far under the surface
constexpr float kFollow = 3.0f;       // followers keep within this of their leader

float flatDistance(const glm::vec3& a, const glm::vec3& b)
{
    const float dx = a.x - b.x, dz = a.z - b.z;
    return std::sqrt(dx * dx + dz * dz);
}

} // namespace

bool GameServer::nearTown(float x, float z, float margin) const
{
    const TownPlanner& planner = m_generator->placer().towns();
    if (!planner.enabled()) return false;
    const i32 m = static_cast<i32>(std::ceil(margin));
    const i32 ix = floorToInt(x), iz = floorToInt(z);
    for (const auto& plan : planner.plansTouching(ix - m, iz - m, ix + m, iz + m))
        if (plan && plan->site.def) return true;
    return false;
}

const BiomeMob* GameServer::missingQuestMob(const Player& p, const BiomeDef& biome, bool inCave, float distance, float depth, u32* outNeed) const
{
    if (p.quests.log.active.empty()) return nullptr;
    const auto& list = inCave ? biome.caveMobs : biome.surfaceMobs;
    if (list.empty()) return nullptr;
    const auto& cfg = m_content.config.wandering;
    double totalWeight = 0.0;
    for (const BiomeMob& bm : list)
        if (bm.fits(distance, depth) && bm.weight > 0.0f) totalWeight += bm.weight;
    if (totalWeight <= 0.0) return nullptr;

    for (const auto& a : p.quests.log.active)
    {
        const QuestDef* q = m_content.quests.find(a.id);
        if (!q) continue;
        for (size_t i = 0; i < q->objectives.size(); ++i)
        {
            const QuestObjective& o = q->objectives[i];
            if (o.kind != ObjectiveKind::Kill) continue;
            const u32 have = p.quests.log.count(*q, a, i, &p.inv);
            if (have >= o.count) continue;
            const BiomeMob* match = nullptr;
            for (const BiomeMob& bm : list)
                if (bm.creature == o.target && bm.fits(distance, depth))
                {
                    match = &bm;
                    break;
                }
            if (!match) continue;
            const u32 needed = o.count - have;
            // Count how many living instances of this target are already near the player.
            u32 aliveNear = 0;
            for (const auto [e, c, cr] : m_reg.view<const Combatant, const Creature>().each())
            {
                if (c.realm != kOverworld || !c.alive() || !cr.def || cr.def->id != o.target) continue;
                if (glm::length(c.position - p.sim.state.position) <= static_cast<float>(cfg.despawn)) ++aliveNear;
            }
            const bool uncommon = (match->weight / totalWeight) < 0.35;
            if (aliveNear == 0 || (uncommon && aliveNear < needed))
            {
                if (outNeed) *outNeed = needed;
                return match;
            }
        }
    }
    return nullptr;
}

void GameServer::tickWanderers(double now)
{
    if (!m_cfg.wanderingMobs) return;
    const auto& cfg = m_content.config.wandering;

    // Leave when nobody is near (and not fighting), and count who is near each player.
    std::vector<net::NetId> gone;
    std::unordered_map<u32, int> nearby; // clientId -> wanderers within despawn range
    for (auto [e, c, cr] : m_reg.view<Combatant, Creature>().each())
    {
        if (!cr.wanderer || c.realm != kOverworld || !c.alive()) continue;
        float closest = 1e9f;
        for (const auto& [clientId, p] : m_players)
        {
            if (p.realm != kOverworld) continue;
            const float d = glm::length(p.sim.state.position - c.position);
            closest = std::min(closest, d);
            if (d <= static_cast<float>(cfg.despawn)) ++nearby[clientId];
        }
        if (closest > static_cast<float>(cfg.despawn) && !c.inCombat(now) && cr.state != AiState::Combat) gone.push_back(c.id);
    }
    for (net::NetId id : gone)
    {
        for (auto& [_, rs] : m_rares) // Stage 15: a rare that wandered off may come back any time
            if (rs.alive == id)
            {
                rs.alive = 0;
                rs.readyAt = now;
            }
        removeCombatant(id);
        m_removedEntities.push_back(id);
        for (auto& [_, p] : m_players) p.view->forget(id);
    }
    if (!gone.empty()) BQ_LOG_DEBUG("server", "wandering mobs: {} left (nobody near)", gone.size());

    for (auto& [clientId, p] : m_players)
    {
        if (p.realm != kOverworld || now < p.nextWander) continue;
        // Randomised so players' attempts don't line up.
        p.nextWander = now + cfg.interval * (0.5 + static_cast<double>(rollCount(0, 1000)) / 1000.0);
        const Combatant* pc = combatantOf(p.id);
        if (!pc || !pc->alive() || !p.settled) continue;
        const glm::vec3 at = p.sim.state.position;
        const auto& biomes = m_generator->data().biomes;
        const int bi = m_generator->biomeAt(floorToInt(at.x), floorToInt(at.z));
        const float density = bi >= 0 && static_cast<size_t>(bi) < biomes.size() ? biomes[static_cast<size_t>(bi)].mobDensity : 1.0f;
        const int cap = static_cast<int>(std::lround(cfg.perPlayer * static_cast<double>(density)));
        // Ensure uncommon/missing active kill-quest mobs can still spawn even if common mobs hit the cap.
        const BiomeMob* questPick = nullptr;
        u32 questNeed = 0;
        if (bi >= 0 && static_cast<size_t>(bi) < biomes.size())
        {
            const BiomeDef& biome = biomes[static_cast<size_t>(bi)];
            const bool inCave = at.y < realm(kOverworld).source->surfaceHeight(floorToInt(at.x), floorToInt(at.z)) - static_cast<float>(cfg.caveDepth);
            const float distance = std::sqrt(at.x * at.x + at.z * at.z);
            const float depth = inCave ? realm(kOverworld).source->surfaceHeight(floorToInt(at.x), floorToInt(at.z)) - at.y : 0.0f;
            questPick = missingQuestMob(p, biome, inCave, distance, depth, &questNeed);
        }
        if (nearby[clientId] >= cap && !questPick) continue;
        if (spawnWanderersNear(p, questPick, questNeed)) nearby[clientId] += 1;
    }
}

bool GameServer::spawnWanderersNear(const Player& p, const BiomeMob* forced, u32 forcedNeed)
{
    const auto& cfg = m_content.config.wandering;
    Realm& world = realm(kOverworld);
    const BlockRegistry& blocks = m_content.blockRegistry;
    const glm::vec3 at = p.sim.state.position;
    const bool inCave = at.y < world.source->surfaceHeight(floorToInt(at.x), floorToInt(at.z)) - static_cast<float>(cfg.caveDepth);

    auto passable = [&](i32 x, i32 y, i32 z)
    {
        const Voxel v = world.world->voxelAt(x, y, z);
        return v.isEmpty() || (!blocks.solid(v.material()) && !blocks.liquid(v.material()));
    };
    // Room to stand: solid ground under the cell, and two clear cells (no water) to stand in.
    auto standable = [&](i32 x, i32 y, i32 z)
    {
        const Voxel floor = world.world->voxelAt(x, y - 1, z);
        if (floor.isEmpty() || !blocks.solid(floor.material())) return false;
        return passable(x, y, z) && passable(x, y + 1, z);
    };
    // A spot for a creature at column (x, z): the feet cell's y, or nullopt.
    auto spotAt = [&](i32 x, i32 z, i32 nearY) -> std::optional<i32>
    {
        const float surface = world.source->surfaceHeight(x, z);
        if (!inCave)
        {
            const i32 y = floorToInt(surface + 1.0f);
            return standable(x, y, z) ? std::optional<i32>(y) : std::nullopt;
        }
        // Caves: the floor nearest the player's height, well under the surface.
        const i32 scan = static_cast<i32>(kCaveScan);
        for (i32 d = 0; d <= scan; ++d)
            for (i32 y : {nearY - d, nearY + d})
                if (static_cast<float>(y) < surface - kCaveRoof && standable(x, y, z)) return y;
        return std::nullopt;
    };

    for (int attempt = 0; attempt < kTries; ++attempt)
    {
        const float a = static_cast<float>(rollCount(0, 6283)) / 1000.0f;
        const float t = static_cast<float>(rollCount(0, 1000)) / 1000.0f;
        const float r = static_cast<float>(cfg.spawnMin + (cfg.spawnMax - cfg.spawnMin) * static_cast<double>(t));
        const float x = at.x + std::cos(a) * r, z = at.z + std::sin(a) * r;
        if (!world.world->columnReadyAt(x, z)) continue;
        if (nearTown(x, z, static_cast<float>(cfg.townMargin))) continue;
        // Nobody else gets one on top of them either.
        bool crowded = false;
        for (const auto& [_, other] : m_players)
            crowded |= other.realm == kOverworld && flatDistance(other.sim.state.position, {x, 0.0f, z}) < static_cast<float>(cfg.spawnMin) &&
                (!inCave || std::abs(other.sim.state.position.y - at.y) < 16.0f);
        if (crowded) continue;

        const i32 ix = floorToInt(x), iz = floorToInt(z);
        const auto y = spotAt(ix, iz, floorToInt(at.y));
        if (!y) continue;

        // The biome where they spawn decides what they are.
        const int bi = m_generator->biomeAt(ix, iz);
        const auto& biomes = m_generator->data().biomes;
        if (bi < 0 || static_cast<size_t>(bi) >= biomes.size()) return false;
        const BiomeDef& biome = biomes[static_cast<size_t>(bi)];
        // Stage 14: entries for remote or deep spots only where the spot is.
        const float distance = std::sqrt(x * x + z * z);
        const float depth = inCave ? world.source->surfaceHeight(ix, iz) - static_cast<float>(*y) : 0.0f;
        if (biome.mobDensity <= 0.0f && !forced) return false;
        // Stage 15: now and then a rare that's ready and belongs here, alone.
        if (!forced)
        {
            if (const CreatureDef* rare = readyRareAt(biome.name, distance, inCave, depth))
            {
                const float yaw = static_cast<float>(rollCount(0, 6283)) / 1000.0f;
                const net::NetId id = spawnCreatureAt(world, *rare, glm::vec3(ix, *y, iz) + glm::vec3(0.5f, 0.0f, 0.5f), yaw, -1);
                if (!id) return false;
                Creature& cr = m_reg.get<Creature>(entityOf(id));
                cr.wanderer = true;
                cr.group = m_nextGroup++;
                m_rares[rare->id].alive = id;
                BQ_LOG_INFO("server", "rare {} appears at {}, {}, {} ({}{})", rare->id, ix, *y, iz, biome.name, inCave ? ", cave" : "");
                return true;
            }
        }
        const BiomeMob* pick = forced;
        u32 need = forcedNeed;
        if (!pick) pick = missingQuestMob(p, biome, inCave, distance, depth, &need);
        if (!pick) pick = pickBiomeMob(inCave ? biome.caveMobs : biome.surfaceMobs, distance, depth, static_cast<double>(rollCount(0, 9999)) / 10000.0);
        if (!pick) return false;
        const CreatureDef* def = m_content.combat.creature(pick->creature);
        if (!def) return false;

        const int lo = std::max(1, pick->countMin);
        const int hi = std::max(lo, pick->countMax);
        int count = static_cast<int>(rollCount(static_cast<u32>(lo), static_cast<u32>(hi)));
        if (need > 0 && count > static_cast<int>(need)) count = std::max(lo, static_cast<int>(need));
        const int group = m_nextGroup++;
        net::NetId leader = 0;
        for (int i = 0; i < count; ++i)
        {
            glm::ivec3 cell{ix, *y, iz};
            if (i > 0)
            { // Followers stand around the leader where there is room, else on its spot.
                for (int k = 0; k < 6; ++k)
                {
                    const float fa = static_cast<float>(rollCount(0, 6283)) / 1000.0f;
                    const i32 fx = floorToInt(x + std::cos(fa) * 2.0f), fz = floorToInt(z + std::sin(fa) * 2.0f);
                    if (const auto fy = spotAt(fx, fz, *y); fy && std::abs(*fy - *y) <= 2)
                    {
                        cell = {fx, *fy, fz};
                        break;
                    }
                }
            }
            const float yaw = static_cast<float>(rollCount(0, 6283)) / 1000.0f;
            const net::NetId id = spawnCreatureAt(world, *def, glm::vec3(cell) + glm::vec3(0.5f, 0.0f, 0.5f), yaw, -1);
            if (!id) continue;
            Creature& cr = m_reg.get<Creature>(entityOf(id));
            cr.wanderer = true;
            cr.group = group;
            cr.leader = leader;
            if (!leader) leader = id;
        }
        BQ_LOG_DEBUG("server", "wandering mobs: {} x{} at {}, {}, {} ({}{})", def->id, count, ix, *y, iz, biome.name, inCave ? ", cave" : "");
        return leader != 0;
    }
    return false;
}

// ---- rare creatures (Stage 15 milestone 5; docs/COMBAT.md#rare-creatures) ----------------------

const CreatureDef* GameServer::readyRareAt(const std::string& biome, float distance, bool cave, float depth)
{
    std::vector<const CreatureDef*> ready;
    for (const auto& def : m_content.combat.creatures())
    {
        if (!def.rare) continue;
        const RareDef& r = *def.rare;
        RareState& st = m_rares[def.id];
        if (st.readyAt < 0.0) // first look since the server started: a while yet
            st.readyAt = m_now + r.respawnMin * m_cfg.rareTimerScale * static_cast<double>(rollCount(250, 1000)) / 1000.0;
        if (st.alive)
        {
            const Combatant* c = combatantOf(st.alive);
            if (c && c->alive()) continue;
            if (!c) st.alive = 0; // gone some other way
            else continue;        // dead: its kill set the timer
        }
        if (m_now < st.readyAt) continue;
        if (r.cave != cave || (cave && depth < r.minDepth)) continue;
        if (distance < r.minDistance || (r.maxDistance > 0.0f && distance > r.maxDistance)) continue;
        if (std::find(r.biomes.begin(), r.biomes.end(), biome) == r.biomes.end()) continue;
        ready.push_back(&def);
    }
    if (ready.empty() || static_cast<double>(rollCount(0, 9999)) / 10000.0 >= m_cfg.rareChance) return nullptr;
    return ready[rollCount(0, static_cast<u32>(ready.size() - 1))];
}

void GameServer::onRareKilled(const CreatureDef& def, Creature& cr, net::NetId credit)
{
    const RareDef& r = *def.rare;
    RareState& st = m_rares[def.id];
    st.alive = 0;
    const double span = (r.respawnMax - r.respawnMin) * static_cast<double>(rollCount(0, 1000)) / 1000.0;
    st.readyAt = m_now + (r.respawnMin + span) * m_cfg.rareTimerScale;
    BQ_LOG_INFO("server", "rare {} killed; back in {:.0f} s at the earliest", def.id, st.readyAt - m_now);
    // Its unique gear, now and then, with the rest of its loot.
    const double chance = m_cfg.rareUniqueChance >= 0.0 ? m_cfg.rareUniqueChance : r.uniqueChance;
    if (r.uniqueAffix.empty() || static_cast<double>(rollCount(0, 9999)) / 10000.0 >= chance) return;
    GearRoll roll;
    roll.slot = equipSlotFromString(r.uniqueSlot).value_or(EquipSlot::Ring);
    roll.level = def.level;
    for (const auto& f : r.uniqueFocus)
        if (auto gf = gearFocusFromString(f)) roll.focus.push_back(*gf);
    roll.affix = r.uniqueAffix;
    roll.seed = (static_cast<u64>(rollCount(0, 0xFFFFFFFEu)) << 32) | rollCount(0, 0xFFFFFFFEu);
    std::string why;
    auto made = rollGear(m_content.items, roll, &why);
    if (!made)
    {
        BQ_LOG_WARN("server", "rare {}: no unique ({})", def.id, why);
        return;
    }
    made->uid = m_nextGearUid++;
    if (cr.loot.items.size() >= net::kMaxLootItems) cr.loot.items.pop_back();
    cr.loot.items.push_back({cr.loot.nextId++, *made});
    if (!cr.lootOwner) cr.lootOwner = credit;
    cr.lootedAt = -1.0;
    BQ_LOG_INFO("server", "rare {} dropped {}", def.id, gearName(*made, m_content.items));
}

GameServer::RareInfo GameServer::rareInfo(const std::string& creature) const
{
    const auto it = m_rares.find(creature);
    if (it == m_rares.end()) return {};
    return {it->second.alive, it->second.readyAt < 0.0 ? -1.0 : it->second.readyAt - m_now};
}

std::vector<GameServer::WandererInfo> GameServer::wanderers() const
{
    std::vector<WandererInfo> out;
    for (const auto [e, c, cr] : m_reg.view<const Combatant, const Creature>().each())
        if (cr.wanderer && c.alive()) out.push_back({c.id, cr.def->id, c.position, cr.group, cr.leader});
    return out;
}

void GameServer::pickWanderTarget(const Combatant& c, Creature& cr, double now)
{
    const auto& cfg = m_content.config.wandering;
    // Followers keep near the first of their group while it lives.
    if (cr.leader)
    {
        const Combatant* lead = combatantOf(cr.leader);
        if (lead && lead->alive() && lead->realm == c.realm)
        {
            const float a = static_cast<float>(rollCount(0, 6283)) / 1000.0f;
            const float r = kFollow * static_cast<float>(rollCount(30, 100)) / 100.0f;
            cr.patrolTarget = lead->position + glm::vec3(std::cos(a) * r, 0.0f, std::sin(a) * r);
            cr.home = lead->position;
            cr.nextPatrol = now + 1.5 + static_cast<double>(rollCount(0, 2000)) / 1000.0;
            return;
        }
        cr.leader = 0; // the leader is gone: wander alone
    }
    // A leg in a random direction, then a pause. Home moves along, so a wanderer has no fixed
    // place: it drifts, across biome borders too (the leash still pulls it back to where a fight began).
    float a = static_cast<float>(rollCount(0, 6283)) / 1000.0f;
    const float r = static_cast<float>(cfg.roam) * static_cast<float>(rollCount(40, 100)) / 100.0f;
    glm::vec3 target = c.position + glm::vec3(std::cos(a) * r, 0.0f, std::sin(a) * r);
    if (nearTown(target.x, target.z, 8.0f))
    { // Never into a town: turn round.
        a += 3.14159265f;
        target = c.position + glm::vec3(std::cos(a) * r, 0.0f, std::sin(a) * r);
    }
    cr.patrolTarget = target;
    cr.home = c.position;
    cr.nextPatrol = now + 6.0 + static_cast<double>(rollCount(0, 8000)) / 1000.0;
}

} // namespace bq::sim
