// GameServer: exploration for the world map (Stage 10; docs/WORLD_MAP_AND_TRAVEL.md#exploration).
// Every half second an overworld player reveals the fog-of-war cells within 96 m and visits any
// town whose centre is within 64 m. The client gets everything once at join (MapState with
// `full`) and then what's new.
#include "bq/sim/GameServer.h"

#include "bq/net/MapMessages.h"
#include "bq/worldgen/TownPlanner.h"

#include <glm/geometric.hpp>

namespace bq::sim
{

namespace
{

constexpr double kRevealEvery = 0.5;   // seconds between reveals per player
constexpr float kTownVisitRange = 64.0f; // metres from a town's centre that count as visiting it

template <class P>
void fillBind(net::MapState& m, const P& p)
{
    m.hasBind = p.bind.set;
    if (!p.bind.set) return;
    m.bindX = p.bind.pos.x;
    m.bindZ = p.bind.pos.z;
    m.bindName = p.bind.name;
}

} // namespace

void GameServer::sendFullMap(Player& p)
{
    const auto& ex = p.map.explored;
    std::vector<MapCell> cells(ex.cells().begin(), ex.cells().end());
    size_t at = 0;
    bool first = true;
    do
    {
        net::MapState m;
        m.full = first;
        const size_t n = std::min(cells.size() - at, net::kMaxMapCellsPerMessage);
        m.cells.assign(cells.begin() + static_cast<std::ptrdiff_t>(at), cells.begin() + static_cast<std::ptrdiff_t>(at + n));
        at += n;
        if (first) m.towns = ex.towns();
        fillBind(m, p);
        m_host.send(p.clientId, net::Channel::Control, net::encode(m), true);
        first = false;
    } while (at < cells.size());
    p.map.sent = true;
    p.map.bindDirty = false;
    p.map.newCells.clear();
    p.map.newTowns.clear();
}

void GameServer::tickExploration(double now)
{
    for (auto& [_, p] : m_players)
    {
        auto& mp = p.map;
        if (p.realm == kOverworld && now >= mp.revealAt)
        {
            mp.revealAt = now + kRevealEvery;
            const glm::vec3 pos = p.sim.state.position;
            for (const MapCell& c : mp.explored.reveal(pos.x, pos.z)) mp.newCells.push_back(c);
            if (m_generator && m_generator->placer().towns().enabled())
            {
                const i32 x = floorToInt(pos.x), z = floorToInt(pos.z);
                const i32 r = static_cast<i32>(kTownVisitRange);
                for (const auto& plan : m_generator->placer().towns().plansTouching(x - r, z - r, x + r, z + r))
                {
                    if (!plan || !plan->ok()) continue;
                    const glm::vec2 d{pos.x - static_cast<float>(plan->site.centerX), pos.z - static_cast<float>(plan->site.centerZ)};
                    if (glm::length(d) > kTownVisitRange) continue;
                    const TownKey key{plan->site.regionX, plan->site.regionZ};
                    if (!mp.explored.visit(key)) continue;
                    mp.newTowns.push_back(key);
                    message(p, "Discovered " + plan->site.name);
                }
            }
            if (!mp.newCells.empty() || !mp.newTowns.empty()) p.saveDirty = true;
        }
        if (!mp.sent)
        {
            sendFullMap(p);
            continue;
        }
        if (mp.newCells.empty() && mp.newTowns.empty() && !mp.bindDirty) continue;
        net::MapState m;
        m.cells = std::move(mp.newCells);
        m.towns = std::move(mp.newTowns);
        fillBind(m, p);
        m_host.send(p.clientId, net::Channel::Control, net::encode(m), true);
        mp.newCells.clear();
        mp.newTowns.clear();
        mp.bindDirty = false;
    }
}

} // namespace bq::sim
