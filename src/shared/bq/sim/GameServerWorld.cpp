// GameServer, Stage 3 world interaction: gathering nodes (deplete + regrow), loot chests (refill)
// and placeable props. All edits go through editVoxel, which sends a small BlockUpdate to clients
// that have the column (ADR-0013). See docs/ITEMS_AND_CRAFTING.md.
#include "bq/sim/GameServer.h"

#include "bq/persist/IoThread.h"

#include "bq/core/Log.h"
#include "bq/items/Crafting.h"
#include "bq/script/ScriptHost.h"
#include "bq/world/Water.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace bq::sim
{

namespace
{

constexpr float kGatherLeash = 1.5f; // metres the player may drift while gathering
constexpr float kPoiPropMargin = 2.0f;

u64 packCell(const glm::ivec3& c)
{
    return (static_cast<u64>(static_cast<u32>(c.x) & 0x1FFFFFu) << 42) | (static_cast<u64>(static_cast<u32>(c.y) & 0x1FFFFFu) << 21) |
        (static_cast<u64>(static_cast<u32>(c.z) & 0x1FFFFFu));
}

net::ActionResult fail(const net::PlayerAction& a, std::string msg) { return {a.requestId, false, std::move(msg)}; }
net::ActionResult done(const net::PlayerAction& a, std::string msg = {}) { return {a.requestId, true, std::move(msg)}; }

std::string toolName(const std::string& tool) { return tool == "pick" ? "a pickaxe" : tool == "axe" ? "an axe" :
                                                                                                      "a " + tool; }

} // namespace

u32 GameServer::rollCount(u32 min, u32 max)
{
    // splitmix64 (deterministic from the world seed; independent of the Lua RNG).
    u64 z = (m_rngState += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z ^= z >> 31;
    return max <= min ? min : min + static_cast<u32>(z % (max - min + 1));
}

bool GameServer::editVoxel(Realm& r, const glm::ivec3& cell, Voxel v)
{
    if (!r.world->setVoxel(cell.x, cell.y, cell.z, v)) return false;
    const ColumnCoord col{floorDiv(cell.x, kChunkSize), floorDiv(cell.z, kChunkSize)};
    const auto packet = net::encode(net::BlockUpdate{cell.x, cell.y, cell.z, v.bits});
    r.streamer->notifyEdit(col, packet, [this](u32 id, const net::Packet& pk)
    {
        m_host.send(id, net::Channel::Stream, pk, true);
    });
    if (r.water) r.water->touch(cell); // water next to it may flow in or drain (docs/WATER.md)
    return true;
}

void GameServer::tickWater(u64 tickIndex)
{
    const u64 every = std::max<u64>(1, m_cfg.host.tickRate / kWaterFlowHz);
    if (tickIndex % every != 0) return;
    for (auto& [_, r] : m_realms)
    {
        if (!r->water || r->water->pending() == 0) continue;
        Realm& realm = *r;
        const WaterFlow::Get get = [&realm](const glm::ivec3& c) -> std::optional<Voxel>
        {
            if (c.y < kWorldMinY || c.y >= kWorldMaxY) return Voxel::air();
            if (!realm.world->loaded({floorDiv(c.x, kChunkSize), floorDiv(c.z, kChunkSize)})) return std::nullopt;
            return realm.world->voxelAt(c.x, c.y, c.z);
        };
        const WaterFlow::Set set = [this, &realm](const glm::ivec3& c, Voxel v)
        { return editVoxel(realm, c, v); };
        realm.water->tick(get, set, kWaterFlowBudget);
    }
}

bool GameServer::debugSetVoxel(u32 realmId, const glm::ivec3& cell, Voxel v)
{
    const auto it = m_realms.find(realmId);
    return it != m_realms.end() && editVoxel(*it->second, cell, v);
}

std::string GameServer::rollLootInto(Player& p, const LootTable& table)
{
    const ItemDatabase& db = m_content.items;
    u32 totalWeight = 0;
    for (const auto& e : table.entries) totalWeight += e.weight;
    std::string got;
    if (table.goldMax > 0)
    { // Stage 6A
        const u32 gold = rollCount(table.goldMin, table.goldMax);
        if (gold > 0)
        {
            giveGold(p, gold, "loot");
            got = std::to_string(gold) + " gold";
        }
    }
    if (totalWeight == 0 || table.entries.empty()) return got;
    const u32 rolls = rollCount(table.rollsMin, table.rollsMax);
    for (u32 r = 0; r < rolls; ++r)
    {
        u32 pick = rollCount(0, totalWeight - 1);
        const LootEntry* e = &table.entries.front();
        for (const auto& cand : table.entries)
        {
            if (pick < cand.weight)
            {
                e = &cand;
                break;
            }
            pick -= cand.weight;
        }
        const u32 n = rollCount(e->min, e->max);
        const u32 left = p.inv.add({e->item, e->variant, n}, db);
        if (n > left) got += (got.empty() ? "" : ", ") + std::to_string(n - left) + " x " + db.displayName(e->item, e->variant);
    }
    return got;
}

LootPool GameServer::rollLootPool(const LootTable& table)
{
    LootPool pool;
    if (table.goldMax > 0) pool.gold = rollCount(table.goldMin, table.goldMax);
    u32 totalWeight = 0;
    for (const auto& e : table.entries) totalWeight += e.weight;
    if (totalWeight == 0 || table.entries.empty()) return pool;
    const u32 rolls = rollCount(table.rollsMin, table.rollsMax);
    for (u32 r = 0; r < rolls; ++r)
    {
        if (pool.items.size() >= net::kMaxLootItems) break;
        u32 pick = rollCount(0, totalWeight - 1);
        const LootEntry* e = &table.entries.front();
        for (const auto& cand : table.entries)
        {
            if (pick < cand.weight)
            {
                e = &cand;
                break;
            }
            pick -= cand.weight;
        }
        const u32 n = rollCount(e->min, e->max);
        if (n == 0) continue;
        pool.items.push_back({pool.nextId++, ItemStack{e->item, e->variant, n}});
    }
    return pool;
}

bool GameServer::inReach(const Player& p, const glm::ivec3& cell) const
{
    const glm::vec3 eye = p.sim.state.position + glm::vec3(0.0f, m_simCfg.params.eyeHeight, 0.0f);
    const glm::vec3 centre = glm::vec3(cell) + glm::vec3(0.5f);
    return glm::length(centre - eye) <= kReach + 0.87f; // + half the cell diagonal
}

void GameServer::cancelGather(Player& p, const std::string& why)
{
    if (!p.gather.active) return;
    p.gather.active = false;
    const auto& c = p.gather.cell;
    m_host.send(p.clientId, net::Channel::Control,
        net::encode(net::GatherProgress{c.x, c.y, c.z, 0.0f, 0.0f, net::GatherState::Cancelled, why}), true);
}

void GameServer::finishGather(Player& p)
{
    const ItemDatabase& db = m_content.items;
    auto& g = p.gather;
    g.active = false;
    const BlockDef& def = m_content.blockRegistry.def(g.node.material());
    if (!def.gather) return;
    const std::string tool = equippedTool(p.inv, db);
    std::string got;
    bool full = false;
    // Stage 10 perk: a skilled hand sometimes gets one more of the first drop it gets.
    bool bonus = rollPerk(m_content.skills.yieldChance(skillAbove(p, def.gather->skill, def.gather->minLevel)));
    for (const auto& d : def.gather->drops)
    {
        if (d.chance < 1.0f && static_cast<float>(rollCount(0, 9999)) / 10000.0f >= d.chance) continue;
        std::map<std::string, double> values{{"count", static_cast<double>(rollCount(d.min, d.max))}};
        if (m_scripts)
        {
            const script::ScriptTable ctx{{"player", static_cast<double>(p.id)}, {"item", d.item}, {"node", def.name}, {"tool", tool}};
            for (const GearInstance* gi : p.inv.equipped())
            {
                if (const GearDef* gd = db.gear(gi->gear); gd && !gd->script.empty()) m_scripts->callHook(gd->script, "onGather", ctx, values);
                for (const auto& a : gi->affixes)
                    if (const AffixDef* ad = db.affix(a); ad && !ad->script.empty()) m_scripts->callHook(ad->script, "onGather", ctx, values);
            }
        }
        u32 count = static_cast<u32>(std::clamp(std::lround(values["count"]), 0l, 64l));
        if (count == 0) continue;
        if (bonus && count < 64) ++count, bonus = false;
        const u32 left = p.inv.add({d.item, {}, count}, db);
        full |= left > 0;
        if (count > left) got += (got.empty() ? "+" : ", +") + std::to_string(count - left) + " " + db.displayName(d.item);
        m_events.emit(GameEvent::OnItemGathered, {{"player", static_cast<double>(p.id)}, {"item", d.item}, {"count", static_cast<double>(count - left)}, {"node", def.name}, {"x", static_cast<double>(g.cell.x)}, {"y", static_cast<double>(g.cell.y)}, {"z", static_cast<double>(g.cell.z)}});
        questProgress(p, ObjectiveKind::Gather, d.item, count - left);
        achieve(p, "gather", d.item, {}, count - left);
    }
    awardSkill(p, def.gather->skill, def.gather->xp, def.gather->minLevel); // Stage 10 (docs/SKILLS.md)
    const auto depletedId = m_content.blockRegistry.find(def.gather->depleted);
    const Voxel depleted = depletedId && *depletedId != 0 ? Voxel::make(*depletedId) : Voxel::air();
    Realm& realm = realmOf(p);
    // Stage 10 (docs/SKILLS.md#shared-nodes): the first harvest leaves the node standing for
    // everyone else for a while; a Timer turns it into its depleted block, and then it regrows.
    const float shared = def.gather->sharedSeconds >= 0.0f ? def.gather->sharedSeconds : m_content.config.gathering.sharedSeconds;
    if (shared > 0.0f)
    {
        auto& sn = realm.shared[packCell(g.cell)];
        if (sn.node != g.node || m_now >= sn.expires) // first pull (or what was there before is gone)
        {
            sn = {g.node, m_now + shared * m_cfg.timerScale, {}};
            realm.timers.push_back({g.cell, g.node, depleted, sn.expires});
            if (realm.overworld()) m_timersDirty = true;
        }
        sn.harvested.push_back(p.account);
    }
    else
    {
        editVoxel(realm, g.cell, depleted);
        if (def.gather->regrowSeconds > 0.0f) realm.timers.push_back({g.cell, depleted, g.node, m_now + def.gather->regrowSeconds * m_cfg.timerScale});
    }
    if (full) got += (got.empty() ? "" : " - ") + std::string("bag full");
    const auto& c = g.cell;
    m_host.send(p.clientId, net::Channel::Control,
        net::encode(net::GatherProgress{c.x, c.y, c.z, 1.0f, static_cast<f32>(g.duration), net::GatherState::Done, got}), true);
}

bool GameServer::sinkableTerrain(const Realm& r, const glm::ivec3& cell) const
{
    const BlockRegistry& blocks = m_content.blockRegistry;
    const Voxel v = r.world->voxelAt(cell.x, cell.y, cell.z);
    if (v.isEmpty() || v.shape() == VoxelShape::Full) return false;
    const BlockDef& def = blocks.def(v.material());
    if (def.replaceable || def.gather || def.loot || r.props.contains(packCell(cell))) return false;
    const Voxel below = r.world->voxelAt(cell.x, cell.y - 1, cell.z);
    return !below.isEmpty() && below.shape() == VoxelShape::Full && blocks.opaqueCube(below.material());
}

// Dev play tests (--spawn-stations): a workbench, forge, runeforge, campfire, alchemy table and
// mailbox 3 m north of the player
// (the way a new client faces). World blocks, not props: nobody owns or can pick them up.
void GameServer::placeStarterStations(Player& p)
{
    const BlockRegistry& blocks = m_content.blockRegistry;
    const glm::vec3 pos = p.sim.state.position;
    Realm& realm = realmOf(p);
    static const char* kStations[] = {"workbench", "forge", "runeforge", "campfire", "alchemy_table", "mailbox"};
    u32 placed = 0;
    for (int i = 0; i < static_cast<int>(std::size(kStations)); ++i)
    {
        const auto id = blocks.find(kStations[i]);
        if (!id || nearStation(p, kStations[i])) continue;
        const i32 x = floorToInt(pos.x) + (i - 2) * 2, z = floorToInt(pos.z) - 3;
        // Highest solid, non-plant block in a band around the player's height.
        for (i32 y = floorToInt(pos.y) + 4; y >= floorToInt(pos.y) - 8; --y)
        {
            const Voxel v = realm.world->voxelAt(x, y, z);
            if (v.isEmpty() || blocks.def(v.material()).replaceable) continue;
            const glm::ivec3 cell = sinkableTerrain(realm, {x, y, z}) ? glm::ivec3{x, y, z} : glm::ivec3{x, y + 1, z};
            if (editVoxel(realm, cell, Voxel::make(*id))) ++placed;
            break;
        }
    }
    // Testing gear chest beside the stations, pre-stocked with weapons, shields and armor.
    if (const auto chestId = blocks.find("chest"))
    {
        const i32 cx = floorToInt(pos.x) + (static_cast<int>(std::size(kStations)) - 2) * 2;
        const i32 cz = floorToInt(pos.z) - 3;
        for (i32 y = floorToInt(pos.y) + 4; y >= floorToInt(pos.y) - 8; --y)
        {
            const Voxel v = realm.world->voxelAt(cx, y, cz);
            if (v.isEmpty() || blocks.def(v.material()).replaceable) continue;
            const glm::ivec3 cell = sinkableTerrain(realm, {cx, y, cz}) ? glm::ivec3{cx, y, cz} : glm::ivec3{cx, y + 1, cz};
            if (editVoxel(realm, cell, Voxel::make(*chestId)))
            {
                LootPool pool;
                auto addGear = [&](const char* id, std::vector<GearPartInstance> parts)
                {
                    if (pool.items.size() >= net::kMaxLootItems) return;
                    GearInstance g;
                    g.uid = m_nextGearUid++;
                    g.gear = id;
                    g.parts = std::move(parts);
                    pool.items.push_back({pool.nextId++, std::move(g)});
                };
                // Weapons
                addGear("sword", {{"blade", "blade", "copper"}, {"hilt", "hilt", "oak"}, {"guard", "guard", "copper"}});
                addGear("sword", {{"blade", "blade", "iron"}, {"hilt", "hilt", "oak"}, {"guard", "guard", "iron"}});
                addGear("sword", {{"blade", "blade", "steel"}, {"hilt", "hilt", "oak"}, {"guard", "guard", "steel"}});
                addGear("sword", {{"blade", "blade", "gravesteel"}, {"hilt", "hilt", "oak"}, {"guard", "guard", "gravesteel"}});
                addGear("dagger", {{"blade", "dagger_blade", "iron"}, {"hilt", "hilt", "oak"}});
                addGear("dagger", {{"blade", "dagger_blade", "steel"}, {"hilt", "hilt", "oak"}});
                addGear("dagger", {{"blade", "dagger_blade", "gravesteel"}, {"hilt", "hilt", "oak"}});
                addGear("bow", {{"limbs", "bow_limbs", "oak"}, {"string", "bowstring", "linen"}});
                addGear("bow", {{"limbs", "bow_limbs", "pine"}, {"string", "bowstring", "linen"}});
                addGear("staff", {{"shaft", "staff_shaft", "oak"}, {"focus", "focus_gem", "ruby"}});
                addGear("staff", {{"shaft", "staff_shaft", "pine"}, {"focus", "focus_gem", "sapphire"}});
                addGear("staff", {{"shaft", "staff_shaft", "oak"}, {"focus", "focus_gem", "amethyst"}});
                addGear("wardens_edge", {{"blade", "warden_blade", "warden"}, {"hilt", "hilt", "oak"}, {"guard", "guard", "steel"}});
                addGear("axe", {{"head", "axe_head", "iron"}, {"haft", "haft", "oak"}});
                addGear("axe", {{"head", "axe_head", "steel"}, {"haft", "haft", "pine"}});
                // Shields & armor
                addGear("shield", {{"face", "shield_face", "oak"}, {"rim", "rim", "iron"}});
                addGear("shield", {{"face", "shield_face", "iron"}, {"rim", "rim", "steel"}});
                addGear("shield", {{"face", "shield_face", "steel"}, {"rim", "rim", "gravesteel"}});
                addGear("helm", {{"shell", "helm_shell", "leather"}});
                addGear("helm", {{"shell", "helm_shell", "iron"}, {"lining", "lining", "leather"}});
                addGear("helm", {{"shell", "helm_shell", "steel"}, {"lining", "lining", "linen"}});
                addGear("chestplate", {{"plate", "chest_plate", "leather"}});
                addGear("chestplate", {{"plate", "chest_plate", "iron"}});
                addGear("chestplate", {{"plate", "chest_plate", "steel"}, {"lining", "lining", "leather"}});
                addGear("greaves", {{"guards", "leg_guards", "leather"}});
                addGear("greaves", {{"guards", "leg_guards", "iron"}});
                addGear("greaves", {{"guards", "leg_guards", "steel"}});
                addGear("boots", {{"soles", "boot_soles", "leather"}});
                addGear("boots", {{"soles", "boot_soles", "wolf_leather"}});
                addGear("boots", {{"soles", "boot_soles", "steel"}, {"lining", "lining", "leather"}});
                realm.blockLoot[packCell(cell)] = Realm::BlockLoot{cell, std::move(pool)};
                ++placed;
            }
            break;
        }
    }
    if (placed > 0)
    {
        message(p, "Play test: a workbench, forge, runeforge, campfire, alchemy table, mailbox and gear chest are just ahead of you");
        BQ_LOG_INFO("server", "{}: placed {} play-test stations", p.name, placed);
    }
}

void GameServer::tickWorldGameplay(double now)
{
    for (auto& [_, p] : m_players)
        if (p.stationsPending && p.settled)
        {
            p.stationsPending = false;
            placeStarterStations(p);
        }
    for (auto& [_, p] : m_players)
    {
        auto& g = p.gather;
        if (!g.active) continue;
        if (realmOf(p).world->voxelAt(g.cell.x, g.cell.y, g.cell.z) != g.node) cancelGather(p, "It's gone");
        else if (glm::length(p.sim.state.position - g.from) > kGatherLeash) cancelGather(p, "Moved away");
        else if (now - g.start >= g.duration) finishGather(p);
    }
    // Regrow nodes / refill chests whose time has come (if nothing else changed the cell).
    for (auto& [_, r] : m_realms)
    {
        auto& timers = r->timers;
        for (size_t i = 0; i < timers.size();)
        {
            Timer& t = timers[i];
            if (now < t.at)
            {
                ++i;
                continue;
            }
            const ColumnCoord col{floorDiv(t.cell.x, kChunkSize), floorDiv(t.cell.z, kChunkSize)};
            // A node regrows over its depleted block, or over water that flowed into its hole
            // (which then drains); never over a source or anything a player put there.
            const Voxel here = r->world->loaded(col) ? r->world->voxelAt(t.cell.x, t.cell.y, t.cell.z) : Voxel::air();
            const bool spill = m_content.blockRegistry.liquid(here) && !water::isSource(here);
            // Something solid coming back (a gate closing, a node regrowing) waits for whoever
            // stands in the cell to step out.
            if (r->world->loaded(col) && (here == t.from || spill) && m_content.blockRegistry.solid(t.to.material()) &&
                cellOccupied(r->id, t.cell))
            {
                t.at = now + 0.5;
                ++i;
                continue;
            }
            if (r->world->loaded(col) && (here == t.from || spill)) editVoxel(*r, t.cell, t.to);
            // A shared node running out (node -> its depleted block) starts to regrow now.
            const Timer done = t;
            timers[i] = timers.back();
            timers.pop_back();
            if (const auto& from = m_content.blockRegistry.def(done.from.material()); from.gather && !done.from.isEmpty())
            {
                const auto dep = m_content.blockRegistry.find(from.gather->depleted);
                const Voxel depleted = dep && *dep != 0 ? Voxel::make(*dep) : Voxel::air();
                if (done.to == depleted)
                {
                    r->shared.erase(packCell(done.cell));
                    if (from.gather->regrowSeconds > 0.0f) timers.push_back({done.cell, depleted, done.from, now + from.gather->regrowSeconds * m_cfg.timerScale});
                }
            }
        }
    }
}

bool GameServer::cellOccupied(u32 realm, const glm::ivec3& cell) const
{
    constexpr float kRadius = 0.35f, kHeight = 1.8f; // about a player's capsule
    for (auto [e, c] : m_reg.view<Combatant>().each())
    {
        if (c.realm != realm || !c.alive()) continue;
        const glm::vec3 p = c.position;
        if (p.x + kRadius > static_cast<float>(cell.x) && p.x - kRadius < static_cast<float>(cell.x + 1) && p.z + kRadius > static_cast<float>(cell.z) &&
            p.z - kRadius < static_cast<float>(cell.z + 1) && p.y < static_cast<float>(cell.y + 1) && p.y + kHeight > static_cast<float>(cell.y))
            return true;
    }
    return false;
}

net::ActionResult GameServer::runWorldAction(Player& p, const net::PlayerAction& a)
{
    const ItemDatabase& db = m_content.items;
    const BlockRegistry& blocks = m_content.blockRegistry;
    const glm::ivec3 cell{a.intAt(0), a.intAt(1), a.intAt(2)};
    Realm& realm = realmOf(p);
    ServerWorld& world = *realm.world;

    switch (a.kind)
    {
        case net::ActionKind::GatherStart:
        {
            if (p.gather.active) cancelGather(p, {});
            if (mountOf(p.id)) return fail(a, "You can't gather while riding"); // Stage 15
            if (!inReach(p, cell)) return fail(a, "Too far away");
            const Voxel v = world.voxelAt(cell.x, cell.y, cell.z);
            const BlockDef& def = blocks.def(v.material());
            if (v.isEmpty() || !def.gather) return fail(a, "Nothing to gather there");
            const std::string tool = equippedTool(p.inv, db);
            const bool rightTool = !def.gather->tool.empty() && tool == def.gather->tool;
            if (def.gather->toolRequired && !rightTool) return fail(a, "Needs " + toolName(def.gather->tool));
            if (auto it = realm.shared.find(packCell(cell)); it != realm.shared.end()) // Stage 10 (docs/SKILLS.md#shared-nodes)
            {
                if (it->second.node != v || m_now >= it->second.expires)
                    realm.shared.erase(it); // stale: the block changed since
                else if (std::find(it->second.harvested.begin(), it->second.harvested.end(), p.account) != it->second.harvested.end())
                    return fail(a, "You already harvested this; it is left for others");
            }
            if (auto e = skillGate(p, def.gather->skill, def.gather->minLevel); !e.empty()) return fail(a, e); // Stage 10 (docs/SKILLS.md)
            const double speed = std::max(0.1, p.stats.contains("gather_speed") ? p.stats.at("gather_speed") : 1.0);
            const double skilled = 1.0 - m_content.skills.speedBonus(skillAbove(p, def.gather->skill, def.gather->minLevel));
            std::map<std::string, double> values{{"seconds", def.gather->seconds / speed * (rightTool ? 0.5 : 1.0) * skilled}};
            if (m_scripts)
            {
                const script::ScriptTable ctx{{"player", static_cast<double>(p.id)}, {"item", def.gather->drops.front().item}, {"node", def.name}, {"tool", tool}};
                for (const GearInstance* gi : p.inv.equipped())
                {
                    if (const GearDef* gd = db.gear(gi->gear); gd && !gd->script.empty()) m_scripts->callHook(gd->script, "gatherTime", ctx, values);
                    for (const auto& af : gi->affixes)
                        if (const AffixDef* ad = db.affix(af); ad && !ad->script.empty()) m_scripts->callHook(ad->script, "gatherTime", ctx, values);
                }
            }
            auto& g = p.gather;
            g.active = true;
            g.cell = cell;
            g.node = v;
            g.from = p.sim.state.position;
            g.start = m_now;
            g.duration = std::clamp(values["seconds"], 0.2, 60.0);
            m_host.send(p.clientId, net::Channel::Control,
                net::encode(net::GatherProgress{cell.x, cell.y, cell.z, 0.0f, static_cast<f32>(g.duration), net::GatherState::Active, {}}), true);
            return done(a);
        }
        case net::ActionKind::GatherStop:
            cancelGather(p, {});
            return done(a);
        case net::ActionKind::UseBlock:
        {
            if (!inReach(p, cell)) return fail(a, "Too far away");
            const Voxel v = world.voxelAt(cell.x, cell.y, cell.z);
            const BlockDef& def = blocks.def(v.material());
            if (!v.isEmpty() && def.toggle)
            { // a gate or door: swap it (and its paired half, for two-cell doors), and set any revert timer
                struct ToggleTarget
                {
                    glm::ivec3 cell;
                    Voxel from;
                    Voxel to;
                    float revertSeconds = 0.0f;
                };
                auto makeTarget = [&](glm::ivec3 c, const Voxel& fv, const BlockDef& fd) -> std::optional<ToggleTarget>
                {
                    if (fv.isEmpty() || !fd.toggle) return std::nullopt;
                    const auto toId = blocks.find(fd.toggle->to);
                    if (!toId) return std::nullopt;
                    return ToggleTarget{c, fv, Voxel::make(*toId, fv.shape(), fv.height(), fv.orientation()), fd.toggle->revertSeconds};
                };
                auto primary = makeTarget(cell, v, def);
                if (!primary) return fail(a, "Nothing to use there");
                std::vector<ToggleTarget> targets{*primary};
                const int pairDy = (def.name == "door" || def.name == "door_open") ? 1 :
                    (def.name == "door_top" || def.name == "door_top_open")        ? -1 :
                                                                                     0;
                if (pairDy != 0)
                {
                    const glm::ivec3 otherCell = cell + glm::ivec3(0, pairDy, 0);
                    const Voxel ov = world.voxelAt(otherCell.x, otherCell.y, otherCell.z);
                    const BlockDef& odef = blocks.def(ov.material());
                    const bool matches = pairDy > 0 ? (odef.name == "door_top" || odef.name == "door_top_open") :
                                                      (odef.name == "door" || odef.name == "door_open");
                    if (matches)
                        if (auto paired = makeTarget(otherCell, ov, odef)) targets.push_back(*paired);
                }
                for (const auto& t : targets)
                    if (blocks.solid(t.to.material()) && cellOccupied(realm.id, t.cell)) return fail(a, "Someone is in the way");
                for (const auto& t : targets)
                {
                    std::erase_if(realm.timers, [&](const Timer& tm)
                    { return tm.cell == t.cell; }); // an older revert
                    editVoxel(realm, t.cell, t.to);
                    if (t.revertSeconds > 0.0f) realm.timers.push_back({t.cell, t.to, t.from, m_now + t.revertSeconds * m_cfg.timerScale});
                }
                return done(a);
            }
            if (v.isEmpty() || !def.loot) return fail(a, "Nothing to use there");
            const LootTable* table = db.lootTable(def.loot->table);
            if (!table) return fail(a, "Empty");
            const u64 key = packCell(cell);
            auto it = realm.blockLoot.find(key);
            if (it == realm.blockLoot.end())
                it = realm.blockLoot.emplace(key, Realm::BlockLoot{cell, rollLootPool(*table)}).first;
            auto& bl = it->second;
            if (bl.pool.empty())
            {
                finishLootBlock(realm, cell);
                return done(a, "The chest is empty");
            }
            const bool autoLoot = a.intAt(3, 1) != 0;
            if (autoLoot)
            {
                std::string got;
                bool anyFull = false;
                takeAllFromPool(p, bl.pool, got, anyFull);
                if (bl.pool.empty())
                {
                    finishLootBlock(realm, cell);
                    refreshLootWatchers(realm.id, net::LootSource::Block, 0, cell);
                    return done(a, got.empty() ? "The chest is empty" : "Looted: " + got);
                }
                p.openLoot = {net::LootSource::Block, 0, cell};
                refreshLootWatchers(realm.id, net::LootSource::Block, 0, cell);
                return done(a, got.empty() ? "Bag is full" : "Looted: " + got + " (bag full)");
            }
            p.openLoot = {net::LootSource::Block, 0, cell};
            sendLootState(p);
            return done(a);
        }
        case net::ActionKind::PlaceProp:
        {
            const int slot = a.intAt(0, -1);
            const glm::ivec3 cellArg{a.intAt(1), a.intAt(2), a.intAt(3)};
            const auto* st = Inventory::isBag(slot) ? std::get_if<ItemStack>(&p.inv.at(slot)) : nullptr;
            const StackItemDef* item = st ? db.item(st->item) : nullptr;
            if (!item || item->category != ItemCategory::Prop) return fail(a, "Select a placeable item");
            const auto blockId = blocks.find(item->placeBlock);
            if (!blockId) return fail(a, "Can't place that");
            if (p.props >= kMaxProps) return fail(a, "You can have at most " + std::to_string(kMaxProps) + " props placed");
            // Gentle terrain is mostly partial-height blocks: the prop takes the partial's place,
            // standing on the full block beneath it.
            glm::ivec3 at = cellArg;
            if (sinkableTerrain(realm, {at.x, at.y - 1, at.z})) at.y -= 1;
            if (!inReach(p, at)) return fail(a, "Too far away");
            const Voxel there = sinkableTerrain(realm, at) ? Voxel::air() : world.voxelAt(at.x, at.y, at.z);
            if (blocks.liquid(there)) return fail(a, "Can't place that in " + blocks.def(there.material()).name);
            if (!there.isEmpty() && !blocks.def(there.material()).replaceable) return fail(a, "Something is in the way");
            const Voxel replaced = world.voxelAt(at.x, at.y, at.z);
            const Voxel below = world.voxelAt(at.x, at.y - 1, at.z);
            if (below.isEmpty() || below.shape() != VoxelShape::Full || !blocks.opaqueCube(below.material())) return fail(a, "Needs flat, solid ground");
            if (!realm.overworld()) return fail(a, "Props can't be placed here");
            for (const auto& ps : m_generator->placer().placementsTouching(at.x - 4, at.z - 4, at.x + 4, at.z + 4))
                if (ps.distanceToFootprint(static_cast<float>(at.x) + 0.5f, static_cast<float>(at.z) + 0.5f) < kPoiPropMargin)
                    return fail(a, "Not inside a point of interest");
            if (blocks.solid(*blockId))
                for (const auto& [_, other] : m_players)
                {
                    if (other.realm != p.realm) continue;
                    const glm::vec3 q = other.sim.state.position;
                    if (std::abs(q.x - (static_cast<float>(at.x) + 0.5f)) < 0.8f && std::abs(q.z - (static_cast<float>(at.z) + 0.5f)) < 0.8f &&
                        q.y < static_cast<float>(at.y) + 1.0f && q.y + m_simCfg.params.height > static_cast<float>(at.y))
                        return fail(a, "Someone is standing there");
                }
            const std::string itemId = item->id;
            if (!p.inv.take(itemId, {}, 1) || !editVoxel(realm, at, Voxel::make(*blockId))) return fail(a, "Can't place that");
            realm.props[packCell(at)] = {p.name, itemId, replaced, at};
            ++p.props;
            return done(a, "Placed " + item->name);
        }
        case net::ActionKind::PickupProp:
        {
            auto it = realm.props.find(packCell(cell));
            if (it == realm.props.end()) return fail(a, "Not a prop");
            if (it->second.owner != p.name) return fail(a, "That belongs to " + it->second.owner);
            if (!inReach(p, cell)) return fail(a, "Too far away");
            const std::string itemId = it->second.item;
            const Voxel restore = it->second.replaced;
            if (p.inv.add({itemId, {}, 1}, db) > 0) return fail(a, "Bag full");
            editVoxel(realm, cell, restore); // the terrain (or plant) it stood in
            realm.props.erase(it);
            if (p.props > 0) --p.props;
            return done(a, "Picked up " + db.displayName(itemId));
        }
        default: break;
    }
    return fail(a, "unknown action");
}

// ---- corpse and chest loot dialog (v22) --------------------------------------------------------

void GameServer::finishLootBlock(Realm& realm, const glm::ivec3& cell)
{
    realm.blockLoot.erase(packCell(cell));
    const Voxel v = realm.world->voxelAt(cell.x, cell.y, cell.z);
    const BlockDef& def = m_content.blockRegistry.def(v.material());
    if (v.isEmpty() || !def.loot) return;
    const auto opened = m_content.blockRegistry.find(def.loot->opened);
    const Voxel openedV = Voxel::make(opened ? *opened : 0, v.shape(), v.height(), v.orientation());
    editVoxel(realm, cell, openedV);
    realm.timers.push_back({cell, openedV, v, m_now + def.loot->refillSeconds * m_cfg.timerScale});
}

bool GameServer::takeLootFromPool(Player& p, LootPool& pool, u32 itemId, std::string& gotOut, std::string& errOut)
{
    const ItemDatabase& db = m_content.items;
    if (itemId == 0)
    {
        if (pool.gold == 0)
        {
            errOut = "No gold left";
            return false;
        }
        giveGold(p, pool.gold, "loot");
        gotOut = std::to_string(pool.gold) + " gold";
        pool.gold = 0;
        return true;
    }
    auto it = std::find_if(pool.items.begin(), pool.items.end(), [itemId](const net::LootItem& li)
    { return li.id == itemId; });
    if (it == pool.items.end())
    {
        errOut = "Already looted";
        return false;
    }
    if (auto* st = std::get_if<ItemStack>(&it->content))
    {
        const u32 n = st->count;
        const u32 left = p.inv.add(*st, db);
        if (left == n)
        {
            errOut = "Bag is full";
            return false;
        }
        gotOut = std::to_string(n - left) + " x " + db.displayName(st->item, st->variant);
        if (left == 0) pool.items.erase(it);
        else st->count = left;
        return true;
    }
    if (const auto* g = std::get_if<GearInstance>(&it->content))
    {
        if (!p.inv.addGear(*g))
        {
            errOut = "Bag is full";
            return false;
        }
        const GearDef* gd = db.gear(g->gear);
        gotOut = gd ? gd->name : g->gear;
        pool.items.erase(it);
        return true;
    }
    errOut = "Nothing there";
    return false;
}

void GameServer::takeAllFromPool(Player& p, LootPool& pool, std::string& gotOut, bool& anyFull)
{
    gotOut.clear();
    anyFull = false;
    if (pool.gold > 0)
    {
        std::string g, err;
        if (takeLootFromPool(p, pool, 0, g, err)) gotOut = g;
    }
    for (size_t i = 0; i < pool.items.size();)
    {
        const u32 id = pool.items[i].id;
        const size_t before = pool.items.size();
        std::string g, err;
        if (takeLootFromPool(p, pool, id, g, err))
        {
            if (!g.empty()) gotOut += (gotOut.empty() ? "" : ", ") + g;
            if (pool.items.size() == before)
            { // partial stack left: bag filled up
                anyFull = true;
                ++i;
            }
        }
        else
        {
            anyFull = true;
            ++i;
        }
    }
}

std::string GameServer::canLootCorpse(const Player& p, const Combatant& c, const Creature& cr)
{
    if (c.alive()) return "It is still alive";
    if (c.realm != p.realm) return "Not here";
    if (glm::length(p.sim.state.position - c.position) > kReach + 1.5f) return "Too far away";
    if (!cr.personal.empty()) // Stage 15: a Personal-mode party's kill: each loots their own pool
    {
        const auto it = cr.personal.find(p.id);
        return it != cr.personal.end() && !it->second.empty() ? std::string() : std::string("Nothing here for you");
    }
    if (cr.lootOwner != 0 && cr.lootOwner != p.id)
    {
        const Player* owner = playerByEntity(cr.lootOwner);
        const bool sameParty = p.party != 0 && owner && owner->party == p.party;
        if (owner && !sameParty) return "Someone else's kill";
        // Stage 15: in Group mode only the designated looter loots (lootOwner is them).
        if (const Party* party = owner ? partyOf(*owner) : nullptr; party && party->lootMode == net::LootMode::Group)
            return owner->name + " loots for the group";
    }
    return {};
}

void GameServer::sendLootState(Player& p)
{
    net::LootState msg;
    if (p.openLoot.source == net::LootSource::Creature)
    {
        const Combatant* c = combatantOf(p.openLoot.entity);
        Creature* cr = m_reg.try_get<Creature>(entityOf(p.openLoot.entity));
        const LootPool* pool = cr ? corpsePool(p, *cr) : nullptr;
        if (c && cr && !c->alive() && pool && !pool->empty())
        {
            msg.source = net::LootSource::Creature;
            msg.entity = p.openLoot.entity;
            msg.title = cr->def ? cr->def->name : "Corpse";
            msg.gold = pool->gold;
            msg.items = pool->items;
        }
        else p.openLoot = {};
    }
    else if (p.openLoot.source == net::LootSource::Block)
    {
        auto& r = realmOf(p);
        const Voxel v = r.world->voxelAt(p.openLoot.cell.x, p.openLoot.cell.y, p.openLoot.cell.z);
        const BlockDef& def = m_content.blockRegistry.def(v.material());
        const auto it = r.blockLoot.find(packCell(p.openLoot.cell));
        if (!v.isEmpty() && def.loot && it != r.blockLoot.end() && !it->second.pool.empty())
        {
            msg.source = net::LootSource::Block;
            msg.x = p.openLoot.cell.x;
            msg.y = p.openLoot.cell.y;
            msg.z = p.openLoot.cell.z;
            msg.title = def.name;
            if (!msg.title.empty()) msg.title[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(msg.title[0])));
            msg.gold = it->second.pool.gold;
            msg.items = it->second.pool.items;
        }
        else p.openLoot = {};
    }
    m_host.send(p.clientId, net::Channel::Control, net::encode(msg), true);
}

void GameServer::refreshLootWatchers(u32 realmId, net::LootSource source, net::NetId entity, const glm::ivec3& cell)
{
    for (auto& [_, p] : m_players)
    {
        if (p.realm != realmId || p.openLoot.source != source) continue;
        if (source == net::LootSource::Creature && p.openLoot.entity != entity) continue;
        if (source == net::LootSource::Block && p.openLoot.cell != cell) continue;
        sendLootState(p);
    }
}

net::ActionResult GameServer::runLootAction(Player& p, const net::PlayerAction& a)
{
    switch (a.kind)
    {
        case net::ActionKind::LootClose:
            p.openLoot = {};
            sendLootState(p);
            return done(a);
        case net::ActionKind::LootCreature:
        {
            const auto id = static_cast<net::NetId>(a.intAt(0));
            const bool autoLoot = a.intAt(1, 1) != 0;
            Combatant* c = combatantOf(id);
            Creature* cr = m_reg.try_get<Creature>(entityOf(id));
            if (!c || !cr) return fail(a, "No corpse there");
            if (const std::string why = canLootCorpse(p, *c, *cr); !why.empty()) return fail(a, why);
            LootPool* pool = corpsePool(p, *cr);
            if (!pool || pool->empty()) return fail(a, "Nothing to loot");
            p.lootPoseUntil = m_now + kLootPoseSeconds;
            if (autoLoot)
            {
                std::string got;
                bool anyFull = false;
                takeAllFromPool(p, *pool, got, anyFull);
                if (cr->lootEmpty())
                {
                    cr->lootedAt = m_now;
                    refreshLootWatchers(p.realm, net::LootSource::Creature, id, {});
                    return done(a, got.empty() ? "Nothing to loot" : "Looted: " + got);
                }
                p.openLoot = {net::LootSource::Creature, id, {}};
                refreshLootWatchers(p.realm, net::LootSource::Creature, id, {});
                return done(a, got.empty() ? "Bag is full" : "Looted: " + got + " (bag full)");
            }
            p.openLoot = {net::LootSource::Creature, id, {}};
            sendLootState(p);
            return done(a);
        }
        case net::ActionKind::LootTake:
        case net::ActionKind::LootAll:
        {
            if (p.openLoot.empty()) return fail(a, "Nothing open to loot");
            LootPool* pool = nullptr;
            Combatant* c = nullptr;
            Creature* cr = nullptr;
            Realm& realm = realmOf(p);
            if (p.openLoot.source == net::LootSource::Creature)
            {
                c = combatantOf(p.openLoot.entity);
                cr = m_reg.try_get<Creature>(entityOf(p.openLoot.entity));
                if (!c || !cr)
                {
                    p.openLoot = {};
                    sendLootState(p);
                    return fail(a, "Corpse is gone");
                }
                if (const std::string why = canLootCorpse(p, *c, *cr); !why.empty()) return fail(a, why);
                pool = corpsePool(p, *cr);
            }
            else if (p.openLoot.source == net::LootSource::Block)
            {
                if (!inReach(p, p.openLoot.cell)) return fail(a, "Too far away");
                const auto it = realm.blockLoot.find(packCell(p.openLoot.cell));
                if (it == realm.blockLoot.end())
                {
                    p.openLoot = {};
                    sendLootState(p);
                    return fail(a, "Nothing left");
                }
                pool = &it->second.pool;
            }
            if (!pool || pool->empty())
            {
                p.openLoot = {};
                sendLootState(p);
                return fail(a, "Nothing left");
            }
            std::string got;
            if (a.kind == net::ActionKind::LootTake)
            {
                std::string err;
                if (!takeLootFromPool(p, *pool, static_cast<u32>(a.intAt(0, -1)), got, err)) return fail(a, err);
            }
            else
            {
                bool anyFull = false;
                takeAllFromPool(p, *pool, got, anyFull);
                if (got.empty() && anyFull) return fail(a, "Bag is full");
            }
            const auto src = p.openLoot.source;
            const auto ent = p.openLoot.entity;
            const auto cell = p.openLoot.cell;
            if (pool->empty())
            {
                if (src == net::LootSource::Creature && cr && cr->lootEmpty()) cr->lootedAt = m_now;
                else if (src == net::LootSource::Block) finishLootBlock(realm, cell);
            }
            refreshLootWatchers(p.realm, src, ent, cell);
            return done(a, got.empty() ? "Nothing left" : "Looted: " + got);
        }
        default: break;
    }
    return fail(a, "unknown loot action");
}

// ---- persistence (docs/PERSISTENCE.md) --------------------------------------------------------

void GameServer::loadWorld()
{
    if (!m_io || !m_dbRead) return;
    Realm& r = *m_realms.at(kOverworld);
    r.world->setSavedColumns(persist::region::loadAll(m_cfg.dataDir / "regions"));
    std::vector<persist::SavedTimer> timers;
    std::vector<persist::SavedProp> props;
    persist::store::loadWorldState(*m_dbRead, timers, props);
    for (const auto& t : timers) r.timers.push_back({{t.x, t.y, t.z}, Voxel{t.from}, Voxel{t.to}, t.remaining * m_cfg.timerScale});
    for (const auto& p : props)
    {
        const glm::ivec3 cell{p.x, p.y, p.z};
        r.props[packCell(cell)] = {p.owner, p.item, Voxel{p.replaced}, cell};
    }
    m_timersRelative = !r.timers.empty();
}

void GameServer::flushWorld()
{
    if (!m_io) return;
    Realm& r = *m_realms.at(kOverworld);
    const bool all = !m_worldSavedOnce;
    auto columns = r.world->takeDirtyColumns(all);
    if (columns.empty() && !all && !m_timersDirty) return;
    m_worldSavedOnce = true;
    m_timersDirty = false;
    // Timers and props change together with voxel edits, so they ride along with them (and a
    // shared node's expiry, which starts without one, sets m_timersDirty).
    std::vector<persist::SavedTimer> timers;
    for (const auto& t : r.timers)
        timers.push_back({t.cell.x, t.cell.y, t.cell.z, t.from.bits, t.to.bits, std::max(0.0, t.at - m_now) / std::max(1e-6, m_cfg.timerScale)});
    std::vector<persist::SavedProp> props;
    for (const auto& [_, p] : r.props) props.push_back({p.cell.x, p.cell.y, p.cell.z, p.owner, p.item, p.replaced.bits});
    const auto dir = m_cfg.dataDir / "regions";
    m_io->post([dir, columns = std::move(columns), timers = std::move(timers), props = std::move(props)](persist::Database& db) mutable
    {
        if (!columns.empty() && !persist::region::update(dir, std::move(columns))) BQ_LOG_ERROR("world", "saving region files failed");
        if (!persist::store::saveWorldState(db, timers, props)) BQ_LOG_ERROR("world", "saving world timers / props failed");
    });
}

} // namespace bq::sim
