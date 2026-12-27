// The world map window (Stage 10; docs/WORLD_MAP_AND_TRAVEL.md#the-world-map). M opens it.
//
// What the server says this character has explored (m_game.worldMap, from MapState) is drawn from
// the world seed: each explored 64 m cell gets a 16 x 16 tile painted by the world preview's code
// (terrain, water, roads) on the workers, nearest the view first. Unexplored
// cells stay under fog. Markers go on top: towns (gold once visited), dungeon portals in explored
// cells, the bind point, party members in view, the player, and the player's own pins (saved per
// character with the UI layout). Drag pans, the wheel zooms, right-click places or removes a pin.
#include "ClientApp.h"

#include "bq/core/FrameWatch.h"
#include "bq/core/Log.h"
#include "bq/ui/Font.h"
#include "bq/worldgen/TownPlanner.h"
#include "bq/worldgen/WorldGenerator.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace bq::client
{

namespace
{

constexpr i32 kImageW = 440, kImageH = 280;        // the composed image (drawn at twice this size)
constexpr float kZooms[] = {2.0f, 4.0f, 8.0f, 16.0f}; // metres per image pixel
constexpr int kZoomCount = static_cast<int>(std::size(kZooms));
constexpr u32 kFog = 0x2A241CFFu;                    // unexplored
constexpr u32 kPending = 0x4A4234FFu;                // explored, tile not painted yet
constexpr double kComposeInterval = 1.0 / 20.0;
constexpr size_t kMaxPins = 50;
constexpr float kPinPickRadius = 8.0f;               // logical pixels: a right-click this close removes a pin

constexpr float kQuestSearchRadius = 1600.0f; // metres around the player to search for quest areas
constexpr float kQuestRefreshDist = 128.0f;   // re-search when the player moves this far
constexpr size_t kMaxExploredAreasPerObj = 5;

bool stampSpawnsCreature(const StampMeta& meta, std::string_view creatureId, const CombatDatabase& combat)
{
    for (const auto& m : meta.markers)
    {
        if (m.type != StampMarkerType::MobSpawn) continue;
        if (m.tag == creatureId) return true;
        if (const SpawnTableDef* st = combat.spawnTable(m.tag))
            for (const auto& entry : st->entries)
                if (entry.creature == creatureId) return true;
    }
    return false;
}

bool stampHasNpc(const StampMeta& meta, std::string_view npcId, const ItemDatabase& items)
{
    for (const auto& m : meta.markers)
    {
        if (m.type != StampMarkerType::NpcAnchor) continue;
        if (m.tag == npcId) return true;
        if (const VendorDef* v = items.vendor(m.tag); v && v->creature == npcId) return true; // a merchant's post
    }
    return false;
}

// Named lair bosses spawned dynamically by assets/scripts/quests/lairs.lua at matching POIs.
std::vector<std::string_view> lairStampKinds(std::string_view creatureId)
{
    if (creatureId == "bandit_ringleader") return {"camp_small"};
    if (creatureId == "grey_mother") return {"wolf_den"};
    if (creatureId == "hill_warlord") return {"outpost", "ruined_tower"};
    if (creatureId == "sun_king") return {"shrine", "outpost"};
    if (creatureId == "winter_ogre") return {"ruined_tower", "outpost"};
    if (creatureId == "barrow_king") return {"ruined_tower"};
    return {};
}

bool biomeListHasCreature(const std::vector<BiomeMob>& list, std::string_view creatureId, float distance)
{
    for (const auto& bm : list)
        if (bm.creature == creatureId && distance >= bm.minDistance) return true;
    return false;
}

bool dungeonHasCreature(const DungeonDef& d, std::string_view creatureId, const StampLibrary& lib, const CombatDatabase& combat)
{
    if (d.boss == creatureId) return true;
    for (const auto& st : lib.stamps())
    {
        if (st.meta.type == "dungeon_room" || st.meta.type == "dungeon_hall" || st.meta.type == "dungeon_boss" ||
            st.meta.type == "dungeon_entry" || st.meta.id.starts_with(d.id + "_"))
        {
            if (stampSpawnsCreature(st.meta, creatureId, combat)) return true;
        }
    }
    return false;
}

} // namespace

const WorldGenerator* ClientApp::worldMapGenerator() { return m_world ? &m_world->generator() : nullptr; }

void ClientApp::toggleWorldMap()
{
    m_worldMap.shown = !m_worldMap.shown;
    if (m_worldMap.shown)
    {
        m_worldMap.follow = true; // open on the player
        m_worldMap.dirty = true;
        setMouseLook(false);
    }
}

void ClientApp::bindWorldMap()
{
    ui::Node* root = m_ui.screen("worldmap");
    if (!root) return;
    if (ui::Node* n = root->find("wmap.image"))
        n->onDraw = [this](ui::DrawList& out, const ui::Rect& r)
        {
            m_worldMap.imageRect = r;
            drawWorldMapMarkers(out, r);
        };
    if (ui::Node* n = root->find("wmap.close")) n->onClick = [this]
    { m_worldMap.shown = false; };
    auto zoom = [this](int d)
    {
        m_worldMap.zoom = std::clamp(m_worldMap.zoom + d, 0, kZoomCount - 1);
        m_worldMap.dirty = true;
        saveUiLayout();
    };
    if (ui::Node* n = root->find("wmap.zoom_in")) n->onClick = [zoom]
    { zoom(-1); };
    if (ui::Node* n = root->find("wmap.zoom_out")) n->onClick = [zoom]
    { zoom(1); };
    if (ui::Node* n = root->find("wmap.centre")) n->onClick = [this]
    {
        m_worldMap.follow = true;
        m_worldMap.dirty = true;
    };
    if (ui::Node* n = root->find("wmap.clear_pins")) n->onClick = [this]
    {
        m_worldMap.pins.clear();
        saveUiLayout();
    };
    m_worldMap.dirty = true; // a reloaded theme lost the image
}

bool ClientApp::worldMapEvent(const SDL_Event& ev, float density)
{
    auto& wm = m_worldMap;
    if (!wm.shown || m_mouseLook) return false;
    const float s = m_ui.scale() > 0.0f ? m_ui.scale() : 1.0f;
    const ui::Rect& r = wm.imageRect;
    auto over = [&](float px, float py)
    {
        const float x = px * density / s, y = py * density / s;
        return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
    };
    const float mpl = kZooms[std::clamp(wm.zoom, 0, kZoomCount - 1)] * static_cast<float>(kImageW) / std::max(1.0f, r.w); // metres per logical pixel
    switch (ev.type)
    {
        case SDL_EVENT_MOUSE_WHEEL:
        {
            float mx = 0.0f, my = 0.0f;
            SDL_GetMouseState(&mx, &my);
            if (!over(mx, my) || ev.wheel.y == 0.0f) return false;
            wm.zoom = std::clamp(wm.zoom + (ev.wheel.y > 0.0f ? -1 : 1), 0, kZoomCount - 1);
            wm.dirty = true;
            saveUiLayout();
            return true;
        }
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (!over(ev.button.x, ev.button.y)) return false;
            if (ev.button.button == SDL_BUTTON_LEFT)
            {
                wm.dragging = true;
                wm.follow = false;
                wm.dragFrom = {ev.button.x * density / s, ev.button.y * density / s};
                wm.dragCx = wm.cx;
                wm.dragCz = wm.cz;
                return true;
            }
            if (ev.button.button == SDL_BUTTON_RIGHT)
            {
                // A pin: remove the one under the cursor, else place one there.
                const glm::vec2 at{ev.button.x * density / s, ev.button.y * density / s};
                const glm::vec2 mid{r.x + r.w * 0.5f, r.y + r.h * 0.5f};
                auto toScreen = [&](float wx, float wz)
                { return mid + glm::vec2(wx - wm.cx, wz - wm.cz) / mpl; };
                const auto hit = std::find_if(wm.pins.begin(), wm.pins.end(), [&](const auto& p)
                { return glm::length(toScreen(p.x, p.z) - at) <= kPinPickRadius; });
                if (hit != wm.pins.end()) wm.pins.erase(hit);
                else if (wm.pins.size() < kMaxPins)
                {
                    const glm::vec2 w = glm::vec2(wm.cx, wm.cz) + (at - mid) * mpl;
                    wm.pins.push_back({w.x, w.y});
                }
                saveUiLayout();
                return true;
            }
            return true;
        case SDL_EVENT_MOUSE_MOTION:
            if (!wm.dragging) return false;
            {
                const glm::vec2 at{ev.motion.x * density / s, ev.motion.y * density / s};
                const glm::vec2 d = (at - wm.dragFrom) * mpl;
                wm.cx = wm.dragCx - d.x;
                wm.cz = wm.dragCz - d.y;
                wm.dirty = true;
            }
            return false; // the UI still tracks the cursor
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (!wm.dragging || ev.button.button != SDL_BUTTON_LEFT) return false;
            wm.dragging = false;
            return true;
        default: return false;
    }
}

void ClientApp::updateWorldMap(double t)
{
    auto& wm = m_worldMap;
    m_ui.show("worldmap", wm.shown);
    const WorldGenerator* gen = worldMapGenerator();
    const u64 resets = m_world ? m_world->resets() : 0;
    if (gen != wm.gen || resets != wm.worldResets)
    { // a new world: its tiles and portals are someone else's
        wm.gen = gen;
        wm.worldResets = resets;
        wm.tiles.clear();
        wm.painted->stale = true;
        wm.painted = std::make_shared<WorldMapWindow::Painted>();
        wm.painting.clear();
        wm.portals.clear();
        wm.portalsAt = glm::ivec3(INT32_MIN);
        wm.questAreas.clear();
        wm.questAreasSig.clear();
        wm.questAreasAt = glm::vec2(1e9f);
        wm.queueDirty = true;
        wm.dirty = true;
    }
    if (!gen) return;
    const Exploration& ex = m_game.worldMap.explored;
    if (ex.cellCount() != wm.exploredSeen)
    {
        wm.exploredSeen = ex.cellCount();
        wm.queueDirty = true;
        wm.dirty = true;
    }
    const glm::vec3 feet = m_world ? rawFeet() : glm::vec3(0.0f);
    if (wm.follow && !m_game.inDungeon && (wm.cx != feet.x || wm.cz != feet.z))
    {
        wm.cx = feet.x;
        wm.cz = feet.z;
        wm.dirty = true;
    }

    // Paint tiles on the workers: while the map is open several at a time, nearest the view first;
    // while it is closed one at a time, nearest the player, so opening it is mostly ready.
    {
        std::vector<std::pair<MapCell, ui::WorldTile>> done;
        {
            std::lock_guard lock(wm.painted->mutex);
            done.swap(wm.painted->tiles);
        }
        for (auto& [c, tile] : done)
        {
            wm.painting.erase(c);
            wm.tiles.set(c, std::move(tile));
            wm.dirty = true;
        }
    }
    if (wm.queueDirty)
    {
        wm.queueDirty = false;
        wm.queue.clear();
        for (const MapCell& c : ex.cells())
            if (!wm.tiles.has(c) && !wm.painting.contains(c)) wm.queue.push_back(c);
        const MapCell centre = mapCellOf(wm.shown ? wm.cx : feet.x, wm.shown ? wm.cz : feet.z);
        // Furthest first: the nearest is popped from the back.
        std::sort(wm.queue.begin(), wm.queue.end(), [&](const MapCell& a, const MapCell& b)
        {
            const int da = std::max(std::abs(a.x - centre.x), std::abs(a.z - centre.z));
            const int db = std::max(std::abs(b.x - centre.x), std::abs(b.z - centre.z));
            return da > db;
        });
    }
    const size_t atOnce = wm.shown ? std::max<size_t>(2, m_jobs->workerCount()) : 1;
    while (!wm.queue.empty() && wm.painting.size() < atOnce)
    {
        const MapCell c = wm.queue.back();
        wm.queue.pop_back();
        wm.painting.insert(c);
        m_jobs->submit([c, gen = m_world->sharedGenerator(), painted = wm.painted]
        {
            if (painted->stale) return;
            auto tile = ui::paintWorldTile(*gen, c);
            std::lock_guard lock(painted->mutex);
            painted->tiles.emplace_back(c, std::move(tile));
        });
    }
    FrameWatch::step("ui: quest places");
    updateQuestAreas(feet);
    if (!wm.shown) return;

    ui::Node* root = m_ui.screen("worldmap");
    if (!root) return;
    const float mpp = kZooms[std::clamp(wm.zoom, 0, kZoomCount - 1)];
    if ((wm.dirty || !m_ui.image("worldmap")) && t >= wm.nextCompose)
    {
        wm.tiles.compose(ex, std::floor(wm.cx / mpp) * mpp, std::floor(wm.cz / mpp) * mpp, mpp, kImageW, kImageH, kFog, kPending, wm.pixels);
        if (!m_ui.setImagePixels("worldmap", kImageW, kImageH, wm.pixels.data()) && !wm.atlasWarned)
        {
            wm.atlasWarned = true;
            BQ_LOG_WARN("ui", "world map: no room in the UI atlas for its {}x{} image", kImageW, kImageH);
        }
        wm.dirty = false;
        wm.nextCompose = t + kComposeInterval;
    }
    if (ui::Node* n = root->find("wmap.where"))
    {
        const size_t towns = ex.towns().size();
        n->text = std::format("{} km² explored, {} town{} visited", (ex.cellCount() * kMapCell * kMapCell + 500000) / 1000000, towns, towns == 1 ? "" : "s");
    }
    if (ui::Node* n = root->find("wmap.coords")) n->text = std::format("{}, {}", floorToInt(wm.cx), floorToInt(wm.cz));
    if (ui::Node* n = root->find("wmap.zoom_in")) n->enabled = wm.zoom > 0;
    if (ui::Node* n = root->find("wmap.zoom_out")) n->enabled = wm.zoom < kZoomCount - 1;
    if (ui::Node* n = root->find("wmap.clear_pins")) n->enabled = !wm.pins.empty();
    if (ui::Node* n = root->find("wmap.centre")) n->enabled = !wm.follow && !m_game.inDungeon;
}

void ClientApp::updateQuestAreas(const glm::vec3& feet)
{
    auto& wm = m_worldMap;
    const WorldGenerator* gen = worldMapGenerator();
    if (!gen || m_game.trackedQuest.empty())
    {
        wm.questAreas.clear();
        wm.questAreasSig.clear();
        return;
    }
    const ActiveQuest* tracked = m_game.quests.find(m_game.trackedQuest);
    const QuestDef* trackedDef = tracked ? m_content.quests.find(tracked->id) : nullptr;
    if (!tracked || !trackedDef)
    {
        wm.questAreas.clear();
        wm.questAreasSig.clear();
        return;
    }

    // Build a signature of the single tracked quest's progress and turn-in readiness.
    std::string sig = tracked->id;
    const bool trackedMet = m_game.quests.objectivesMet(*trackedDef, *tracked, &m_game.inv);
    sig += trackedMet ? ":1:" : ":0:";
    if (tracked->hasGiverPos)
        sig += std::format("G{},{}:", floorToInt(tracked->giverX), floorToInt(tracked->giverZ));
    for (size_t i = 0; i < trackedDef->objectives.size(); ++i)
    {
        sig += std::to_string(m_game.quests.count(*trackedDef, *tracked, i, &m_game.inv));
        sig += ',';
    }
    const glm::vec2 playerXZ{feet.x, feet.z};
    if (sig == wm.questAreasSig && glm::length(playerXZ - wm.questAreasAt) < kQuestRefreshDist) return;
    wm.questAreasSig = std::move(sig);
    wm.questAreasAt = playerXZ;
    wm.questAreas.clear();

    const StampPlacer& placer = gen->placer();
    const TownPlanner& towns = placer.towns();
    const Exploration& ex = m_game.worldMap.explored;
    const i32 minX = floorToInt(feet.x - kQuestSearchRadius), maxX = floorToInt(feet.x + kQuestSearchRadius);
    const i32 minZ = floorToInt(feet.z - kQuestSearchRadius), maxZ = floorToInt(feet.z + kQuestSearchRadius);

    // Gather ordinary POIs (pure C++ hash, no Lua) and town sites once.
    std::vector<PlacedStamp> pois;
    for (const auto& u : placer.uniquePlacements()) pois.push_back(u);
    for (i32 rz = placer.regionOf(minZ); rz <= placer.regionOf(maxZ); ++rz)
        for (i32 rx = placer.regionOf(minX); rx <= placer.regionOf(maxX); ++rx)
            if (auto p = placer.placementInRegion(rx, rz); p && p->stamp) pois.push_back(*p);

    std::vector<TownSite> townSites;
    if (towns.enabled())
        for (i32 tz = towns.regionOf(minZ); tz <= towns.regionOf(maxZ); ++tz)
            for (i32 tx = towns.regionOf(minX); tx <= towns.regionOf(maxX); ++tx)
                if (auto site = towns.siteInRegion(tx, tz); site && site->def) townSites.push_back(*site);

    // The buildings of the town you're in or near (Stage 17): its plan is there already, for its land.
    std::vector<PlacedStamp> buildings;
    if (towns.enabled())
        for (const auto& plan : towns.plansTouching(floorToInt(feet.x), floorToInt(feet.z), floorToInt(feet.x), floorToInt(feet.z)))
            if (plan) buildings.insert(buildings.end(), plan->parts.begin(), plan->parts.end());
    // Where an npc stands: those buildings, and the POIs around. Failing that, any town.
    const auto npcAreas = [&](std::vector<WorldMapWindow::QuestArea>& cands, std::string_view npc, const std::string& at, char mark, bool turnIn)
    {
        for (const auto* list : {&buildings, &pois})
            for (const auto& p : *list)
                if (p.stamp && (at.empty() ? stampHasNpc(p.stamp->meta, npc, m_content.items) : p.stamp->meta.id == at || stampHasNpc(p.stamp->meta, at, m_content.items)))
                    cands.push_back({{static_cast<float>(p.minX) + p.sizeX * 0.5f, static_cast<float>(p.minZ) + p.sizeZ * 0.5f},
                        list == &buildings ? 8.0f : std::max(22.0f, static_cast<float>(std::max(p.sizeX, p.sizeZ)) * 0.7f), trackedDef->name, mark, turnIn, false});
        if (cands.empty())
            for (const auto& s : townSites)
                cands.push_back({{static_cast<float>(s.centerX) + 0.5f, static_cast<float>(s.centerZ) + 0.5f},
                    std::max(36.0f, static_cast<float>(s.radius) * 0.6f), trackedDef->name, mark, turnIn, true});
    };

    auto addCandidates = [&](std::vector<WorldMapWindow::QuestArea>& cands, const std::string& label, char mark, bool turnIn)
    {
        if (cands.empty()) return;
        std::sort(cands.begin(), cands.end(), [&](const auto& a, const auto& b)
        { return glm::length(a.at - playerXZ) < glm::length(b.at - playerXZ); });
        // Always show the nearest matching area (even unexplored), plus up to kMaxExploredAreasPerObj explored ones.
        size_t added = 0;
        for (size_t i = 0; i < cands.size(); ++i)
        {
            const bool isNearest = (i == 0);
            const bool isExplored = ex.explored(mapCellOf(cands[i].at.x, cands[i].at.y));
            if (!isNearest && (!isExplored || added >= kMaxExploredAreasPerObj)) continue;
            bool dup = false;
            for (const auto& existing : wm.questAreas)
                if (existing.label == label && existing.turnIn == turnIn && glm::length(existing.at - cands[i].at) < 24.0f)
                {
                    dup = true;
                    break;
                }
            if (dup) continue;
            cands[i].label = label;
            cands[i].mark = mark;
            cands[i].turnIn = turnIn;
            wm.questAreas.push_back(std::move(cands[i]));
            ++added;
        }
    };

    {
        const ActiveQuest& a = *tracked;
        const QuestDef* q = trackedDef;
        const bool met = trackedMet;
        if (met)
        {
            if (q->turnIn)
            {
                std::vector<WorldMapWindow::QuestArea> cands;
                // Where you took it, unless somebody else wants it (Stage 17).
                const bool giverTakes = q->turnInMode == TurnInMode::GiverOnly || (q->turnIn->kind == q->giver.kind && q->turnIn->id == q->giver.id);
                if (a.hasGiverPos && giverTakes)
                {
                    cands.push_back({{a.giverX, a.giverZ}, 20.0f, q->name, '?', true, true});
                }
                if (q->turnInMode == TurnInMode::Any || !a.hasGiverPos)
                {
                    if (q->turnIn->kind == QuestSourceKind::Npc)
                        npcAreas(cands, q->turnIn->id, {}, '?', true);
                    else if (q->turnIn->kind == QuestSourceKind::Org)
                    {
                        for (const auto& s : townSites)
                            cands.push_back({{static_cast<float>(s.centerX) + 0.5f, static_cast<float>(s.centerZ) + 0.5f},
                                std::max(36.0f, static_cast<float>(s.radius) * 0.6f), q->name, '?', true, true});
                    }
                }
                addCandidates(cands, q->name, '?', true);
            }
            return;
        }

        for (size_t i = 0; i < q->objectives.size(); ++i)
        {
            const QuestObjective& o = q->objectives[i];
            if (m_game.quests.count(*q, a, i, &m_game.inv) >= o.count) continue;
            std::vector<WorldMapWindow::QuestArea> cands;
            if (o.kind == ObjectiveKind::Visit)
            {
                for (const auto& p : pois)
                    if (p.stamp && p.stamp->meta.id == o.target)
                        cands.push_back({{static_cast<float>(p.minX) + p.sizeX * 0.5f, static_cast<float>(p.minZ) + p.sizeZ * 0.5f},
                            std::max(24.0f, static_cast<float>(std::max(p.sizeX, p.sizeZ)) * 0.85f), q->name, '!', false, false});
                for (const auto& s : townSites)
                    if (s.def && s.def->id == o.target)
                        cands.push_back({{static_cast<float>(s.centerX) + 0.5f, static_cast<float>(s.centerZ) + 0.5f},
                            std::max(40.0f, static_cast<float>(s.radius) * 0.7f), q->name, '!', false, true});
                for (const auto& pl : wm.places)
                    if (pl.id == o.target) cands.push_back({pl.at, 26.0f, q->name, '!', false, false});
            }
            else if (o.kind == ObjectiveKind::Kill)
            {
                const auto lairKinds = lairStampKinds(o.target);
                for (const auto& p : pois)
                {
                    if (!p.stamp) continue;
                    const glm::vec2 pc{static_cast<float>(p.minX) + p.sizeX * 0.5f, static_cast<float>(p.minZ) + p.sizeZ * 0.5f};
                    const float pr = std::max(28.0f, static_cast<float>(std::max(p.sizeX, p.sizeZ)) * 0.95f);
                    if (stampSpawnsCreature(p.stamp->meta, o.target, m_content.combat))
                    {
                        cands.push_back({pc, pr, q->name, '!', false, false});
                        continue;
                    }
                    if (!lairKinds.empty() && std::find(lairKinds.begin(), lairKinds.end(), p.stamp->meta.id) != lairKinds.end())
                    {
                        cands.push_back({pc, std::max(34.0f, pr), q->name, '!', false, false});
                        continue;
                    }
                    if (p.stamp->meta.type == "dungeon_entrance")
                    {
                        for (const auto& z : p.stamp->meta.zones)
                        {
                            if (z.type != StampZoneType::DungeonEntry) continue;
                            if (const DungeonDef* d = m_content.dungeons.find(z.tag);
                                d && dungeonHasCreature(*d, o.target, placer.library(), m_content.combat))
                            {
                                cands.push_back({pc, std::max(30.0f, pr), q->name, '!', false, false});
                                break;
                            }
                        }
                    }
                }
                // Wandering biome mobs: if no POI/lair/dungeon matched, find the nearest matching biome area.
                if (cands.empty())
                {
                    const auto& biomes = gen->data().biomes;
                    bool foundSurface = false;
                    glm::vec2 bestPos{0.0f};
                    float bestDist = 1e9f;
                    constexpr float kStep = 128.0f;
                    for (float gz = playerXZ.y - kQuestSearchRadius; gz <= playerXZ.y + kQuestSearchRadius; gz += kStep)
                    {
                        for (float gx = playerXZ.x - kQuestSearchRadius; gx <= playerXZ.x + kQuestSearchRadius; gx += kStep)
                        {
                            const int bi = gen->biomeAt(floorToInt(gx), floorToInt(gz));
                            if (bi < 0 || static_cast<size_t>(bi) >= biomes.size()) continue;
                            const BiomeDef& biome = biomes[static_cast<size_t>(bi)];
                            const float worldDist = std::hypot(gx, gz);
                            const bool inSurface = biomeListHasCreature(biome.surfaceMobs, o.target, worldDist);
                            const bool inCave = !inSurface && biomeListHasCreature(biome.caveMobs, o.target, worldDist);
                            if (!inSurface && !inCave) continue;
                            if (foundSurface && !inSurface) continue;
                            const float d = glm::length(glm::vec2(gx, gz) - playerXZ);
                            if ((inSurface && !foundSurface) || d < bestDist)
                            {
                                foundSurface = foundSurface || inSurface;
                                bestDist = d;
                                bestPos = {gx, gz};
                            }
                        }
                    }
                    if (bestDist < 1e8f) cands.push_back({bestPos, 64.0f, q->name, '!', false, false});
                }
            }
            else if (o.kind == ObjectiveKind::Talk || !o.at.empty()) npcAreas(cands, o.target, o.at, '!', false);
            addCandidates(cands, q->name, '!', false);
        }
    }
}

void ClientApp::drawWorldMapMarkers(ui::DrawList& out, const ui::Rect& r)
{
    auto& wm = m_worldMap;
    const WorldGenerator* gen = worldMapGenerator();
    if (!gen) return;
    const Exploration& ex = m_game.worldMap.explored;
    const float mpp = kZooms[std::clamp(wm.zoom, 0, kZoomCount - 1)];
    const float k = r.w / (static_cast<float>(kImageW) * mpp); // logical pixels per metre
    const glm::vec2 mid{r.x + r.w * 0.5f, r.y + r.h * 0.5f};
    const float cx = std::floor(wm.cx / mpp) * mpp, cz = std::floor(wm.cz / mpp) * mpp; // as composed
    auto toMap = [&](float wx, float wz)
    { return mid + glm::vec2(wx - cx, wz - cz) * k; };
    auto inside = [&](glm::vec2 p, float margin)
    { return p.x >= r.x + margin && p.y >= r.y + margin && p.x <= r.x + r.w - margin && p.y <= r.y + r.h - margin; };
    auto disc = [&](glm::vec2 c, float radius, ui::Color col)
    {
        constexpr int kSegments = 12;
        for (int i = 0; i < kSegments; ++i)
        {
            const float a0 = static_cast<float>(i) / kSegments * 6.2831853f, a1 = static_cast<float>(i + 1) / kSegments * 6.2831853f;
            m_ui.drawTriangle(out, c, c + glm::vec2(std::cos(a0), std::sin(a0)) * radius, c + glm::vec2(std::cos(a1), std::sin(a1)) * radius, col);
        }
    };
    auto dot = [&](glm::vec2 p, float radius, ui::Color col)
    {
        disc(p, radius + 1.4f, 0x000000C0u);
        disc(p, radius, col);
    };
    auto label = [&](glm::vec2 p, const std::string& text, ui::Color col)
    {
        m_ui.drawText(out, "small", p + glm::vec2(1.0f, 1.0f), text, 0x000000D0u, ui::Align::Center);
        m_ui.drawText(out, "small", p, text, col, ui::Align::Center);
    };
    auto icon = [&](glm::vec2 p, const char* name, ui::Color col)
    {
        const u32 cp = m_ui.iconCodepoint(name);
        if (!cp) return false;
        std::string s;
        ui::appendUtf8(s, cp);
        const glm::vec2 sz = m_ui.measure("icons", s);
        m_ui.drawText(out, "icons", p - sz * 0.5f + glm::vec2(1.0f), s, 0x000000D0u);
        m_ui.drawText(out, "icons", p - sz * 0.5f, s, col);
        return true;
    };
    const float halfW = r.w * 0.5f / k, halfH = r.h * 0.5f / k; // metres from the centre to the edges
    const i32 minX = floorToInt(cx - halfW), maxX = floorToInt(cx + halfW), minZ = floorToInt(cz - halfH), maxZ = floorToInt(cz + halfH);

    // Dungeon portals in explored cells: gathered for a padded view (again when the view moves a
    // quarter of its width or the zoom changes), drawn when their cell is explored.
    const StampPlacer& placer = gen->placer();
    {
        const i32 bucket = std::max(64, static_cast<i32>(halfW * 0.5f));
        const glm::ivec3 at{floorDiv(floorToInt(cx), bucket), floorDiv(floorToInt(cz), bucket), wm.zoom};
        if (at != wm.portalsAt)
        {
            wm.portalsAt = at;
            wm.portals.clear();
            wm.places.clear();
            const i32 px = static_cast<i32>(halfW) + bucket * 2, pz = static_cast<i32>(halfH) + bucket * 2;
            const i32 bx = at.x * bucket + bucket / 2, bz = at.y * bucket + bucket / 2;
            for (const auto& poi : placer.placementsTouching(bx - px, bz - pz, bx + px, bz + pz))
            {
                if (!poi.stamp) continue;
                const glm::vec2 c{static_cast<float>(poi.minX) + poi.sizeX * 0.5f, static_cast<float>(poi.minZ) + poi.sizeZ * 0.5f};
                if (poi.stamp->meta.type == "dungeon_entrance")
                {
                    std::string portalLabel;
                    for (const auto& z : poi.stamp->meta.zones)
                        if (const DungeonDef* d = z.type == StampZoneType::DungeonEntry ? m_content.dungeons.find(z.tag) : nullptr)
                            portalLabel = std::format("{}, {}", d->name, d->level);
                    wm.portals.push_back({c, std::move(portalLabel)});
                }
                wm.places.push_back({c, poi.stamp->meta.id});
            }
            if (placer.towns().enabled())
                for (i32 tz = placer.towns().regionOf(bz - pz); tz <= placer.towns().regionOf(bz + pz); ++tz)
                    for (i32 tx = placer.towns().regionOf(bx - px); tx <= placer.towns().regionOf(bx + px); ++tx)
                        if (const auto site = placer.towns().siteInRegion(tx, tz); site && site->def)
                            wm.places.push_back({{static_cast<float>(site->centerX) + 0.5f, static_cast<float>(site->centerZ) + 0.5f}, site->def->id});
        }
    }
    for (const auto& portal : wm.portals)
    {
        const glm::vec2 w = portal.at;
        if (!ex.explored(mapCellOf(w.x, w.y))) continue;
        const glm::vec2 p = toMap(w.x, w.y);
        if (!inside(p, 6.0f)) continue;
        if (!icon(p, "player-teleport", 0xB79CFFFFu)) dot(p, 4.0f, 0xB79CFFFFu);
        if (!portal.label.empty()) // Stage 15: which dungeon, and its level
        {
            m_ui.drawText(out, "small", p + glm::vec2(11.0f, -6.0f), portal.label, 0x000000D0u);
            m_ui.drawText(out, "small", p + glm::vec2(10.0f, -7.0f), portal.label, 0xD8C8FFFFu);
        }
    }

    // The bind point (under the towns: binders stand in town squares).
    if (m_game.worldMap.hasBind)
    {
        const glm::vec2 p = toMap(m_game.worldMap.bindX, m_game.worldMap.bindZ);
        if (inside(p, 6.0f))
        {
            if (!icon(p, "castle-emblem", 0x80C8FFFFu)) dot(p, 4.0f, 0x80C8FFFFu);
            const std::string text = "Bound: " + m_game.worldMap.bindName;
            m_ui.drawText(out, "small", p + glm::vec2(13.0f, -6.0f), text, 0x000000D0u);
            m_ui.drawText(out, "small", p + glm::vec2(12.0f, -7.0f), text, 0xA8D8FFFFu);
        }
    }

    // Towns whose centre is explored; visited ones are gold and named brighter.
    const TownPlanner& towns = placer.towns();
    if (towns.enabled())
        for (i32 tz = towns.regionOf(minZ); tz <= towns.regionOf(maxZ); ++tz)
            for (i32 tx = towns.regionOf(minX); tx <= towns.regionOf(maxX); ++tx)
            {
                const auto site = towns.siteInRegion(tx, tz);
                if (!site || !ex.explored(mapCellOf(static_cast<float>(site->centerX), static_cast<float>(site->centerZ)))) continue;
                const glm::vec2 p = toMap(static_cast<float>(site->centerX) + 0.5f, static_cast<float>(site->centerZ) + 0.5f);
                if (!inside(p, 4.0f)) continue;
                const bool visited = ex.visited({site->regionX, site->regionZ});
                const float sz = 5.0f;
                m_ui.drawRect(out, {p.x - sz - 1.5f, p.y - sz - 1.5f, sz * 2.0f + 3.0f, sz * 2.0f + 3.0f}, 0x000000C0u);
                m_ui.drawRect(out, {p.x - sz, p.y - sz, sz * 2.0f, sz * 2.0f}, visited ? 0xF2D27AFFu : 0xB8AA90FFu);
                label(p + glm::vec2(0.0f, sz + 3.0f), site->name, visited ? 0xF2E6C8FFu : 0xC8BCA8FFu);
            }

    auto ring = [&](glm::vec2 c, float radius, float thickness, ui::Color col)
    {
        constexpr int kSegments = 28;
        const float rIn = std::max(0.0f, radius - thickness * 0.5f);
        const float rOut = radius + thickness * 0.5f;
        for (int i = 0; i < kSegments; ++i)
        {
            const float a0 = static_cast<float>(i) / kSegments * 6.2831853f;
            const float a1 = static_cast<float>(i + 1) / kSegments * 6.2831853f;
            const glm::vec2 d0{std::cos(a0), std::sin(a0)}, d1{std::cos(a1), std::sin(a1)};
            m_ui.drawTriangle(out, c + d0 * rIn, c + d0 * rOut, c + d1 * rOut, col);
            m_ui.drawTriangle(out, c + d0 * rIn, c + d1 * rOut, c + d1 * rIn, col);
        }
    };
    auto filledArea = [&](glm::vec2 c, float radius, ui::Color col)
    {
        constexpr int kSegments = 24;
        for (int i = 0; i < kSegments; ++i)
        {
            const float a0 = static_cast<float>(i) / kSegments * 6.2831853f;
            const float a1 = static_cast<float>(i + 1) / kSegments * 6.2831853f;
            m_ui.drawTriangle(out, c, c + glm::vec2(std::cos(a0), std::sin(a0)) * radius, c + glm::vec2(std::cos(a1), std::sin(a1)) * radius, col);
        }
    };
    // Quests (docs/QUESTS.md): area circles showing where to go for active objectives and turn-ins,
    // plus NPCs in sight with a quest to give ('!') or to take back ('?'), as over their heads.
    {
        auto mark = [&](glm::vec2 p, char c, bool turnIn)
        {
            const ui::Color fill = turnIn ? 0xF2C230FFu : 0x5CC8F2FFu;
            disc(p, 7.8f, 0x000000C8u);
            disc(p, 6.2f, fill);
            m_ui.drawText(out, "bold", p + glm::vec2(0.0f, -8.0f), std::string(1, c), 0x18140CFFu, ui::Align::Center);
        };
        const glm::vec2 playerXZ = m_world ? glm::vec2(rawFeet().x, rawFeet().z) : glm::vec2(cx, cz);
        std::vector<std::string_view> offscreenShown;
        std::vector<glm::vec2> drawnTurnIns;
        for (const auto& qa : wm.questAreas)
        {
            const glm::vec2 p = toMap(qa.at.x, qa.at.y);
            const bool isExplored = ex.explored(mapCellOf(qa.at.x, qa.at.y));
            const float pxRadius = std::clamp(qa.radius * k, 14.0f, 52.0f);
            if (inside(p, 8.0f))
            {
                const ui::Color fillCol = qa.turnIn ? (isExplored ? 0xF2C2302Cu : 0xF2C2301Cu) : (isExplored ? 0x5CC8F230u : 0x5CC8F220u);
                const ui::Color borderCol = qa.turnIn ? (isExplored ? 0xF2C230D8u : 0xF2C23098u) : (isExplored ? 0x5CC8F2D8u : 0x5CC8F298u);
                filledArea(p, pxRadius, fillCol);
                ring(p, pxRadius, 1.8f, borderCol);
                mark(p, qa.mark, qa.turnIn);
                if (!qa.label.empty())
                    label(p + glm::vec2(0.0f, 10.0f), qa.label, qa.turnIn ? 0xFFE9A0FFu : 0xC8F0FFFFu);
                if (qa.turnIn) drawnTurnIns.push_back(p);
            }
            else if (std::find(offscreenShown.begin(), offscreenShown.end(), qa.label) == offscreenShown.end())
            {
                // Clamp the nearest off-screen area to the edge of the map so the player sees the direction.
                offscreenShown.push_back(qa.label);
                const glm::vec2 d = p - mid;
                const float maxDX = r.w * 0.5f - 18.0f;
                const float maxDY = r.h * 0.5f - 18.0f;
                const float tx = std::abs(d.x) > 1e-3f ? maxDX / std::abs(d.x) : 1e9f;
                const float ty = std::abs(d.y) > 1e-3f ? maxDY / std::abs(d.y) : 1e9f;
                const float t = std::min(tx, ty);
                const glm::vec2 edge = mid + d * t;
                mark(edge, qa.mark, qa.turnIn);
                const int metres = static_cast<int>(std::round(glm::length(qa.at - playerXZ)));
                label(edge + glm::vec2(0.0f, 9.5f), std::format("{}m", metres), qa.turnIn ? 0xFFE9A0FFu : 0xC8F0FFFFu);
            }
        }
        // Live NPCs in sight with an available quest ('!') or ready turn-in ('?'),
        // and live creatures matching the tracked quest's active kill objectives.
        const ActiveQuest* tracked = !m_game.trackedQuest.empty() ? m_game.quests.find(m_game.trackedQuest) : nullptr;
        const QuestDef* trackedDef = tracked ? m_content.quests.find(tracked->id) : nullptr;
        std::vector<std::string_view> trackedKills;
        if (tracked && trackedDef)
            for (size_t i = 0; i < trackedDef->objectives.size(); ++i)
                if (trackedDef->objectives[i].kind == ObjectiveKind::Kill &&
                    m_game.quests.count(*trackedDef, *tracked, i, &m_game.inv) < trackedDef->objectives[i].count)
                    trackedKills.push_back(trackedDef->objectives[i].target);
        for (const auto& [id, e] : m_remotes.entities())
        {
            if (e.kind != net::EntityKind::Creature) continue;
            const CreatureDef* def = m_content.combat.creatureByHash(e.archetype);
            if (!def) continue;
            const glm::vec2 p = toMap(e.current.position.x, e.current.position.z);
            if (!inside(p, 8.0f)) continue;
            if (!def->npc)
            {
                if (!(e.state & net::kStateDead) &&
                    std::find(trackedKills.begin(), trackedKills.end(), def->id) != trackedKills.end())
                {
                    ring(p, 5.5f, 1.5f, 0x5CC8F2E8u);
                    dot(p, 2.8f, 0x5CC8F2FFu);
                }
                continue;
            }
            const char c = questMark(def->id);
            if (!c) continue;
            if (c == '?')
            {
                bool nearDrawn = false;
                for (const auto& prev : drawnTurnIns)
                    if (glm::length(prev - p) < 12.0f) nearDrawn = true;
                if (nearDrawn) continue;
            }
            mark(p, c, true);
        }
    }

    // Pins.
    for (const auto& pin : wm.pins)
    {
        const glm::vec2 p = toMap(pin.x, pin.z);
        if (!inside(p, 4.0f)) continue;
        if (!icon(p, "castle-flag", 0xFF8A5CFFu)) dot(p, 4.0f, 0xFF8A5CFFu);
    }

    // Party members we can see, then the player (an arrow, overworld only).
    if (m_game.party)
        for (const auto& m : m_game.party->members)
        {
            if (!m.entity) continue;
            const auto it = m_remotes.entities().find(m.entity);
            if (it == m_remotes.entities().end()) continue;
            const glm::vec2 p = toMap(it->second.current.position.x, it->second.current.position.z);
            if (!inside(p, 3.0f)) continue;
            dot(p, 3.6f, 0x5CDC6CFFu);
            label(p + glm::vec2(0.0f, 6.0f), m.name, 0xB8F0C0FFu);
        }
    if (m_world && !m_game.inDungeon)
    {
        const glm::vec2 c = toMap(rawFeet().x, rawFeet().z);
        if (inside(c, 2.0f))
        {
            const glm::vec2 f{std::sin(m_yaw), -std::cos(m_yaw)};
            const glm::vec2 side{-f.y, f.x};
            const glm::vec2 tip = c + f * 9.0f, left = c - f * 6.0f + side * 6.5f, right = c - f * 6.0f - side * 6.5f, back = c - f * 2.5f;
            auto grow = [&](glm::vec2 p)
            { return c + (p - c) * 1.35f; };
            m_ui.drawTriangle(out, grow(tip), grow(left), grow(back), 0x000000D0u);
            m_ui.drawTriangle(out, grow(tip), grow(back), grow(right), 0x000000D0u);
            m_ui.drawTriangle(out, tip, left, back, 0xFFE9A0FFu);
            m_ui.drawTriangle(out, tip, back, right, 0xE0B84AFFu);
        }
    }
    if (m_game.inDungeon) label({mid.x, r.y + 18.0f}, "You are in a dungeon: this is the world outside.", 0xF2D27AFFu);
    if (!m_game.worldMap.have) label(mid, "Waiting for the server...", 0xF2D27AFFu);

    // North.
    label({mid.x, r.y + 4.0f}, "N", 0xF2D27AFFu);
}

} // namespace bq::client
