// GameServer: the day and night clock, and the townsfolk who walk the towns (docs/TOWNS.md).
// Pedestrians wander from one road point to another; farm workers spend the working hours in their
// fields and the night by the inn. They walk the town's TownLife graph, one point at a time, and
// steer between points like any creature (nav grid, A* when the way isn't straight).
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"
#include "bq/worldgen/TownPlanner.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace bq::sim
{

namespace
{

constexpr double kTimeSyncInterval = 60.0; // resend the clock now and then (clients run it between)
constexpr float kArrive = 1.1f;            // close enough to a point
constexpr double kGiveUp = 10.0;           // seconds without getting closer before trying elsewhere
constexpr float kActivateRange = 128.0f;   // a town wakes up when a player is this close to its bounds
constexpr float kUnseen = 48.0f;           // nobody this close: a stuck walker may be put where it was going

float flatDistance(const glm::vec3& a, const glm::vec3& b)
{
    const float dx = a.x - b.x, dz = a.z - b.z;
    return std::sqrt(dx * dx + dz * dz);
}

u64 townKey(i32 x, i32 z) { return (static_cast<u64>(static_cast<u32>(x)) << 32) | static_cast<u32>(z); }

} // namespace

// ---- clock ------------------------------------------------------------------------------------

double GameServer::hourOfDay() const
{
    if (m_clockAt < 0.0) return m_clockHour; // not started yet
    return m_content.config.day.advance(m_clockHour, m_now - m_clockAt);
}

void GameServer::setHourOfDay(double hour)
{
    m_clockHour = DayClock::wrap(hour);
    m_clockAt = m_now;
    for (const auto& [clientId, _] : m_players) sendWorldTime(clientId);
    const int minutes = static_cast<int>(m_clockHour * 60.0);
    BQ_LOG_INFO("server", "time of day set to {:02}:{:02}", minutes / 60, minutes % 60);
}

void GameServer::sendWorldTime(u32 clientId)
{
    net::WorldTime t;
    t.hour = std::clamp(static_cast<f32>(hourOfDay()), 0.0f, 23.999f);
    t.dayMinutes = static_cast<f32>(m_content.config.day.minutes);
    m_host.send(clientId, net::Channel::Control, net::encode(t), true);
}

// ---- townsfolk --------------------------------------------------------------------------------

const TownLife* GameServer::townLife(i32 townRegionX, i32 townRegionZ) const
{
    auto it = m_townLife.find(townKey(townRegionX, townRegionZ));
    return it == m_townLife.end() ? nullptr : it->second.get();
}

void GameServer::activateTowns(const glm::vec3& near)
{
    if (!m_cfg.townFolk) return;
    const TownPlanner& planner = m_generator->placer().towns();
    if (!planner.enabled()) return;
    const i32 x = floorToInt(near.x), z = floorToInt(near.z), r = static_cast<i32>(kActivateRange);
    for (const auto& plan : planner.plansTouching(x - r, z - r, x + r, z + r))
    {
        if (!plan || !plan->site.def) continue;
        const u64 key = townKey(plan->site.regionX, plan->site.regionZ);
        if (m_townLife.contains(key)) continue;
        auto life = std::make_unique<TownLife>(buildTownLife(*plan, [this](i32 cx, i32 cz)
        { return m_generator->surfaceHeight(cx, cz); }));
        const TownDef& def = *plan->site.def;
        const TownFolk& folk = def.folk;
        Realm& world = realm(kOverworld);
        int pedestrians = 0, workers = 0;
        auto randIn = [&](i32 lo, i32 hi)
        { return lo + static_cast<i32>(rollCount(0, static_cast<u32>(std::max(0, hi - lo)))); };
        auto spawnOne = [&](const std::string& creature, const glm::vec3& at, int farm) -> FolkWalker*
        {
            const CreatureDef* cd = m_content.combat.creature(creature);
            if (!cd || !cd->npc) return nullptr;
            const float yaw = static_cast<float>(rollCount(0, 6283)) / 1000.0f;
            const net::NetId id = spawnCreatureAt(world, *cd, at + glm::vec3(0.0f, 0.2f, 0.0f), yaw, -1);
            if (!id) return nullptr;
            if (Combatant* c = combatantOf(id)) c->npc = true;
            const entt::entity e = entityOf(id);
            m_reg.get<Creature>(e).folk = true;
            FolkWalker& w = m_reg.emplace<FolkWalker>(e);
            w.town = key;
            w.farm = farm;
            w.workStart = folk.workStart;
            w.workEnd = folk.workEnd;
            w.waitUntil = m_now + static_cast<double>(rollCount(0, 4000)) / 1000.0;
            w.lastProgress = m_now;
            return &w;
        };
        if (!life->empty() && folk.any())
        {
            const auto n = static_cast<u32>(life->nodes.size());
            for (i32 i = 0; i < folk.pedestrians && !folk.pedestrianCreatures.empty(); ++i)
            {
                const auto& node = life->nodes[rollCount(0, n - 1)];
                if (spawnOne(folk.pedestrianCreatures[static_cast<size_t>(i) % folk.pedestrianCreatures.size()], node.pos, -1)) ++pedestrians;
            }
            const bool day = withinHours(hourOfDay(), folk.workStart, folk.workEnd);
            for (size_t f = 0; f < life->farms.size() && !folk.farmWorkerCreatures.empty(); ++f)
                for (i32 k = 0; k < folk.farmWorkers; ++k)
                {
                    const auto& farm = life->farms[f];
                    glm::vec3 at;
                    if (day) at = {static_cast<float>(randIn(farm.minX, farm.maxX)) + 0.5f, farm.y, static_cast<float>(randIn(farm.minZ, farm.maxZ)) + 0.5f};
                    else
                        at = life->nodes[life->nightSpot].pos + glm::vec3(static_cast<float>(rollCount(0, 30)) / 10.0f - 1.5f, 0.0f, static_cast<float>(rollCount(0, 30)) / 10.0f - 1.5f);
                    const size_t pick = (f * static_cast<size_t>(folk.farmWorkers) + static_cast<size_t>(k)) % folk.farmWorkerCreatures.size();
                    if (FolkWalker* w = spawnOne(folk.farmWorkerCreatures[pick], at, static_cast<int>(f)))
                    {
                        ++workers;
                        w->working = day;
                    }
                }
        }
        const glm::vec3 night = life->empty() ? glm::vec3(0.0f) : life->nodes[life->nightSpot].pos;
        BQ_LOG_INFO("server", "{} ({}) wakes up: {} pedestrians, {} farm workers, {} road points, {} farms; nights by {:.0f}, {:.0f}", life->name, def.id,
            pedestrians, workers, life->nodes.size(), life->farms.size(), night.x, night.z);
        m_townLife.emplace(key, std::move(life));
    }
}

bool GameServer::tickFolk(Combatant& c, Creature& cr, CharacterInput& in, double now)
{
    FolkWalker* w = m_reg.try_get<FolkWalker>(entityOf(c.id));
    if (!w) return false;
    auto it = m_townLife.find(w->town);
    if (it == m_townLife.end() || it->second->empty()) return false;
    const TownLife& life = *it->second;
    Realm& realm = realmOf(c);
    const glm::vec3 pos = cr.body.position;
    const auto nodeCount = static_cast<u32>(life.nodes.size());

    // A point's height on the ground that is there now (nav floors), nearest the hint.
    auto onFloor = [&](glm::vec3 p)
    {
        const auto floors = realm.nav->floors(floorToInt(p.x), floorToInt(p.z));
        float best = p.y, bd = 1e9f;
        for (float f : floors)
            if (std::abs(f - p.y) < bd)
            {
                bd = std::abs(f - p.y);
                best = f;
            }
        p.y = best;
        return p;
    };
    auto routeTo = [&](u32 to)
    {
        w->route.clear();
        if (const auto from = life.nearest(pos)) w->route = life.route(*from, to);
        if (w->route.empty()) w->route.push_back(to); // not joined: straight for it
        w->walking = false;
    };

    // Farm workers change shifts at the start and end of the working day, not all at once.
    const bool farmWorker = w->farm >= 0 && w->farm < static_cast<int>(life.farms.size());
    if (farmWorker)
    {
        const bool day = withinHours(hourOfDay(), w->workStart, w->workEnd);
        if (day != w->working)
        {
            w->working = day;
            routeTo(day ? life.farms[static_cast<size_t>(w->farm)].node : life.nightSpot);
            w->waitUntil = now + static_cast<double>(rollCount(0, 10000)) / 1000.0;
        }
    }
    if (now < w->waitUntil) return false;

    if (!w->walking)
    {
        glm::vec3 goal;
        if (!w->route.empty())
        {
            goal = life.nodes[w->route.front()].pos;
            w->route.erase(w->route.begin());
        }
        else if (farmWorker && w->working)
        {
            // A spot in the field, then work there a while.
            const auto& f = life.farms[static_cast<size_t>(w->farm)];
            const i32 x1 = std::min(f.minX + 1, f.maxX), x2 = std::max(f.maxX - 1, x1), z1 = std::min(f.minZ + 1, f.maxZ), z2 = std::max(f.maxZ - 1, z1);
            goal = {static_cast<float>(x1 + static_cast<i32>(rollCount(0, static_cast<u32>(x2 - x1)))) + 0.5f, f.y,
                static_cast<float>(z1 + static_cast<i32>(rollCount(0, static_cast<u32>(z2 - z1)))) + 0.5f};
        }
        else if (farmWorker)
        {
            // In town for the night: stand about near the inn.
            goal = life.nodes[life.nightSpot].pos + glm::vec3(static_cast<float>(rollCount(0, 60)) / 10.0f - 3.0f, 0.0f, static_cast<float>(rollCount(0, 60)) / 10.0f - 3.0f);
        }
        else
        {
            // Pedestrians: somewhere 15 to 70 m away along the roads.
            const auto from = life.nearest(pos);
            if (!from)
            {
                w->waitUntil = now + 3.0;
                return false;
            }
            for (int tries = 0; tries < 8 && w->route.empty(); ++tries)
            {
                const u32 cand = rollCount(0, nodeCount - 1);
                const float d = flatDistance(life.nodes[cand].pos, pos);
                if (d >= 15.0f && d <= 70.0f) w->route = life.route(*from, cand);
            }
            if (w->route.empty())
            {
                w->waitUntil = now + 2.0;
                return false;
            }
            goal = life.nodes[w->route.front()].pos;
            w->route.erase(w->route.begin());
        }
        w->goal = onFloor(goal);
        w->walking = true;
        w->bestDistance = 1e9f;
        w->lastProgress = now;
    }

    const float d = flatDistance(pos, w->goal);
    if (d < w->bestDistance - 0.3f)
    {
        w->bestDistance = d;
        w->lastProgress = now;
    }
    if (d <= kArrive)
    {
        w->walking = false;
        w->failures = 0;
        if (w->route.empty())
        { // there: stand a while
            const u32 lo = farmWorker ? (w->working ? 3000u : 8000u) : 2000u, hi = farmWorker ? (w->working ? 9000u : 20000u) : 10000u;
            w->waitUntil = now + static_cast<double>(rollCount(lo, hi)) / 1000.0;
        }
        return false;
    }
    if (now - w->lastProgress > kGiveUp)
    {
        // Stuck: try elsewhere. A walker that keeps failing is put where it was going, if nobody sees.
        w->walking = false;
        ++w->failures;
        const glm::vec3 was = w->goal;
        if (!farmWorker) w->route.clear();
        w->waitUntil = now + 1.0;
        if (w->failures >= 3)
        {
            bool seen = false;
            for (const auto& [_, p] : m_players)
                seen = seen || (p.realm == c.realm && glm::length(p.sim.state.position - pos) < kUnseen);
            if (!seen)
            {
                cr.body = {};
                cr.body.position = was + glm::vec3(0.0f, 0.2f, 0.0f);
                cr.settled = false;
                cr.path.clear();
                w->failures = 0;
            }
        }
        return false;
    }
    return steerCreature(c, cr, w->goal, kArrive * 0.8f, in, now);
}

std::vector<GameServer::FolkInfo> GameServer::townFolk() const
{
    std::vector<FolkInfo> out;
    for (const auto [e, c, cr, w] : m_reg.view<const Combatant, const Creature, const FolkWalker>().each())
    {
        FolkInfo f;
        f.id = c.id;
        if (auto it = m_townLife.find(w.town); it != m_townLife.end()) f.town = it->second->name;
        f.farmWorker = w.farm >= 0;
        f.working = w.working;
        f.position = cr.body.position;
        f.heading = w.walking ? w.goal : cr.body.position;
        out.push_back(std::move(f));
    }
    return out;
}

} // namespace bq::sim
