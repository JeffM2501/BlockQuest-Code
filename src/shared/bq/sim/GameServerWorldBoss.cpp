// Stage 15 milestone 8: world bosses (docs/COMBAT.md#world-bosses).
//   Places     each world boss finds a few places in its biome when the server starts.
//   Schedule   it rises 4-6 hours after it was last killed (the first time, a quarter to all of
//              respawn_min after the start), announced `warning` seconds before and when it rises.
//   Scaling    its health follows the players who hit it in its first minute of fighting, 1 to 20:
//              health x (0.4 + 0.6 x fighters / 10).
//   Credit     everyone who hit it, healed someone fighting it, or was hit by it, and their party
//              and raid, within 60 m when it dies: each rolls its loot (mail when the bag is full).
//   Arena      it won't leave its arena (its leash). When nobody is in it for 2 minutes during a
//              fight, it heals and the fight starts over.
#include "bq/sim/GameServer.h"

#include "bq/core/Clock.h"
#include "bq/core/JobSystem.h"
#include "bq/core/Log.h"
#include "bq/items/ItemData.h"
#include "bq/net/DungeonMessages.h"
#include "bq/persist/IoThread.h"
#include "bq/worldgen/WorldGenerator.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace bq::sim
{

namespace
{

constexpr double kFirstMinute = 60.0;     // fighters counted for scaling
constexpr double kEmptyReset = 120.0;     // nobody in the arena this long: it heals
constexpr float kCreditRange = 60.0f;     // credited fighters this near when it dies
constexpr float kFrameRange = 40.0f;      // the boss frame shows this far past the arena
constexpr int kMaxScaledFighters = 20;
constexpr float kPlaceSpacing = 400.0f;   // its places this far apart, where the biome allows

double scaleFor(size_t fighters)
{
    const double n = static_cast<double>(std::clamp<size_t>(fighters, 1, kMaxScaledFighters));
    return 0.4 + 0.6 * n / 10.0;
}

} // namespace

void GameServer::announce(const std::string& text)
{
    for (auto& [_, p] : m_players) systemChat(p, text);
}

void GameServer::findWorldBossPlaces(const CreatureDef& def, WorldBossState& st)
{
    st.placesFound = true;
    if (m_cfg.worldBossLoad) // the load test: the first world boss by the crowd at spawn, no other
    {
        const CreatureDef* first = nullptr;
        for (const CreatureDef& c : m_content.combat.creatures())
            if (c.worldBoss && !first) first = &c;
        if (first == &def) st.places.emplace_back(0.5f, realm(kOverworld).source->surfaceHeight(0, 25) + 1.0f, 25.5f);
        return;
    }
    const WorldBossDef& wb = *def.worldBoss;
    const auto& biomes = m_generator->data().biomes;
    const float minD = std::max(wb.minDistance, 64.0f);
    const float maxD = wb.maxDistance > 0.0f ? wb.maxDistance : 4000.0f;
    Realm& world = realm(kOverworld);
    std::vector<glm::vec2> found;
    // Rings outward, the angles turned a little per ring: the same places for the same world.
    for (float r = minD; r <= maxD && static_cast<int>(found.size()) < wb.places; r += 48.0f)
        for (int k = 0; k < 24 && static_cast<int>(found.size()) < wb.places; ++k)
        {
            const float a = static_cast<float>(k) * 0.2618f + r * 0.0137f;
            const float x = std::cos(a) * r, z = std::sin(a) * r;
            const i32 ix = floorToInt(x), iz = floorToInt(z);
            const int bi = m_generator->biomeAt(ix, iz);
            if (bi < 0 || static_cast<size_t>(bi) >= biomes.size() || biomes[static_cast<size_t>(bi)].name != wb.biome) continue;
            if (nearTown(x, z, wb.arena + 60.0f)) continue;
            if (std::any_of(found.begin(), found.end(), [&](glm::vec2 f)
            { return glm::length(f - glm::vec2(x, z)) < kPlaceSpacing; }))
                continue;
            found.emplace_back(x, z);
        }
    for (const glm::vec2 f : found)
    {
        const i32 ix = floorToInt(f.x), iz = floorToInt(f.y);
        st.places.emplace_back(static_cast<float>(ix) + 0.5f, world.source->surfaceHeight(ix, iz) + 1.0f, static_cast<float>(iz) + 0.5f);
    }
    if (st.places.empty()) BQ_LOG_WARN("server", "world boss {}: no place in biome {} within {:.0f}-{:.0f} m: it won't rise", def.id, wb.biome, minD, maxD);
    else BQ_LOG_INFO("server", "world boss {}: {} place(s), the first at ({:.0f}, {:.0f})", def.id, st.places.size(), st.places[0].x, st.places[0].z);
}

// Stage 16 milestone 12: once, on the first tick (the clock is running then).
void GameServer::restoreCreatureTimers()
{
    if (m_loadedTimers.empty()) return;
    const double unix = m_unixAtNow;
    for (const auto& t : m_loadedTimers)
    {
        const CreatureDef* def = m_content.combat.creature(t.creature);
        if (!def || (!def->rare && !def->worldBoss)) continue;
        const double at = m_now + (t.up ? 0.0 : std::max(0.0, t.at - unix));
        if (def->rare) m_rares[t.creature].readyAt = at; // one that was out may come back any time
        if (!def->worldBoss) continue;
        WorldBossState& st = m_worldBosses[t.creature];
        st.place = std::max(0, t.place);
        st.warned = t.up; // it was up: it's there again, healed
        // Due while the server was down: everyone gets the warning first.
        st.riseAt = t.up || t.at > unix ? at : m_now + def->worldBoss->warning * m_cfg.worldBossTimerScale;
    }
    BQ_LOG_INFO("server", "{} rare and world boss timer(s) restored", m_loadedTimers.size());
    m_loadedTimers.clear();
}

void GameServer::saveCreatureTimers()
{
    if (!m_io || !m_loadedTimers.empty() || m_cfg.worldBossLoad) return;
    const double unix = m_unixAtNow;
    std::vector<persist::SavedCreatureTimer> rows;
    std::string sig;
    auto add = [&](const std::string& id, bool up, double at, int place)
    {
        if (!up && at < 0.0) return; // not scheduled yet
        rows.push_back({id, up ? unix : unix + at - m_now, place, up});
        sig += up ? std::format("{} up {};", id, place) : std::format("{} {:.3f} {};", id, at, place);
    };
    for (const auto& c : m_content.combat.creatures())
    {
        if (const auto it = m_rares.find(c.id); c.rare && it != m_rares.end())
        {
            const Combatant* out = it->second.alive ? combatantOf(it->second.alive) : nullptr;
            add(c.id, out && out->alive(), it->second.readyAt, 0);
        }
        if (const auto it = m_worldBosses.find(c.id); c.worldBoss && it != m_worldBosses.end()) add(c.id, it->second.alive != 0, it->second.riseAt, it->second.place);
    }
    if (rows.empty() || sig == m_creatureTimersSaved) return;
    m_creatureTimersSaved = std::move(sig);
    m_io->post([rows = std::move(rows)](persist::Database& db)
    {
        if (!persist::store::saveCreatureTimers(db, rows)) BQ_LOG_ERROR("db", "saving rare and world boss timers failed");
    });
}

// Stage 17: before anyone connects. The search works out the biomes, towns and roads of a good part
// of the world, which held up the first tick for 3.5 s; the bosses are searched for side by side.
void GameServer::findAllWorldBossPlaces()
{
    if (!m_cfg.worldBosses) return;
    const auto t0 = Clock::now();
    size_t n = 0;
    for (const CreatureDef& def : m_content.combat.creatures())
    {
        if (!def.worldBoss) continue;
        WorldBossState& st = m_worldBosses[def.id]; // (a map's values stay where they are)
        if (st.placesFound) continue;
        ++n;
        m_jobs.submit([this, &def, &st]
        {
            findWorldBossPlaces(def, st);
        });
    }
    m_jobs.waitIdle();
    if (n) BQ_LOG_INFO("server", "places for {} world boss(es) found in {:.0f} ms", n, secondsSince(t0) * 1000.0);
}

void GameServer::tickWorldBosses(double now)
{
    if (!m_cfg.worldBosses || now < m_worldBossTickAt) return;
    m_worldBossTickAt = now + 1.0;
    const double scale = m_cfg.worldBossTimerScale;
    for (const CreatureDef& def : m_content.combat.creatures())
    {
        if (!def.worldBoss) continue;
        const WorldBossDef& wb = *def.worldBoss;
        WorldBossState& st = m_worldBosses[def.id];
        if (!st.placesFound) findWorldBossPlaces(def, st);
        if (st.places.empty()) continue;
        if (static_cast<size_t>(st.place) >= st.places.size()) st.place = 0; // saved by an older world
        if (st.riseAt < 0.0 && !st.alive)
        {
            st.riseAt = m_cfg.worldBossLoad ? now + 30.0 : now + wb.respawnMin * (0.25 + 0.75 * static_cast<double>(rollCount(0, 1000)) / 1000.0) * scale;
            st.place = static_cast<int>(rollCount(0, static_cast<u32>(st.places.size() - 1)));
            st.warned = false;
        }
        const glm::vec3 place = st.places[static_cast<size_t>(st.place)];
        const std::string where = std::format("in the {} near ({:.0f}, {:.0f})", wb.biome, place.x, place.z);

        if (!st.alive)
        {
            if (!st.warned && now >= st.riseAt - wb.warning * scale)
            {
                st.warned = true;
                const int minutes = static_cast<int>(std::lround(std::max(0.0, st.riseAt - now) / 60.0));
                announce(std::format("{} stirs {}. It rises in {} minute{}.", def.name, where, minutes, minutes == 1 ? "" : "s"));
            }
            if (now < st.riseAt) continue;
            const net::NetId id = spawnCreatureAt(realm(kOverworld), def, place, 0.0f, -1);
            if (!id) continue;
            st.alive = id;
            st.riseAt = -1.0;
            st.engagedAt = st.emptySince = -1.0;
            st.fighters.clear();
            st.credit.clear();
            if (Combatant* c = combatantOf(id))
            {
                // The load test's bots have no gear or talents: a tenth of its health, so it dies and rises again.
                st.baseHealth = c->baseStats["max_health"] * (m_cfg.worldBossLoad ? 0.1 : 1.0);
                c->baseStats["max_health"] = st.baseHealth * scaleFor(1);
                refreshCombatStats(*c, nullptr);
                c->vitals.health = c->vitals.maxHealth;
            }
            announce(std::format("{} has risen {}!", def.name, where));
            ++m_worldBossRises;
            if (const Combatant* rc = combatantOf(id)) // Stage 15 milestone 12: scripts
                if (const Creature* rcr = m_reg.try_get<Creature>(entityOf(id))) creatureHook(*rc, *rcr, "onRise", {});
            m_events.emit(GameEvent::OnWorldBossRisen, {{"boss", static_cast<double>(id)}, {"creature", def.id}, {"x", static_cast<double>(place.x)}, {"y", static_cast<double>(place.y)}, {"z", static_cast<double>(place.z)}});
            BQ_LOG_INFO("server", "world boss {} rose at ({:.0f}, {:.0f})", def.id, place.x, place.z);
            continue;
        }

        Combatant* c = combatantOf(st.alive);
        if (!c || !c->alive()) continue; // its death is handled in onWorldBossKilled
        // Scaling: the players who hit it in its first minute of fighting.
        if (st.engagedAt >= 0.0 && now - st.engagedAt <= kFirstMinute)
        {
            const double want = st.baseHealth * scaleFor(st.fighters.size());
            if (std::abs(c->baseStats["max_health"] - want) > 0.5)
            {
                const double frac = c->vitals.maxHealth > 0.0 ? c->vitals.health / c->vitals.maxHealth : 1.0;
                c->baseStats["max_health"] = want;
                refreshCombatStats(*c, nullptr);
                c->vitals.health = std::max(1.0, frac * c->vitals.maxHealth);
                if (const Creature* scr = m_reg.try_get<Creature>(entityOf(st.alive))) creatureHook(*c, *scr, "onScale", {{"fighters", static_cast<double>(st.fighters.size())}});
            }
        }
        // Nobody in the arena for 2 minutes during a fight: it heals and starts over.
        bool anyone = false;
        for (const auto& [_, p] : m_players)
            if (p.realm == kOverworld && glm::length(p.sim.state.position - place) <= wb.arena + 20.0f)
                if (const Combatant* pc = combatantOf(p.id); pc && pc->alive()) anyone = true;
        if (anyone || st.engagedAt < 0.0) st.emptySince = -1.0;
        else if (st.emptySince < 0.0) st.emptySince = now;
        else if (now - st.emptySince >= kEmptyReset * scale)
        {
            st.engagedAt = st.emptySince = -1.0;
            st.fighters.clear();
            st.credit.clear();
            c->baseStats["max_health"] = st.baseHealth * scaleFor(1);
            refreshCombatStats(*c, nullptr);
            c->vitals.health = c->vitals.maxHealth;
            if (Creature* cr = m_reg.try_get<Creature>(entityOf(st.alive)))
            {
                cr->threat.clear();
                creatureHook(*c, *cr, "onReset", {});
            }
            announce(std::format("{} has driven off its attackers.", def.name));
            m_events.emit(GameEvent::OnWorldBossReset, {{"boss", static_cast<double>(st.alive)}, {"creature", def.id}});
        }
        // The boss frame for players near its arena.
        for (auto& [_, p] : m_players)
        {
            const bool near = p.realm == kOverworld && glm::length(p.sim.state.position - place) <= wb.arena + kFrameRange;
            if (near == (p.worldBossShown == st.alive)) continue;
            if (!near && p.worldBossShown != st.alive) continue;
            p.worldBossShown = near ? st.alive : 0;
            net::EncounterState es;
            if (near)
            {
                es.boss = st.alive;
                es.name = def.name;
            }
            m_host.send(p.clientId, net::Channel::Control, net::encode(es), true);
        }
    }
}

void GameServer::worldBossContact(net::NetId src, net::NetId dst, bool heal)
{
    if (m_worldBosses.empty() || !src) return;
    for (auto& [id, st] : m_worldBosses)
    {
        if (!st.alive) continue;
        if (heal)
        {
            // Healing someone who's fighting it.
            if (src != dst && st.credit.contains(dst) && playerByEntity(src)) st.credit.insert(src);
            continue;
        }
        net::NetId player = 0;
        if (dst == st.alive && playerByEntity(src)) player = src; // hit it
        else if (src == st.alive && playerByEntity(dst)) player = dst; // was hit by it
        if (!player) continue;
        if (st.engagedAt < 0.0) st.engagedAt = m_now;
        st.credit.insert(player);
        if (dst == st.alive && m_now - st.engagedAt <= kFirstMinute) st.fighters.insert(player);
    }
}

void GameServer::onWorldBossKilled(const CreatureDef& def, Creature& cr, const glm::vec3& at, u32 realmId)
{
    WorldBossState& st = m_worldBosses[def.id];
    const net::NetId boss = st.alive;
    // Its own rolls, one per credited fighter: nothing stays in the corpse.
    cr.loot = {};
    cr.personal.clear();
    std::vector<Player*> credited;
    auto add = [&](Player* p)
    {
        if (p && p->realm == realmId && glm::length(p->sim.state.position - at) <= kCreditRange &&
            std::find(credited.begin(), credited.end(), p) == credited.end())
            credited.push_back(p);
    };
    for (net::NetId id : st.credit) add(playerByEntity(id));
    for (size_t i = 0, n = credited.size(); i < n; ++i) // their party, and their raid: one group
    {
        Player* p = credited[i];
        if (Raid* raid = raidOf(*p))
            for (Player* o : raidMembers(*raid)) add(o);
        else
            for (Player* o : partyMembersNear(*p, kCreditRange)) add(o);
    }
    const LootTable* table = m_content.items.lootTable(def.loot);
    for (Player* p : credited)
    {
        std::string got;
        if (table)
        {
            LootPool pool = rollLootPool(*table);
            if (pool.gold > 0)
            {
                giveGold(*p, pool.gold, "loot");
                got = std::format("{} gold", pool.gold);
            }
            for (auto& li : pool.items)
            {
                const std::string what = lootName(li.content);
                got += (got.empty() ? "" : ", ") + what;
                giveOrMail(p->account, std::move(li.content), def.name + ": " + what);
            }
        }
        systemChat(*p, std::format("{} is slain! Your share: {}", def.name, got.empty() ? std::string("nothing this time") : got));
        m_events.emit(GameEvent::OnWorldBossKilled, {{"player", static_cast<double>(p->id)}, {"boss", def.id}});
        achieve(*p, "world_boss", def.id);
    }
    announce(std::format("{} has fallen! {} {} shared the spoils.", def.name, credited.size(), credited.size() == 1 ? "hero" : "heroes"));
    BQ_LOG_INFO("server", "world boss {} killed; {} credited", def.id, credited.size());
    // The frame goes, and the next rise is 4-6 hours off at another of its places.
    for (auto& [_, p] : m_players)
        if (p.worldBossShown == boss)
        {
            p.worldBossShown = 0;
            m_host.send(p.clientId, net::Channel::Control, net::encode(net::EncounterState{}), true);
        }
    const WorldBossDef& wb = *def.worldBoss;
    const double span = (wb.respawnMax - wb.respawnMin) * static_cast<double>(rollCount(0, 1000)) / 1000.0;
    st.riseAt = m_cfg.worldBossLoad ? m_now + 60.0 : m_now + (wb.respawnMin + span) * m_cfg.worldBossTimerScale;
    ++m_worldBossKills;
    st.place = st.places.empty() ? 0 : static_cast<int>(rollCount(0, static_cast<u32>(st.places.size() - 1)));
    st.warned = false;
    st.alive = 0;
    st.credit.clear();
    st.fighters.clear();
}

GameServer::WorldBossInfo GameServer::worldBossInfo(const std::string& id) const
{
    WorldBossInfo info;
    const auto it = m_worldBosses.find(id);
    if (it == m_worldBosses.end()) return info;
    const WorldBossState& st = it->second;
    info.alive = st.alive;
    info.places = st.places.size();
    if (!st.places.empty()) info.place = st.places[static_cast<size_t>(st.place)];
    info.riseIn = st.riseAt < 0.0 ? -1.0 : st.riseAt - m_now;
    info.credit = st.credit.size();
    info.fighters = st.fighters.size();
    if (const Combatant* c = st.alive ? combatantOf(st.alive) : nullptr) info.maxHealth = c->vitals.maxHealth;
    info.baseHealth = st.baseHealth;
    return info;
}

void GameServer::debugRiseWorldBoss(const std::string& id, double inSeconds)
{
    WorldBossState& st = m_worldBosses[id];
    if (st.alive) return;
    st.riseAt = m_now + inSeconds;
    st.warned = false;
    m_worldBossTickAt = 0.0;
}

bool GameServer::debugRiseWorldBossAt(const std::string& id, const glm::vec3& at)
{
    WorldBossState& st = m_worldBosses[id];
    if (st.alive) return false;
    st.placesFound = true;
    st.places = {at};
    st.place = 0;
    st.riseAt = m_now + 2.0;
    st.warned = true; // no "stirs" warning: it's right there
    m_worldBossTickAt = 0.0;
    return true;
}

void GameServer::debugHit(net::NetId src, net::NetId dst, double power, bool heal)
{
    HitSpec h;
    h.power = power;
    h.heal = heal;
    h.exact = !heal;
    h.canBlock = false;
    applyHit(src, dst, h);
}

} // namespace bq::sim
