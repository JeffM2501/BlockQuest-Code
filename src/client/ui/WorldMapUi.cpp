// The world map window (Stage 10; docs/WORLD_MAP_AND_TRAVEL.md#the-world-map). M opens it.
//
// What the server says this character has explored (m_game.worldMap, from MapState) is drawn from
// the world seed: each explored 64 m cell gets a 16 x 16 tile painted by the world preview's code
// (terrain, water, roads), a few milliseconds' worth per frame, nearest the view first. Unexplored
// cells stay under fog. Markers go on top: towns (gold once visited), dungeon portals in explored
// cells, the bind point, party members in view, the player, and the player's own pins (saved per
// character with the UI layout). Drag pans, the wheel zooms, right-click places or removes a pin.
#include "ClientApp.h"

#include "bq/core/Log.h"
#include "bq/ui/Font.h"
#include "bq/worldgen/TownPlanner.h"
#include "bq/worldgen/WorldGenerator.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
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
constexpr double kPaintBudgetShown = 0.004;          // seconds of tile painting per frame, map open
constexpr double kComposeInterval = 1.0 / 20.0;
constexpr size_t kMaxPins = 50;
constexpr float kPinPickRadius = 8.0f;               // logical pixels: a right-click this close removes a pin

double nowSeconds()
{
    using clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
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
        wm.portals.clear();
        wm.portalsAt = glm::ivec3(INT32_MIN);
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

    // Paint tiles: while the map is open, a few milliseconds a frame nearest the view first; while
    // it is closed, one a frame nearest the player, so opening it is mostly ready.
    if (wm.queueDirty)
    {
        wm.queueDirty = false;
        wm.queue.clear();
        for (const MapCell& c : ex.cells())
            if (!wm.tiles.has(c)) wm.queue.push_back(c);
        const MapCell centre = mapCellOf(wm.shown ? wm.cx : feet.x, wm.shown ? wm.cz : feet.z);
        // Furthest first: the nearest is popped from the back.
        std::sort(wm.queue.begin(), wm.queue.end(), [&](const MapCell& a, const MapCell& b)
        {
            const int da = std::max(std::abs(a.x - centre.x), std::abs(a.z - centre.z));
            const int db = std::max(std::abs(b.x - centre.x), std::abs(b.z - centre.z));
            return da > db;
        });
    }
    if (!wm.queue.empty())
    {
        const double until = nowSeconds() + (wm.shown ? kPaintBudgetShown : 0.0);
        do
        {
            const MapCell c = wm.queue.back();
            wm.queue.pop_back();
            wm.tiles.set(c, ui::paintWorldTile(*gen, c));
            wm.dirty = true;
        } while (!wm.queue.empty() && nowSeconds() < until);
    }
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

    // Quests (docs/QUESTS.md): places a visit objective still wants, in explored ground, and the
    // NPCs in sight with a quest to give ('!') or to take back ('?'), as over their heads.
    {
        std::vector<std::string_view> wanted;
        for (const auto& a : m_game.quests.active)
            if (const QuestDef* q = m_content.quests.find(a.id))
                for (size_t i = 0; i < q->objectives.size(); ++i)
                    if (q->objectives[i].kind == ObjectiveKind::Visit && (i >= a.progress.size() || a.progress[i] < q->objectives[i].count))
                        wanted.push_back(q->objectives[i].target);
        auto mark = [&](glm::vec2 p, char c)
        {
            disc(p, 7.5f, 0x000000C0u);
            disc(p, 6.0f, 0xF2C230FFu);
            m_ui.drawText(out, "bold", p + glm::vec2(0.0f, -8.0f), std::string(1, c), 0x201808FFu, ui::Align::Center);
        };
        if (!wanted.empty())
            for (const auto& place : wm.places)
            {
                if (std::find(wanted.begin(), wanted.end(), place.id) == wanted.end() || !ex.explored(mapCellOf(place.at.x, place.at.y))) continue;
                const glm::vec2 p = toMap(place.at.x, place.at.y);
                if (inside(p, 8.0f)) mark(p + glm::vec2(0.0f, -14.0f), '!');
            }
        for (const auto& [id, e] : m_remotes.entities())
        {
            if (e.kind != net::EntityKind::Creature) continue;
            const CreatureDef* def = m_content.combat.creatureByHash(e.archetype);
            if (!def || !def->npc) continue;
            const char c = questMark(def->id);
            const glm::vec2 p = toMap(e.current.position.x, e.current.position.z);
            if (c && inside(p, 8.0f)) mark(p, c);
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
