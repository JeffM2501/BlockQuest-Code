// GameServer, Stage 5 dungeons: portals and portal groups, instanced realms built from room-stamp
// layouts, moving players between realms, the boss encounter (seal, phases, reset on wipe),
// rewards, and the dungeon / boss Lua API. See docs/DUNGEONS.md and ADR-0019 / ADR-0021.
#include "bq/sim/GameServer.h"

#include "bq/core/Log.h"
#include "bq/net/DungeonMessages.h"
#include "bq/script/ScriptHost.h"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <sol/sol.hpp>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <format>

namespace bq::sim
{

namespace
{

constexpr float kPartyPortalPull = 25.0f; // a party leader's group takes members this close to the waiting zone
constexpr float kZoneStayMargin = 0.15f;  // small horizontal hysteresis so standing on a zone edge doesn't flicker

float flatDistance(const glm::vec3& a, const glm::vec3& b)
{
    const float dx = a.x - b.x, dz = a.z - b.z;
    return std::sqrt(dx * dx + dz * dz);
}

// Heroic lockouts are by UTC day (docs/DUNGEONS.md#heroic).
i64 heroicToday() { return static_cast<i64>(std::time(nullptr)) / 86400; }

} // namespace

// ---- helpers ----------------------------------------------------------------------------------

const DungeonLayout* GameServer::layoutOf(u32 realmId) const
{
    auto it = m_realms.find(realmId);
    return it != m_realms.end() && it->second->dungeonGen ? &it->second->dungeonGen->layout() : nullptr;
}

void GameServer::debugTeleport(net::NetId player, const glm::vec3& pos)
{
    Player* p = playerByEntity(player);
    if (!p) return;
    p->sim.state = {};
    p->sim.state.position = pos;
    p->settled = false;
    p->sim.resetInputs(p->sim.lastAppliedSeq());
    if (Combatant* c = combatantOf(player))
    {
        c->position = pos;
        c->history.clear();
    }
    m_host.send(p->clientId, net::Channel::Control, net::encode(net::ServerCorrection{pos, p->sim.lastAppliedSeq()}));
}

void GameServer::debugKill(net::NetId victim, net::NetId killer)
{
    if (Combatant* c = combatantOf(victim); c && c->alive()) killCombatant(victim, killer);
}

std::vector<net::NetId> GameServer::playersInRealm(u32 realmId) const
{
    std::vector<net::NetId> out;
    for (const auto& [_, p] : m_players)
        if (p.realm == realmId) out.push_back(p.id);
    std::sort(out.begin(), out.end());
    return out;
}

void GameServer::sendToRealm(u32 realmId, const net::Packet& pk)
{
    for (auto& [_, p] : m_players)
        if (p.realm == realmId) m_host.send(p.clientId, net::Channel::Control, pk, true);
}

void GameServer::dungeonHook(const Realm& r, const char* hook, const std::map<std::string, double>& args)
{
    if (!m_scripts || !r.dungeon || r.dungeon->script.empty() || !m_scripts->hasHook(r.dungeon->script, hook)) return;
    script::ScriptTable ctx{{"dungeon", r.dungeon->id}, {"instance", static_cast<double>(r.id)}};
    for (const auto& [k, v] : args) ctx[k] = v;
    std::map<std::string, double> out;
    m_scripts->callHook(r.dungeon->script, hook, ctx, out);
}

// ---- realms -----------------------------------------------------------------------------------

u32 GameServer::createInstance(const DungeonDef& def, bool heroic, const std::vector<std::string>& themeTags,
    std::optional<size_t> sourcePortal)
{
    size_t instances = 0;
    for (const auto& [_, r] : m_realms) instances += r->overworld() ? 0 : 1;
    if (instances >= static_cast<size_t>(std::max(0, m_cfg.maxInstances))) return 0;
    const u64 seed = (static_cast<u64>(rollCount(0, 0x7FFFFFFF)) << 31) ^ rollCount(0, 0x7FFFFFFF);
    std::string err;
    auto layout = assembleDungeon(def, m_content.stamps, seed, &err, themeTags);
    if (!layout)
    {
        BQ_LOG_WARN("server", "{}", err);
        return 0;
    }
    const u32 id = m_nextRealm++;
    auto gen = std::make_unique<DungeonGenerator>(def, std::move(*layout), m_content.blockRegistry);
    const DungeonGenerator* g = gen.get();
    Realm& r = addRealm(id, *g, std::move(gen), def.id);
    r.dungeon = &def;
    r.dungeonGen = g;
    r.createdAt = m_now;
    r.spawn = g->layout().spawn;
    r.heroic = heroic;
    r.sourcePortal = sourcePortal;
    populateInstance(r);
    {
        const std::map<std::string, double> genArgs{
            {"seed", static_cast<double>(seed)},
            {"heroic", heroic ? 1.0 : 0.0},
            {"rooms", static_cast<double>(g->layout().rooms.size())},
            {"spawners", static_cast<double>(r.spawners.size())},
        };
        if (m_scripts && !def.onGenerateScript.empty() && m_scripts->hasHook(def.onGenerateScript, "onGenerate"))
        {
            script::ScriptTable ctx{{"dungeon", def.id}, {"instance", static_cast<double>(id)}};
            for (const auto& [k, v] : genArgs) ctx[k] = v;
            std::map<std::string, double> out;
            m_scripts->callHook(def.onGenerateScript, "onGenerate", ctx, out);
        }
        dungeonHook(r, "onGenerate", genArgs);
    }
    BQ_LOG_INFO("server", "dungeon {}{} instance {} (seed {}, {} rooms, {} spawners)", def.id, heroic ? " (Heroic)" : "", id, seed, g->layout().rooms.size(), r.spawners.size());
    return id;
}

void GameServer::populateInstance(Realm& r)
{
    const DungeonLayout& L = r.dungeonGen->layout();
    for (const auto& room : L.rooms) r.roomGroups[room.tag] = m_nextGroup++;
    for (const auto& m : L.markers)
    {
        if (m.marker.type != StampMarkerType::MobSpawn) continue;
        const SpawnTableDef* table = m_content.combat.spawnTable(m.marker.tag);
        if (!table)
        {
            BQ_LOG_WARN("server", "dungeon {}: unknown spawn table '{}'", r.dungeonId, m.marker.tag);
            continue;
        }
        const DungeonRoom& room = L.rooms[static_cast<size_t>(m.room)];
        const size_t before = r.spawners.size();
        addMarkerSpawners(r, *table, glm::vec3(m.marker.pos) + glm::vec3(0.5f, 0.0f, 0.5f), r.roomGroups[room.tag], room.tag);
        for (size_t i = before; i < r.spawners.size(); ++i) r.spawners[i].respawnSeconds = 0.0; // dungeons don't respawn
    }
    for (const auto& dz : L.zones)
    {
        if (dz.zone.type == StampZoneType::Trigger)
        {
            std::string stampId;
            if (dz.room >= 0 && static_cast<size_t>(dz.room) < L.rooms.size() && L.rooms[static_cast<size_t>(dz.room)].placed.stamp)
                stampId = L.rooms[static_cast<size_t>(dz.room)].placed.stamp->meta.id;
            r.triggerZones.push_back({dz.zone, std::move(stampId), {}});
        }
        else if (dz.zone.type == StampZoneType::NoAggro)
        {
            std::string stampId;
            if (dz.room >= 0 && static_cast<size_t>(dz.room) < L.rooms.size() && L.rooms[static_cast<size_t>(dz.room)].placed.stamp)
                stampId = L.rooms[static_cast<size_t>(dz.room)].placed.stamp->meta.id;
            r.noAggroZones.push_back({dz.zone, std::move(stampId), dz.zone.enabled});
        }
    }
}

void GameServer::destroyRealm(u32 id)
{
    if (id == kOverworld) return;
    auto it = m_realms.find(id);
    if (it == m_realms.end()) return;
    std::vector<net::NetId> gone;
    for (auto [e, c] : m_reg.view<Combatant>().each())
        if (c.realm == id && !c.isPlayer) gone.push_back(c.id);
    for (net::NetId cid : gone)
    {
        removeCombatant(cid);
        m_removedEntities.push_back(cid);
        for (auto& [_, p] : m_players) p.view->forget(cid);
    }
    m_streamBytesRetired += it->second->streamer->stats().bytes;
    BQ_LOG_INFO("server", "dungeon instance {} closed", id);
    m_realms.erase(it);
}

void GameServer::movePlayerToRealm(Player& p, u32 realmId, const glm::vec3& pos)
{
    if (!m_realms.contains(realmId)) return;
    Realm& from = realmOf(p);
    Realm& to = realm(realmId);
    if (p.cast.ability)
    {
        Caster cs = casterFor(p);
        interruptCast(cs, "");
    }
    cancelGather(p, {});
    if (p.trade.partner) closeTrade(p, p.name + " left the area");
    if (p.vendorOpen)
    {
        p.vendorOpen = 0;
        sendVendorStock(p, 0);
    }
    closeBank(p);
    closeCaravan(p);
    const u8 radius = from.streamer->radiusFor(p.clientId);
    from.streamer->removeClient(p.clientId);
    // Tell the client first, on both reliable channels it orders world traffic on: everything
    // after this on either channel belongs to the new realm (docs/NETCODE.md).
    net::RealmChange rc;
    rc.realm = realmId;
    rc.tick = m_tick;
    rc.kind = to.overworld() ? net::RealmKind::Overworld : net::RealmKind::Dungeon;
    rc.dungeonId = to.dungeonId;
    rc.seed = to.overworld() ? m_generator->seed() : to.seed;
    rc.spawn = pos;
    rc.name = to.dungeon ? to.dungeon->name + (to.heroic ? " (Heroic)" : "") : std::string();
    rc.themeTags = to.dungeonGen ? to.dungeonGen->layout().themeTags : std::vector<std::string>{};
    const net::Packet pk = net::encode(rc);
    m_host.send(p.clientId, net::Channel::Control, pk, true);
    m_host.send(p.clientId, net::Channel::Stream, pk, true);

    p.realm = realmId;
    p.exitAt = -1.0;
    p.exitNextUpdate = 0.0;
    auto& s = p.sim.state;
    s = {};
    s.position = pos;
    p.settled = false;
    p.sim.resetInputs(p.sim.lastAppliedSeq());
    if (Combatant* c = combatantOf(p.id))
    {
        c->realm = realmId;
        c->position = pos;
        c->history.clear();
        c->castAbility = 0;
    }
    p.view = std::make_unique<ClientView>(p.clientId, p.id); // knows nothing of the new realm yet
    for (auto& [_, other] : m_players)
        if (other.id != p.id) other.view->forget(p.id);
    to.streamer->addClient(p.clientId, radius, m_now);
    to.emptySince = -1.0;
    m_host.send(p.clientId, net::Channel::Control, net::encode(net::ServerCorrection{pos, p.sim.lastAppliedSeq()}));
    // Leaving any portal group.
    for (auto& g : m_portalGroups) std::erase(g.members, p.clientId);
    if (to.dungeon)
    {
        m_events.emit(GameEvent::OnDungeonEntered, {{"player", static_cast<double>(p.id)}, {"dungeon", to.dungeonId}, {"instance", static_cast<double>(to.id)}});
        message(p, "You enter " + to.dungeon->name + ". (Step into an exit area or use the Leave button to return.)");
        to.encounterSent = ~0u; // they need the encounter state too
    }
}

void GameServer::leaveInstance(Player& p)
{
    if (realmOf(p).overworld()) return;
    glm::vec3 back = p.returnPos;
    if (back == glm::vec3(0.0f)) back = realmSpawn(realm(kOverworld));
    movePlayerToRealm(p, kOverworld, back);
}

// ---- portals ----------------------------------------------------------------------------------

void GameServer::placeDevPortal()
{
    // Stage 15: a list ("crypt,stronghold") or "all" puts a waiting room per dungeon, 8 m apart
    // going west from (-8, 8).
    std::vector<const DungeonDef*> defs;
    if (m_cfg.dungeonPortal == "all")
        for (const auto& d : m_content.dungeons.dungeons()) defs.push_back(&d);
    else
    {
        std::string_view rest = m_cfg.dungeonPortal;
        while (!rest.empty())
        {
            const size_t comma = rest.find(',');
            const std::string id(rest.substr(0, comma));
            rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
            if (const DungeonDef* d = m_content.dungeons.find(id)) defs.push_back(d);
            else BQ_LOG_WARN("server", "--dungeon-portal: unknown dungeon '{}'", id);
        }
    }
    Realm& w = realm(kOverworld);
    bool ready = true;
    for (size_t i = 0; i < defs.size(); ++i)
    {
        const i32 x = devPortalX(i), z = 8;
        if (!w.world->loaded({floorDiv(x, kChunkSize), floorDiv(z, kChunkSize)}))
        {
            w.world->require({floorDiv(x, kChunkSize), floorDiv(z, kChunkSize)}, m_now);
            ready = false;
        }
    }
    if (!ready) return;
    m_devPortalPlaced = true;
    for (size_t i = 0; i < defs.size(); ++i) placeDevWaitingRoom(*defs[i], devPortalX(i), 8);
}

void GameServer::placeDevWaitingRoom(const DungeonDef& dungeon, i32 x, i32 z)
{
    const DungeonDef* def = &dungeon;
    Realm& w = realm(kOverworld);
    const i32 ground = static_cast<i32>(std::floor(m_generator->surfaceHeight(x, z))) + 1;
    const auto brick = m_content.blockRegistry.find("stone_bricks");
    const auto mossy = m_content.blockRegistry.find("mossy_cobblestone").value_or(brick.value_or(1));
    const auto torch = m_content.blockRegistry.find("torch");
    if (!brick) return;
    // An open-front stone waiting room centred at (x, ground, z), facing south toward spawn.
    for (i32 dz = -3; dz <= 3; ++dz)
        for (i32 dx = -3; dx <= 3; ++dx)
        {
            const i32 wx = x + dx, wz = z + dz;
            if (dz <= 2) editVoxel(w, {wx, ground - 1, wz}, Voxel::make(*brick));
            const bool backWall = dz == -3;
            const bool sideWall = (dx == -3 || dx == 3) && dz <= 1;
            const bool frontPillar = (dx == -3 || dx == 3) && dz == 2;
            for (i32 dy = 0; dy <= 2; ++dy)
            {
                Voxel v = Voxel::air();
                if (frontPillar || (backWall && (dx == -3 || dx == 3))) v = Voxel::make(mossy);
                else if (backWall || sideWall) v = Voxel::make(*brick);
                editVoxel(w, {wx, ground + dy, wz}, v);
            }
            if (dz <= 2)
                editVoxel(w, {wx, ground + 3, wz},
                    (backWall || sideWall || frontPillar) ? Voxel::make(*brick) : Voxel::make(*brick, VoxelShape::Partial, HeightLevel::Half));
            else editVoxel(w, {wx, ground + 3, wz}, Voxel::air());
        }
    if (torch)
    {
        editVoxel(w, {x - 2, ground, z - 2}, Voxel::make(*torch));
        editVoxel(w, {x + 2, ground, z - 2}, Voxel::make(*torch));
    }
    const WorldZone zone{StampZoneType::DungeonEntry, {x - 2, ground, z - 2}, {x + 2, ground + 2, z + 1}, def->id};
    const glm::vec3 returnPos{static_cast<float>(x) + 0.5f, static_cast<float>(ground), static_cast<float>(z + 3)};
    m_portals.push_back({zone, def->id, returnPos, {}, false, false});
    BQ_LOG_INFO("server", "dev waiting room to {} at [{},{},{}]..[{},{},{}]", def->id, zone.min.x, zone.min.y, zone.min.z, zone.max.x, zone.max.y, zone.max.z);
}

void GameServer::tickPortals(double now)
{
    auto playerAt = [&](u32 clientId) -> Player*
    {
        auto it = m_players.find(clientId);
        return it == m_players.end() ? nullptr : &it->second;
    };
    auto send = [&](Player& p, const PortalGroup* g)
    {
        net::PortalGroup m;
        if (g)
        {
            const DungeonDef* def = m_content.dungeons.find(m_portals[g->portal].dungeonId);
            m.dungeonId = m_portals[g->portal].dungeonId;
            m.name = def ? def->name : m.dungeonId;
            m.countdown = static_cast<f32>(std::max(0.0, g->launchAt - now));
            m.members = static_cast<u8>(std::min<size_t>(g->members.size(), 255));
            m.maxMembers = static_cast<u8>(def ? def->maxPlayers : 5);
            m.heroic = g->heroic;
            m.canHeroic = heroicReady(*g) && mayChoosePortalMode(p, *g);
        }
        m_host.send(p.clientId, net::Channel::Control, net::encode(m), true);
    };

    // Members who walked away, died or left.
    for (auto& g : m_portalGroups)
        for (auto it = g.members.begin(); it != g.members.end();)
        {
            Player* p = playerAt(*it);
            const Combatant* c = p ? combatantOf(p->id) : nullptr;
            const bool pulled = std::find(g.pulled.begin(), g.pulled.end(), *it) != g.pulled.end();
            const Portal& portal = m_portals[g.portal];
            const bool inZone = p && (pulled ? flatDistance(p->sim.state.position, portal.zone.centre()) <= kPartyPortalPull + 5.0f : portal.zone.contains(p->sim.state.position, kZoneStayMargin));
            const bool stay = p && p->realm == kOverworld && c && c->alive() && inZone;
            if (stay)
            {
                ++it;
                continue;
            }
            if (p) send(*p, nullptr);
            std::erase(g.pulled, *it);
            it = g.members.erase(it);
        }
    std::erase_if(m_portalGroups, [](const PortalGroup& g)
    {
        return g.members.empty();
    });

    // Players stepping into a portal join its open group (or start one).
    for (auto& [clientId, p] : m_players)
    {
        if (p.realm != kOverworld) continue;
        const Combatant* c = combatantOf(p.id);
        if (!c || !c->alive()) continue;
        bool grouped = false;
        for (const auto& g : m_portalGroups) grouped |= std::find(g.members.begin(), g.members.end(), clientId) != g.members.end();
        if (grouped) continue;
        for (size_t i = 0; i < m_portals.size(); ++i)
        {
            const Portal& portal = m_portals[i];
            if (portal.consumed) continue;
            if (!portal.zone.contains(p.sim.state.position)) continue;
            const DungeonDef* def = m_content.dungeons.find(portal.dungeonId);
            if (!def) continue;
            const size_t cap = static_cast<size_t>(def->maxPlayers);
            const Party* party = partyOf(p);
            auto inParty = [&](u32 otherClient)
            {
                const Player* o = playerAt(otherClient);
                return party && o && o->party == party->id;
            };
            // A party already inside this dungeon: go straight to them (Stage 6A, docs/SOCIAL.md).
            if (party)
            {
                u32 target = 0;
                for (const auto& [_, o] : m_players)
                    if (o.party == party->id && o.realm != kOverworld && realm(o.realm).dungeonId == portal.dungeonId &&
                        playersInRealm(o.realm).size() < cap && (!realm(o.realm).heroic || c->level >= kHeroicLevel))
                        target = o.realm;
                if (target)
                {
                    p.returnPos = portal.returnPos;
                    systemChat(p, "Joining your party in " + def->name);
                    movePlayerToRealm(p, target, realmSpawn(realm(target)));
                    break;
                }
            }
            // Join the group your party is in, else any open group, else start one.
            // Heroic groups take only level 30s (Stage 15).
            PortalGroup* g = nullptr;
            const bool thirty = c->level >= kHeroicLevel;
            for (auto& og : m_portalGroups)
                if (og.portal == i && og.members.size() < cap && (!og.heroic || thirty) && std::any_of(og.members.begin(), og.members.end(), inParty)) g = &og;
            if (!g)
                for (auto& og : m_portalGroups)
                    if (og.portal == i && og.members.size() < cap && (!og.heroic || thirty) && !party) g = &og;
            if (!g)
            {
                m_portalGroups.push_back({i, {}, now + m_cfg.portalWindow, 0.0});
                g = &m_portalGroups.back();
            }
            g->members.push_back(clientId);
            g->nextUpdate = 0.0; // tell everyone the new count now
            p.returnPos = portal.returnPos;
            // A party leader brings the members standing near the waiting room along.
            if (party && party->leader == p.account)
                for (auto& [oid, o] : m_players)
                {
                    if (oid == clientId || o.party != party->id || o.realm != kOverworld || g->members.size() >= cap) continue;
                    const Combatant* oc = combatantOf(o.id);
                    if (!oc || !oc->alive() || flatDistance(o.sim.state.position, portal.zone.centre()) > kPartyPortalPull) continue;
                    if (g->heroic && oc->level < kHeroicLevel) continue; // Stage 15
                    bool already = false;
                    for (auto& og : m_portalGroups) already |= std::find(og.members.begin(), og.members.end(), oid) != og.members.end();
                    if (already) continue;
                    g->members.push_back(oid);
                    g->pulled.push_back(oid);
                    o.returnPos = p.returnPos;
                    systemChat(o, p.name + " is taking the party into " + def->name);
                }
            break;
        }
    }

    // Countdown updates; launch the ones whose time has come.
    for (auto it = m_portalGroups.begin(); it != m_portalGroups.end();)
    {
        PortalGroup& g = *it;
        if (now < g.launchAt)
        {
            if (now >= g.nextUpdate)
            {
                g.nextUpdate = now + 1.0;
                for (u32 id : g.members)
                    if (Player* p = playerAt(id)) send(*p, &g);
            }
            ++it;
            continue;
        }
        const DungeonDef* def = m_content.dungeons.find(m_portals[g.portal].dungeonId);
        const u32 inst = def && !m_portals[g.portal].consumed ?
            createInstance(*def, g.heroic && heroicReady(g), m_portals[g.portal].themeTags, g.portal) : 0;
        // A copy: moving a player takes them out of every portal group, this one's list included
        // (Stage 15 milestone 13: iterating the list itself skipped every other member).
        const std::vector<u32> members = g.members;
        for (u32 id : members)
        {
            Player* p = playerAt(id);
            if (!p) continue;
            send(*p, nullptr);
            if (inst) movePlayerToRealm(*p, inst, realmSpawn(realm(inst)));
            else message(*p, "The portal flickers but won't open (too many dungeons running). Try again soon.");
        }
        it = m_portalGroups.erase(it);
    }
}

// ---- Heroic (Stage 15 milestone 4; docs/DUNGEONS.md#heroic) -----------------------------------

GameServer::PortalGroup* GameServer::portalGroupOf(u32 clientId)
{
    for (auto& g : m_portalGroups)
        if (std::find(g.members.begin(), g.members.end(), clientId) != g.members.end()) return &g;
    return nullptr;
}

bool GameServer::heroicReady(const PortalGroup& g)
{
    for (u32 id : g.members)
    {
        const auto it = m_players.find(id);
        const Combatant* c = it == m_players.end() ? nullptr : combatantOf(it->second.id);
        if (!c || c->level < kHeroicLevel) return false;
    }
    return !g.members.empty();
}

// A party's leader chooses for it; a group with no party in it lets anyone choose.
bool GameServer::mayChoosePortalMode(const Player& p, const PortalGroup& g)
{
    if (!p.party) return true;
    const Party* party = partyOf(p);
    if (!party || party->leader == p.account) return true;
    for (u32 id : g.members)
        if (const auto it = m_players.find(id); it != m_players.end() && &it->second != &p && it->second.party == p.party) return false;
    return true;
}

bool GameServer::choosePortalMode(Player& p, bool heroic, std::string* why)
{
    PortalGroup* g = portalGroupOf(p.clientId);
    if (!g)
    {
        *why = "Step into a dungeon's waiting room first";
        return false;
    }
    if (!mayChoosePortalMode(p, *g))
    {
        *why = "Your party's leader chooses";
        return false;
    }
    if (heroic)
        for (u32 id : g->members)
        {
            const auto it = m_players.find(id);
            const Combatant* c = it == m_players.end() ? nullptr : combatantOf(it->second.id);
            if (!c || c->level < kHeroicLevel)
            {
                *why = std::format("Heroic is for level {} only ({} is level {})", kHeroicLevel, it == m_players.end() ? std::string("someone") : it->second.name, c ? c->level : 0);
                return false;
            }
        }
    if (g->heroic == heroic) return true;
    g->heroic = heroic;
    g->nextUpdate = 0.0;
    const DungeonDef* def = m_content.dungeons.find(m_portals[g->portal].dungeonId);
    const std::string dname = def ? def->name : m_portals[g->portal].dungeonId;
    for (u32 id : g->members)
        if (auto it = m_players.find(id); it != m_players.end())
            systemChat(it->second, p.name + (heroic ? " chose Heroic: " : " chose normal: ") + dname);
    return true;
}

// ---- per tick ---------------------------------------------------------------------------------

void GameServer::tickDungeons(double now)
{
    if (!m_cfg.dungeonPortal.empty() && !m_devPortalPlaced) placeDevPortal();
    tickPortals(now);

    std::vector<u32> doomed;
    for (auto& [id, r] : m_realms)
    {
        if (r->overworld()) continue;
        const auto players = playersInRealm(id);
        if (players.empty())
        {
            if (r->emptySince < 0.0) r->emptySince = now;
            if (now - r->emptySince >= m_cfg.instanceLinger) doomed.push_back(id);
            continue;
        }
        r->emptySince = -1.0;
        tickEncounter(*r, now);
        // Exit waiting zones: the entrance room's, and the boss room's once the dungeon is cleared.
        // Each player standing inside gets their own countdown; stepping out cancels it.
        for (net::NetId pid : players)
        {
            Player* p = playerByEntity(pid);
            if (!p) continue;
            const Combatant* c = combatantOf(pid);
            const float margin = p->exitAt >= 0.0 ? kZoneStayMargin : 0.0f;
            bool inExit = false;
            if (c && c->alive())
                for (const auto& z : r->dungeonGen->layout().zones)
                {
                    if (z.zone.type != StampZoneType::DungeonExit) continue;
                    if (z.zone.tag == "cleared" && !r->cleared) continue;
                    if (z.zone.contains(p->sim.state.position, margin))
                    {
                        inExit = true;
                        break;
                    }
                }
            if (!inExit)
            {
                if (p->exitAt >= 0.0)
                {
                    p->exitAt = -1.0;
                    m_host.send(p->clientId, net::Channel::Control, net::encode(net::PortalGroup{}), true);
                }
                continue;
            }
            if (p->exitAt < 0.0)
            {
                p->exitAt = now + m_cfg.exitWindow;
                p->exitNextUpdate = 0.0;
            }
            if (now >= p->exitAt)
            {
                p->exitAt = -1.0;
                m_host.send(p->clientId, net::Channel::Control, net::encode(net::PortalGroup{}), true);
                leaveInstance(*p);
            }
            else if (now >= p->exitNextUpdate)
            {
                p->exitNextUpdate = now + 1.0;
                net::PortalGroup m;
                m.dungeonId = r->dungeonId;
                m.name = r->dungeon ? r->dungeon->name : r->dungeonId;
                m.countdown = static_cast<f32>(std::max(0.0, p->exitAt - now));
                m.members = 0;
                m.maxMembers = 0;
                m_host.send(p->clientId, net::Channel::Control, net::encode(m), true);
            }
        }
    }
    for (u32 id : doomed) destroyRealm(id);
}

void GameServer::debugAddTriggerZone(u32 realmId, const WorldZone& zone, const std::string& stampId)
{
    auto it = m_realms.find(realmId);
    if (it == m_realms.end()) return;
    it->second->triggerZones.push_back({zone, stampId, {}});
}

void GameServer::debugAddNoAggroZone(u32 realmId, const WorldZone& zone, const std::string& stampId)
{
    auto it = m_realms.find(realmId);
    if (it == m_realms.end()) return;
    it->second->noAggroZones.push_back({zone, stampId, zone.enabled});
}

GameServer::NoAggroFlags GameServer::noAggroFlagsAt(u32 realmId, const glm::vec3& pos) const
{
    NoAggroFlags flags;
    const auto it = m_realms.find(realmId);
    if (it == m_realms.end() || it->second->noAggroZones.empty()) return flags;
    for (const auto& nz : it->second->noAggroZones)
    {
        if (!nz.enabled || !nz.zone.contains(pos)) continue;
        flags.noAggro |= nz.zone.noAggro;
        flags.nonAttackable |= nz.zone.nonAttackable;
        flags.immobile |= nz.zone.immobile;
    }
    return flags;
}

size_t GameServer::setNoAggroZoneEnabled(u32 realmId, const std::string& tag, bool enabled)
{
    auto it = m_realms.find(realmId);
    if (it == m_realms.end()) return 0;
    size_t count = 0;
    bool newlyNoAggro = false;
    for (auto& nz : it->second->noAggroZones)
    {
        if (nz.zone.tag != tag) continue;
        nz.enabled = enabled;
        if (enabled && nz.zone.noAggro) newlyNoAggro = true;
        ++count;
    }
    if (newlyNoAggro)
    {
        for (auto [e, c, cr] : m_reg.view<Combatant, Creature>().each())
        {
            if (c.realm != realmId || !noAggroFlagsAt(realmId, c.position).noAggro) continue;
            for (auto tit = cr.threat.begin(); tit != cr.threat.end();)
            {
                const Combatant* t = combatantOf(tit->first);
                tit = (!t || t->isPlayer) ? cr.threat.erase(tit) : std::next(tit);
            }
            if (const Combatant* t = cr.target ? combatantOf(cr.target) : nullptr; t && t->isPlayer)
            {
                cr.target = 0;
                cr.windupUntil = -1.0;
                cr.path.clear();
                if (cr.cast.ability)
                {
                    Caster cs = casterFor(c, cr);
                    interruptCast(cs, "");
                }
                if (cr.state == AiState::Combat) cr.state = AiState::Idle;
            }
        }
    }
    return count;
}

std::optional<bool> GameServer::isNoAggroZoneEnabled(u32 realmId, const std::string& tag) const
{
    const auto it = m_realms.find(realmId);
    if (it == m_realms.end()) return std::nullopt;
    bool found = false;
    bool anyEnabled = false;
    for (const auto& nz : it->second->noAggroZones)
    {
        if (nz.zone.tag != tag) continue;
        found = true;
        if (nz.enabled) anyEnabled = true;
    }
    if (!found) return std::nullopt;
    return anyEnabled;
}

void GameServer::tickTriggers()
{
    // Collect active combatants grouped by realm only when at least one realm has trigger zones.
    bool anyZones = false;
    for (const auto& [_, rPtr] : m_realms)
        if (!rPtr->triggerZones.empty())
        {
            anyZones = true;
            break;
        }
    if (!anyZones) return;

    struct ActiveEntity
    {
        net::NetId id = 0;
        bool isPlayer = false;
        glm::vec3 pos{0.0f};
    };
    std::unordered_map<u32, std::vector<ActiveEntity>> byRealm;
    for (const auto [e, c] : m_reg.view<const Combatant>().each())
    {
        if (!c.alive()) continue;
        auto rit = m_realms.find(c.realm);
        if (rit == m_realms.end() || rit->second->triggerZones.empty()) continue;
        byRealm[c.realm].push_back({c.id, c.isPlayer, c.position});
    }

    auto emitTrigger = [&](GameEvent ev, const Realm::TriggerZone& tz, u32 realmId, net::NetId id, bool isPlayer, const glm::vec3& pos)
    {
        m_events.emit(ev, {
            {"tag", tz.zone.tag},
            {"entity", static_cast<double>(id)},
            {"kind", std::string(isPlayer ? "player" : "mob")},
            {"stamp", tz.stampId},
            {"x", static_cast<double>(pos.x)},
            {"y", static_cast<double>(pos.y)},
            {"z", static_cast<double>(pos.z)},
            {"instance", static_cast<double>(realmId)},
        });
    };

    for (auto& [realmId, rPtr] : m_realms)
    {
        if (rPtr->triggerZones.empty()) continue;
        const auto it = byRealm.find(realmId);
        static const std::vector<ActiveEntity> kEmpty;
        const auto& entities = it != byRealm.end() ? it->second : kEmpty;

        std::unordered_map<net::NetId, Realm::TriggerOccupant> inside;
        for (auto& tz : rPtr->triggerZones)
        {
            inside.clear();
            for (const auto& ent : entities)
                if (tz.zone.contains(ent.pos)) inside[ent.id] = {ent.isPlayer, ent.pos};

            // Entities that just entered.
            for (const auto& [id, occ] : inside)
            {
                auto prev = tz.occupants.find(id);
                if (prev == tz.occupants.end())
                    emitTrigger(GameEvent::OnTriggerEnter, tz, realmId, id, occ.isPlayer, occ.lastPos);
            }
            // Entities that left (or died / despawned / changed realm).
            for (const auto& [id, prevOcc] : tz.occupants)
            {
                if (!inside.contains(id))
                    emitTrigger(GameEvent::OnTriggerExit, tz, realmId, id, prevOcc.isPlayer, prevOcc.lastPos);
            }
            tz.occupants = std::move(inside);
            inside = {};
        }
    }
}

// ---- the boss encounter -----------------------------------------------------------------------

void GameServer::sealBossRoom(Realm& r, bool seal)
{
    const DungeonLayout& L = r.dungeonGen->layout();
    if (L.bossRoom < 0) return;
    const DungeonRoom& room = L.rooms[static_cast<size_t>(L.bossRoom)];
    if (seal)
    {
        r.sealCells.clear();
        for (const auto& d : room.doors)
            if (d.used)
                for (const auto& cell : DungeonGenerator::doorCells(d))
                    if (r.world->voxelAt(cell.x, cell.y, cell.z).isEmpty() && editVoxel(r, cell, r.dungeonGen->barrier())) r.sealCells.push_back(cell);
    }
    else
    {
        for (const auto& cell : r.sealCells) editVoxel(r, cell, Voxel::air());
        r.sealCells.clear();
    }
    r.sealed = seal;
    ++r.encounterVersion;
}

void GameServer::resetEncounter(Realm& r)
{
    // Everyone in the boss room died or left: the Warden goes back to waiting.
    sealBossRoom(r, false);
    std::vector<net::NetId> summons;
    for (auto [e, c, cr] : m_reg.view<Combatant, Creature>().each())
    {
        if (c.realm != r.id) continue;
        if (cr.summoner) summons.push_back(c.id);
        if (c.id == r.boss)
        {
            c.vitals.health = c.vitals.maxHealth;
            purgeStatuses(c, true, "removed");
            purgeStatuses(c, false, "removed");
            cr.threat.clear();
            cr.target = 0;
            cr.state = AiState::Idle;
            cr.evading = false;
            cr.windupUntil = -1.0;
            cr.body = {};
            cr.body.position = cr.home;
            cr.phase = 1;
            c.position = cr.home;
            creatureHook(c, cr, "onReset", {}); // Stage 15
        }
    }
    for (net::NetId id : summons)
    {
        removeCombatant(id);
        m_removedEntities.push_back(id);
        for (auto& [_, p] : m_players) p.view->forget(id);
    }
    r.bossPhase = 0;
    ++r.encounterVersion;
    dungeonHook(r, "onEncounterReset", {{"boss", static_cast<double>(r.boss)}});
    for (net::NetId pid : playersInRealm(r.id))
        if (Player* p = playerByEntity(pid)) message(*p, "The Warden's chamber falls silent again.");
}

void GameServer::tickEncounter(Realm& r, double now)
{
    (void)now;
    const DungeonLayout& L = r.dungeonGen->layout();
    // Find the boss once it exists.
    if (!r.boss && !r.cleared)
        for (const auto [e, c, cr] : m_reg.view<const Combatant, const Creature>().each())
            if (c.realm == r.id && cr.def->boss)
            {
                r.boss = c.id;
                ++r.encounterVersion;
            }
    Combatant* boss = r.boss ? combatantOf(r.boss) : nullptr;
    Creature* bossCr = r.boss ? m_reg.try_get<Creature>(entityOf(r.boss)) : nullptr;
    if (boss && bossCr && !r.cleared)
    {
        if (r.bossPhase == 0 && bossCr->state == AiState::Combat)
        {
            // Pulled: seal the room behind the players.
            r.bossPhase = std::max(1, bossCr->phase);
            sealBossRoom(r, true);
            m_events.emit(GameEvent::OnBossPulled, {{"dungeon", r.dungeonId}, {"instance", static_cast<double>(r.id)}, {"boss", static_cast<double>(r.boss)}});
            dungeonHook(r, "onBossPulled", {{"boss", static_cast<double>(r.boss)}});
        }
        if (r.bossPhase > 0 && bossCr->phase != r.bossPhase)
        {
            r.bossPhase = bossCr->phase;
            ++r.encounterVersion;
        }
        if (r.bossPhase > 0 && L.bossRoom >= 0)
        {
            // A wipe: nobody alive is left inside the boss room.
            const DungeonRoom& room = L.rooms[static_cast<size_t>(L.bossRoom)];
            bool anyone = false;
            for (net::NetId pid : playersInRealm(r.id))
            {
                const Combatant* pc = combatantOf(pid);
                anyone |= pc && pc->alive() && room.contains(pc->position.x, pc->position.y, pc->position.z);
            }
            if (!anyone || bossCr->evading) resetEncounter(r);
        }
    }
    if (r.encounterSent != r.encounterVersion)
    {
        r.encounterSent = r.encounterVersion;
        net::EncounterState es;
        es.boss = r.boss;
        es.phase = static_cast<u8>(std::clamp(r.bossPhase, 0, 16));
        es.sealed = r.sealed;
        es.cleared = r.cleared;
        if (bossCr) es.name = bossCr->def->name;
        else if (const CreatureDef* d = r.dungeon ? m_content.combat.creature(r.dungeon->boss) : nullptr) es.name = d->name;
        sendToRealm(r.id, net::encode(es));
    }
}

void GameServer::onDungeonCreatureKilled(Realm& r, net::NetId victim, const Creature& cr)
{
    // Room cleared: the last creature of its group (not counting script summons) is dead.
    if (!cr.room.empty() && !cr.summoner && !r.roomsCleared.contains(cr.room))
    {
        bool left = false;
        for (const auto [e, c, ocr] : m_reg.view<const Combatant, const Creature>().each())
            left |= c.realm == r.id && c.id != victim && c.alive() && ocr.room == cr.room && !ocr.summoner;
        for (const auto& sp : r.spawners) left |= sp.room == cr.room && !sp.spent && sp.current == 0; // not spawned yet
        if (!left)
        {
            r.roomsCleared.insert(cr.room);
            m_events.emit(GameEvent::OnRoomCleared, {{"dungeon", r.dungeonId}, {"instance", static_cast<double>(r.id)}, {"room", cr.room}});
            dungeonHook(r, "onRoomCleared", {});
        }
    }
    if (victim != r.boss || r.cleared) return;
    // The boss is dead: the dungeon is cleared. Everyone in the instance gets the rewards.
    r.cleared = true;
    r.bossPhase = 0;
    sealBossRoom(r, false);
    ++r.encounterVersion;
    if (r.sourcePortal && *r.sourcePortal < m_portals.size())
    {
        Portal& portal = m_portals[*r.sourcePortal];
        if (portal.singleUse && !portal.consumed)
        {
            portal.consumed = true;
            for (auto it = m_portalGroups.begin(); it != m_portalGroups.end();)
            {
                if (it->portal != *r.sourcePortal)
                {
                    ++it;
                    continue;
                }
                for (u32 cid : it->members)
                {
                    if (auto pit = m_players.find(cid); pit != m_players.end())
                    {
                        m_host.send(pit->second.clientId, net::Channel::Control, net::encode(net::PortalGroup{}), true);
                        message(pit->second, "This dungeon has already been cleared and is now sealed.");
                    }
                }
                it = m_portalGroups.erase(it);
            }
            BQ_LOG_INFO("server", "single-use dungeon portal {} ({}) consumed on completion", *r.sourcePortal, r.dungeonId);
        }
    }
    m_events.emit(GameEvent::OnBossDefeated, {{"dungeon", r.dungeonId}, {"instance", static_cast<double>(r.id)}, {"boss", static_cast<double>(victim)}});
    m_events.emit(GameEvent::OnDungeonCleared, {{"dungeon", r.dungeonId}, {"instance", static_cast<double>(r.id)}});
    dungeonHook(r, "onCleared", {});
    const std::string name = r.dungeon->name + (r.heroic ? " (Heroic)" : "");
    for (net::NetId pid : playersInRealm(r.id))
    {
        Player* p = playerByEntity(pid);
        if (!p) continue;
        std::string got;
        auto roll = [&](const std::vector<std::string>& tables)
        {
            for (const auto& tableId : tables)
                if (const LootTable* t = m_content.items.lootTable(tableId))
                {
                    const std::string g = rollLootInto(*p, *t);
                    if (!g.empty()) got += (got.empty() ? "" : ", ") + g;
                }
        };
        roll(r.dungeon->rewards);
        // Stage 15: Heroic rewards once a day per character per dungeon (heroic_lockouts).
        bool locked = false;
        if (r.heroic)
        {
            i64& day = p->heroicDays[r.dungeonId];
            locked = day == heroicToday();
            if (!locked)
            {
                day = heroicToday();
                p->saveDirty = true;
                roll(r.dungeon->heroicRewards);
            }
        }
        message(*p, name + " cleared! You receive: " + (got.empty() ? std::string("nothing (bag full?)") : got));
        achieve(*p, "dungeon", r.dungeonId, r.heroic ? std::vector<std::string>{"heroic"} : std::vector<std::string>{}); // Stage 15
        if (locked) message(*p, "You've had " + r.dungeon->name + "'s Heroic rewards today. They return at midnight UTC.");
    }
}

// ---- Lua: boss and dungeon API ----------------------------------------------------------------

void GameServer::bindDungeonApi()
{
    sol::state& lua = m_scripts->lua();
    sol::table bq = lua["bq"];

    bq.set_function("now", [this]()
    {
        return m_now;
    });
    // bq.getPhase(creature) / bq.setPhase(creature, n): boss phases (shown in the boss frame).
    bq.set_function("getPhase", [this](double id) -> double
    {
        const entt::entity e = entityOf(static_cast<net::NetId>(id));
        const Creature* cr = e == entt::null ? nullptr : m_reg.try_get<Creature>(e);
        return cr ? cr->phase : 0;
    });
    // Stage 15: a change runs the creature's onPhase hook (ctx.phase the new one, ctx.from the old).
    bq.set_function("setPhase", [this](double id, double phase)
    {
        const entt::entity e = entityOf(static_cast<net::NetId>(id));
        Creature* cr = e == entt::null ? nullptr : m_reg.try_get<Creature>(e);
        if (!cr) return;
        const int from = cr->phase, to = std::clamp(static_cast<int>(phase), 1, 16);
        cr->phase = to;
        static int depth = 0; // onPhase setting the phase again: at most 4 deep
        if (to == from || depth >= 4) return;
        if (const Combatant* c = combatantOf(static_cast<net::NetId>(id)))
        {
            ++depth;
            creatureHook(*c, *cr, "onPhase", {{"from", static_cast<double>(from)}});
            --depth;
        }
    });
    // bq.say(creature, text): a yell everyone in its realm sees (a dungeon instance), or in the
    // overworld those within 60 m (Stage 11: escorts talking to their players).
    bq.set_function("say", [this](double id, const std::string& text)
    {
        const Combatant* c = combatantOf(static_cast<net::NetId>(id));
        if (!c) return;
        const net::Packet pk = net::encode(net::CreatureYell{c->id, text.substr(0, net::kMaxYellLength)});
        if (c->realm != kOverworld) return sendToRealm(c->realm, pk);
        for (const auto& [_, p] : m_players)
            if (p.realm == kOverworld && glm::length(p.sim.state.position - c->position) <= 60.0f) m_host.send(p.clientId, net::Channel::Control, pk, true);
    });
    // bq.spawnCreature(id, x, y, z [, summoner]) -> entity id: an add in the summoner's realm (or
    // the overworld). Adds are removed if the encounter resets.
    bq.set_function("spawnCreature", [this](const std::string& creature, double x, double y, double z, sol::optional<double> summoner) -> double
    {
        const CreatureDef* def = m_content.combat.creature(creature);
        if (!def) throw sol::error("bq.spawnCreature: unknown creature '" + creature + "'");
        u32 realmId = kOverworld;
        std::string room;
        int group = -1;
        if (summoner)
            if (const Combatant* s = combatantOf(static_cast<net::NetId>(*summoner)))
            {
                realmId = s->realm;
                if (const Creature* scr = m_reg.try_get<Creature>(entityOf(s->id)))
                {
                    room = scr->room;
                    group = scr->group;
                }
            }
        size_t count = 0;
        for (const auto [e, c, cr] : m_reg.view<const Combatant, const Creature>().each()) count += c.realm == realmId;
        if (count > 400) return 0.0; // runaway scripts
        const net::NetId id = spawnCreatureAt(realm(realmId), *def, {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)}, 0.0f, -1);
        if (Creature* cr = m_reg.try_get<Creature>(entityOf(id)))
        {
            cr->summoner = summoner ? static_cast<net::NetId>(*summoner) : 0;
            cr->room = room;
            cr->group = group;
        }
        return static_cast<double>(id);
    });
    // bq.summons(creature) -> { ids } of its living adds.
    bq.set_function("summons", [this](sol::this_state s, double id)
    {
        sol::state_view L(s);
        sol::table out = L.create_table();
        int n = 1;
        for (const auto [e, c, cr] : m_reg.view<const Combatant, const Creature>().each())
            if (cr.summoner == static_cast<net::NetId>(id) && c.alive()) out[n++] = c.id;
        return out;
    });
    // bq.markers(entity, prefix) -> { {x, y, z, tag} } of the dungeon markers (custom / interactive)
    // whose tag starts with prefix, in that entity's instance.
    bq.set_function("markers", [this](sol::this_state s, double id, const std::string& prefix)
    {
        sol::state_view L(s);
        sol::table out = L.create_table();
        const Combatant* c = combatantOf(static_cast<net::NetId>(id));
        if (!c || !m_realms.contains(c->realm)) return out;
        const Realm& r = realm(c->realm);
        if (!r.dungeonGen) return out;
        int n = 1;
        for (const auto& m : r.dungeonGen->layout().markers)
            if (m.marker.tag.rfind(prefix, 0) == 0)
            {
                sol::table t = L.create_table();
                t["x"] = m.marker.pos.x + 0.5;
                t["y"] = m.marker.pos.y;
                t["z"] = m.marker.pos.z + 0.5;
                t["tag"] = m.marker.tag;
                out[n++] = t;
            }
        return out;
    });
    // bq.playersNear(entity, radius) -> { ids } of living players in its realm within radius.
    bq.set_function("playersNear", [this](sol::this_state s, double id, double radius)
    {
        sol::state_view L(s);
        sol::table out = L.create_table();
        const Combatant* c = combatantOf(static_cast<net::NetId>(id));
        if (!c) return out;
        int n = 1;
        for (const auto [e, t] : m_reg.view<const Combatant>().each())
            if (t.isPlayer && t.alive() && t.realm == c->realm && glm::length(t.position - c->position) <= std::clamp(radius, 0.0, 80.0)) out[n++] = t.id;
        return out;
    });
    // bq.setNoAggroZone(tag, enabled [, instance]) -> number of matching zones toggled.
    bq.set_function("setNoAggroZone", [this](const std::string& tag, bool enabled, sol::optional<double> instance) -> double
    {
        const u32 realmId = instance ? static_cast<u32>(*instance) : kOverworld;
        return static_cast<double>(setNoAggroZoneEnabled(realmId, tag, enabled));
    });
    // bq.isNoAggroZoneEnabled(tag [, instance]) -> bool or nil if no matching zone exists.
    bq.set_function("isNoAggroZoneEnabled", [this](sol::this_state s, const std::string& tag, sol::optional<double> instance) -> sol::object
    {
        sol::state_view L(s);
        const u32 realmId = instance ? static_cast<u32>(*instance) : kOverworld;
        const auto res = isNoAggroZoneEnabled(realmId, tag);
        if (!res) return sol::make_object(L, sol::lua_nil);
        return sol::make_object(L, *res);
    });
    // bq.telegraph(caster, abilityId, x, y, z): a ground AoE of that ability lands at (x, y, z) after
    // its delay, telegraphed to everyone (boss mechanics; no cooldown or cost).
    bq.set_function("telegraph", [this](double casterId, const std::string& abilityId, double x, double y, double z) -> bool
    {
        const AbilityDef* a = m_content.combat.ability(abilityId);
        if (!a || a->kind != AbilityKind::GroundAoe) throw sol::error("bq.telegraph: '" + abilityId + "' isn't a ground_aoe ability");
        Combatant* c = combatantOf(static_cast<net::NetId>(casterId));
        if (!c || !c->alive()) return false;
        Realm& r = realmOf(*c);
        if (r.aoes.size() > 64) return false;
        const glm::vec3 at{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
        if (glm::length(at - c->position) > 60.0f) return false;
        r.aoes.push_back({a, c->id, at, m_now + a->delay});
        net::CastEvent ev{c->id, ItemDatabase::hashId(a->id), net::CastPhase::Complete, static_cast<f32>(a->delay), 0, at, 0, {}};
        sendCastEvent(c->id, ev);
        return true;
    });
}

} // namespace bq::sim
