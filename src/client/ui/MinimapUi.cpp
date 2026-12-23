// The minimap (Stage 6B, docs/GAME_UI.md): a north-up, top-down picture of the loaded columns in
// the top-right corner, with the player, party members, other players, creatures and points of
// interest marked on it. Shift+M shows / hides it, a click opens the world map; the - / + buttons zoom.
//
// Each column is painted once into a 32 x 32 tile (one pixel per block: the top block's colour,
// shaded by the slope towards the north-west, tinted blue under water) and painted again only when the column changes:
// ClientWorld's columns are immutable, so a new pointer means new contents. The tiles are composed
// into one image around the player a few times a second, and the UI uploads only that image's
// rows of its atlas. In a dungeon the roof is cut away just above the player's head.
#include "ClientApp.h"

#include "bq/ui/Font.h"
#include "bq/worldgen/TownPlanner.h"
#include "bq/worldgen/WorldPreview.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace bq::client
{

namespace
{

constexpr i32 kMapPx = 160;                      // the image is kMapPx x kMapPx
constexpr float kZooms[] = {1.0f, 2.0f, 4.0f};   // blocks per pixel
constexpr int kZoomCount = static_cast<int>(std::size(kZooms));
constexpr u32 kMapBackground = 0x1A1712FFu;      // unexplored ground
constexpr u32 kMapWater = 0x3C78C8FFu;           // as in the world preview
constexpr int kTilesPerFrame = 12;               // painting budget
constexpr double kComposeInterval = 1.0 / 15.0;

std::string prettyName(std::string s)
{
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '_') s[i] = ' ';
        if (i == 0 || s[i - 1] == ' ') s[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[i])));
    }
    return s;
}

} // namespace

void ClientApp::setMapBlockColors(const AtlasLayout& atlas, const std::vector<BlockDef>& defs)
{
    std::vector<u32> colors;
    for (const BlockDef& d : defs)
    {
        if (colors.size() <= d.id) colors.resize(static_cast<size_t>(d.id) + 1, 0);
        u32 c = 0;
        const std::string& top = d.faceTextures[static_cast<size_t>(Face::PosY)];
        if (!top.empty() && !atlas.mips.empty())
        {
            i32 x = 0, y = 0;
            atlas.tileOrigin(atlas.tileOf(top), x, y);
            c = ui::averageColor(atlas.mips[0].data(), atlas.size, x, y, kTileSize, kTileSize);
        }
        colors[d.id] = c ? c : (d.debugColor | 0xFFu);
    }
    m_map.blockColors = std::move(colors);
    m_map.sources.clear(); // repaint everything with the new colours
    m_map.dirty = true;
}

ui::MapTile ClientApp::paintMapTile(const ColumnData& col, const ColumnData* west, const ColumnData* north, i32 ceiling) const
{
    const BlockRegistry& blocks = m_content.blockRegistry;
    auto voxelIn = [&](const ColumnData& c, i32 lx, i32 wy, i32 lz)
    {
        const i32 row = floorDiv(wy, kChunkSize) - kMinChunkY;
        if (row < 0 || row >= kChunkRows) return Voxel::air();
        return c.chunks[static_cast<size_t>(row)].get(lx, wy - floorDiv(wy, kChunkSize) * kChunkSize, lz);
    };
    auto voxel = [&](i32 lx, i32 wy, i32 lz)
    { return voxelIn(col, lx, wy, lz); };
    // The surface height of one block: the highest cube block, below the ceiling in dungeons.
    auto surface = [&](const ColumnData& c, i32 lx, i32 lz)
    {
        i32 y = c.top[static_cast<size_t>(lz * kChunkSize + lx)];
        if (y != kNoColumnTop && y >= ceiling)
        {
            y = ceiling - 1;
            while (y >= kWorldMinY && !blocks.opaqueCube(voxelIn(c, lx, y, lz).material())) --y;
            if (y < kWorldMinY) y = kNoColumnTop;
        }
        return y;
    };
    std::array<i32, ui::kMapTile * ui::kMapTile> h{};
    for (i32 lz = 0; lz < ui::kMapTile; ++lz)
        for (i32 lx = 0; lx < ui::kMapTile; ++lx) h[static_cast<size_t>(lz * ui::kMapTile + lx)] = surface(col, lx, lz);
    // The neighbours' facing edges (the block west of x = 0 and north of z = 0).
    std::array<i32, ui::kMapTile> westEdge{}, northEdge{};
    for (i32 i = 0; i < ui::kMapTile; ++i)
    {
        westEdge[static_cast<size_t>(i)] = west ? surface(*west, ui::kMapTile - 1, i) : kNoColumnTop;
        northEdge[static_cast<size_t>(i)] = north ? surface(*north, i, ui::kMapTile - 1) : kNoColumnTop;
    }
    ui::MapTile t;
    t.px.assign(static_cast<size_t>(ui::kMapTile * ui::kMapTile), 0);
    for (i32 lz = 0; lz < ui::kMapTile; ++lz)
        for (i32 lx = 0; lx < ui::kMapTile; ++lx)
        {
            const i32 y = h[static_cast<size_t>(lz * ui::kMapTile + lx)];
            if (y == kNoColumnTop) continue;
            const MaterialId m = voxel(lx, y, lz).material();
            u32 c = m < m_map.blockColors.size() ? m_map.blockColors[m] : 0;
            if (!c) c = blocks.def(m).debugColor | 0xFFu;
            // Light from the north-west: slopes facing it are brighter.
            i32 hw = lx > 0 ? h[static_cast<size_t>(lz * ui::kMapTile + lx - 1)] : westEdge[static_cast<size_t>(lz)];
            i32 hn = lz > 0 ? h[static_cast<size_t>((lz - 1) * ui::kMapTile + lx)] : northEdge[static_cast<size_t>(lx)];
            if (hw == kNoColumnTop) hw = y;
            if (hn == kNoColumnTop) hn = y;
            const float k = 1.0f + std::clamp(static_cast<float>((y - hw) + (y - hn)) * 0.09f, -0.35f, 0.35f);
            u32 px = ui::shadeColor(c, k);
            // Water over the block (lakes, streams, spills): blue like the world preview, the bed
            // showing through in the shallows and the blue darker where deeper.
            i32 wy = y + 1;
            while (wy < ceiling && blocks.liquid(voxel(lx, wy, lz))) ++wy;
            if (const i32 depth = wy - (y + 1); depth > 0)
            {
                const u32 water = ui::shadeColor(kMapWater, std::clamp(1.15f - static_cast<float>(depth) * 0.08f, 0.6f, 1.15f));
                px = ui::mixColor(px, water, std::clamp(0.55f + static_cast<float>(depth) * 0.15f, 0.0f, 0.92f));
            }
            t.px[static_cast<size_t>(lz * ui::kMapTile + lx)] = px;
        }
    return t;
}

void ClientApp::bindMinimap()
{
    ui::Node* root = m_ui.screen("minimap");
    if (!root) return;
    if (ui::Node* n = root->find("map.image"))
    {
        n->onDraw = [this](ui::DrawList& out, const ui::Rect& r)
        { drawMinimapMarkers(out, r); };
        n->onClick = [this]
        { toggleWorldMap(); };
    }
    auto zoom = [this](int d)
    {
        m_map.zoom = std::clamp(m_map.zoom + d, 0, kZoomCount - 1);
        m_map.dirty = true;
        m_map.poiCentre = {INT32_MIN, INT32_MIN};
        saveUiLayout();
    };
    if (ui::Node* n = root->find("map.zoom_in")) n->onClick = [zoom]
    { zoom(-1); };
    if (ui::Node* n = root->find("map.zoom_out")) n->onClick = [zoom]
    { zoom(1); };
    m_map.dirty = true; // a reloaded theme lost the image
}

void ClientApp::updateMinimap(double t)
{
    ui::Node* root = m_ui.screen("minimap");
    if (!root) return;
    m_ui.show("minimap", m_map.shown);
    if (!m_map.shown) return;
    m_map.zoom = std::clamp(m_map.zoom, 0, kZoomCount - 1);
    const float bpp = kZooms[m_map.zoom];
    const glm::vec3 feet = m_world ? rawFeet() : glm::vec3(0.0f);

    // A new world (realm change, reconnect) or a new dungeon floor band starts over.
    const bool dungeon = m_game.inDungeon;
    const i32 ceiling = dungeon ? floorDiv(floorToInt(feet.y), 4) * 4 + 7 : INT32_MAX;
    const u64 seed = m_world ? m_world->seed() : 0;
    const u64 resets = m_world ? m_world->resets() : 0;
    if (m_map.world != m_world.get() || m_map.seed != seed || m_map.inDungeon != dungeon || m_map.worldResets != resets)
    {
        m_map.world = m_world.get();
        m_map.seed = seed;
        m_map.worldResets = resets;
        m_map.inDungeon = dungeon;
        m_map.tiles.clear();
        m_map.sources.clear();
        m_map.pois.clear();
        m_map.poiCentre = {INT32_MIN, INT32_MIN};
        m_map.dirty = true;
    }
    if (ceiling != m_map.ceiling)
    {
        m_map.ceiling = ceiling;
        m_map.sources.clear(); // repaint (the old tiles show until then)
    }

    // Paint the columns that changed, nearest first within the budget.
    const ColumnCoord centre{floorDiv(floorToInt(feet.x), kChunkSize), floorDiv(floorToInt(feet.z), kChunkSize)};
    const i32 radius = static_cast<i32>(std::ceil(static_cast<float>(kMapPx) * 0.5f * bpp / static_cast<float>(kChunkSize))) + 1;
    if (m_world)
    {
        int budget = kTilesPerFrame;
        for (i32 ring = 0; ring <= radius && budget > 0; ++ring)
            for (i32 dz = -ring; dz <= ring && budget > 0; ++dz)
                for (i32 dx = -ring; dx <= ring && budget > 0; ++dx)
                {
                    if (std::max(std::abs(dx), std::abs(dz)) != ring) continue;
                    const ColumnCoord c{centre.x + dx, centre.z + dz};
                    auto col = m_world->column(c);
                    if (!col) continue;
                    auto west = m_world->column({c.x - 1, c.z});
                    auto north = m_world->column({c.x, c.z - 1});
                    auto& src = m_map.sources[c];
                    if (src.col == col && src.west == west && src.north == north) continue; // (a neighbour arriving fixes the edge)
                    m_map.tiles.set(c, paintMapTile(*col, west.get(), north.get(), m_map.ceiling));
                    src = {std::move(col), std::move(west), std::move(north)};
                    m_map.dirty = true;
                    --budget;
                }
        m_map.tiles.dropOutside(centre, radius + 2);
        std::erase_if(m_map.sources, [&](const auto& kv)
        { return std::abs(kv.first.x - centre.x) > radius + 2 || std::abs(kv.first.z - centre.z) > radius + 2; });
    }

    // Points of interest around (the overworld only; they're placed by the same generator).
    if (m_world && !dungeon && (centre.x != m_map.poiCentre.x || centre.z != m_map.poiCentre.z))
    {
        m_map.poiCentre = centre;
        m_map.pois = placementsAround(m_world->generator(), floorToInt(feet.x), floorToInt(feet.z), static_cast<i32>(kMapPx * bpp));
    }

    // Compose around the player, snapped to whole pixels so the ground doesn't shimmer.
    const float cx = std::floor(feet.x / bpp) * bpp, cz = std::floor(feet.z / bpp) * bpp;
    const bool moved = cx != m_map.cx || cz != m_map.cz;
    if ((m_map.dirty || moved || !m_ui.image("minimap")) && t >= m_map.nextCompose)
    {
        m_map.cx = cx;
        m_map.cz = cz;
        m_map.tiles.compose(cx, cz, bpp, kMapPx, kMapPx, kMapBackground, m_map.pixels);
        m_ui.setImagePixels("minimap", kMapPx, kMapPx, m_map.pixels.data());
        m_map.dirty = false;
        m_map.nextCompose = t + kComposeInterval;
    }

    if (ui::Node* n = root->find("map.title"))
    {
        if (dungeon) n->text = m_game.realmName;
        else if (!m_map.town.empty()) n->text = m_map.town;
        else if (m_world)
        {
            const auto& biomes = m_world->generator().data().biomes;
            const int b = m_world->generator().biomeAt(floorToInt(feet.x), floorToInt(feet.z));
            n->text = b >= 0 && b < static_cast<int>(biomes.size()) ? prettyName(biomes[static_cast<size_t>(b)].name) : "";
        }
        else n->text = "Meadow";
    }
    if (ui::Node* n = root->find("map.coords")) n->text = std::format("{}, {}", floorToInt(feet.x), floorToInt(feet.z));
    if (ui::Node* n = root->find("map.zoom_in")) n->enabled = m_map.zoom > 0;
    if (ui::Node* n = root->find("map.zoom_out")) n->enabled = m_map.zoom < kZoomCount - 1;
}

void ClientApp::updateTownUi(double t)
{
    // Which town's square the player stands in (the client generates the same towns as the server).
    std::string town, kind;
    u64 region = ~0ull;
    if (m_world && !m_game.inDungeon)
    {
        const TownPlanner& towns = m_world->generator().placer().towns();
        const glm::vec3 feet = rawFeet();
        const i32 x = floorToInt(feet.x), z = floorToInt(feet.z);
        if (towns.enabled())
            if (auto s = towns.siteInRegion(towns.regionOf(x), towns.regionOf(z)); s && x >= s->minX() && x <= s->maxX() && z >= s->minZ() && z <= s->maxZ())
            {
                region = (static_cast<u64>(static_cast<u32>(s->regionX)) << 32) | static_cast<u32>(s->regionZ);
                if (region == m_map.townRegion)
                {
                    town = m_map.town;
                    kind = m_map.townKind;
                }
                else if (auto plan = towns.planInRegion(s->regionX, s->regionZ); plan && plan->ok()) // (laid out already: its chunks are here)
                {
                    town = s->name;
                    kind = s->def ? s->def->name : std::string();
                }
            }
    }
    if (region != m_map.townRegion)
    {
        if (!town.empty()) m_map.townBanner = t + 5.0; // walking in
        m_map.townRegion = region;
    }
    m_map.town = town;
    m_map.townKind = kind;

    ui::Node* root = m_ui.screen("hud");
    if (!root) return;
    if (ui::Node* n = root->find("announce")) // Stage 16: a server announcement
    {
        n->visible = t < m_game.announceUntil && !m_game.announcement.empty();
        if (ui::Node* text = root->find("announce.text")) text->text = m_game.announcement;
    }
    ui::Node* banner = root->find("town.banner");
    if (!banner) return;
    banner->visible = t < m_map.townBanner && !m_map.town.empty();
    if (!banner->visible) return;
    const u32 a = static_cast<u32>(255.0 * std::clamp(m_map.townBanner - t, 0.0, 1.0));
    if (ui::Node* n = root->find("town.banner.name"))
    {
        n->text = m_map.town;
        n->color = 0xF2E6C800u | a;
    }
    if (ui::Node* n = root->find("town.banner.kind"))
    {
        n->text = m_map.townKind;
        n->color = 0xD8C8A000u | a;
    }
}

void ClientApp::drawMinimapMarkers(ui::DrawList& out, const ui::Rect& r)
{
    const float bpp = kZooms[std::clamp(m_map.zoom, 0, kZoomCount - 1)];
    const float k = r.w / (static_cast<float>(kMapPx) * bpp); // logical pixels per block
    const glm::vec2 mid{r.x + r.w * 0.5f, r.y + r.h * 0.5f};
    auto toMap = [&](float wx, float wz)
    { return mid + glm::vec2(wx - m_map.cx, wz - m_map.cz) * k; };
    auto inside = [&](glm::vec2 p, float margin)
    { return p.x >= r.x + margin && p.y >= r.y + margin && p.x <= r.x + r.w - margin && p.y <= r.y + r.h - margin; };
    auto disc = [&](glm::vec2 c, float radius, ui::Color col)
    {
        constexpr int kSegments = 10;
        for (int i = 0; i < kSegments; ++i)
        {
            const float a0 = static_cast<float>(i) / kSegments * 6.2831853f, a1 = static_cast<float>(i + 1) / kSegments * 6.2831853f;
            m_ui.drawTriangle(out, c, c + glm::vec2(std::cos(a0), std::sin(a0)) * radius, c + glm::vec2(std::cos(a1), std::sin(a1)) * radius, col);
        }
    };
    auto dot = [&](glm::vec2 p, float radius, ui::Color col)
    {
        disc(p, radius + 1.2f, 0x000000C0u);
        disc(p, radius, col);
    };

    // Points of interest.
    const u32 portal = m_ui.iconCodepoint("portal");
    for (const auto& poi : m_map.pois)
    {
        const glm::vec2 p = toMap(static_cast<float>(poi.minX) + poi.sizeX * 0.5f, static_cast<float>(poi.minZ) + poi.sizeZ * 0.5f);
        if (!inside(p, 4.0f)) continue;
        if (poi.stamp->meta.type == "dungeon_entrance" && portal)
        {
            std::string s;
            ui::appendUtf8(s, portal);
            const glm::vec2 sz = m_ui.measure("icons", s);
            m_ui.drawText(out, "icons", p - sz * 0.5f + glm::vec2(1.0f), s, 0x000000D0u);
            m_ui.drawText(out, "icons", p - sz * 0.5f, s, 0xB79CFFFFu);
        }
        else
        {
            const bool town = poi.stamp->meta.type == "village" || poi.stamp->meta.type == "outpost";
            const float s = town ? 4.0f : 3.0f;
            m_ui.drawRect(out, {p.x - s - 1.0f, p.y - s - 1.0f, s * 2.0f + 2.0f, s * 2.0f + 2.0f}, 0x000000C0u);
            m_ui.drawRect(out, {p.x - s, p.y - s, s * 2.0f, s * 2.0f}, town ? 0xF2D27AFFu : 0xB49A78FFu);
        }
    }

    // Quest area markers: translucent circle when inside the minimap, clamped badge on the edge when outside.
    if (!m_game.inDungeon && !m_worldMap.questAreas.empty())
    {
        auto ring = [&](glm::vec2 c, float radius, float thickness, ui::Color col)
        {
            constexpr int kSegments = 20;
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
        std::vector<std::string_view> edgeShown;
        for (const auto& qa : m_worldMap.questAreas)
        {
            const glm::vec2 p = toMap(qa.at.x, qa.at.y);
            const ui::Color borderCol = qa.turnIn ? 0xF2C230D0u : 0x5CC8F2D0u;
            const ui::Color badgeCol = qa.turnIn ? 0xF2C230FFu : 0x5CC8F2FFu;
            if (inside(p, 6.0f))
            {
                const float pxRadius = std::clamp(qa.radius * k, 10.0f, 38.0f);
                ring(p, pxRadius, 1.4f, borderCol);
                disc(p, 5.2f, 0x000000C8u);
                disc(p, 4.0f, badgeCol);
                m_ui.drawText(out, "small", p + glm::vec2(0.0f, -5.5f), std::string(1, qa.mark), 0x18140CFFu, ui::Align::Center);
            }
            else if (std::find(edgeShown.begin(), edgeShown.end(), qa.label) == edgeShown.end())
            {
                edgeShown.push_back(qa.label);
                const glm::vec2 clamped = glm::clamp(p, glm::vec2(r.x + 6.0f, r.y + 6.0f), glm::vec2(r.x + r.w - 6.0f, r.y + r.h - 6.0f));
                disc(clamped, 5.2f, 0x000000C8u);
                disc(clamped, 4.0f, badgeCol);
                m_ui.drawText(out, "small", clamped + glm::vec2(0.0f, -5.5f), std::string(1, qa.mark), 0x18140CFFu, ui::Align::Center);
            }
        }
    }

    // Creatures and players. Party members stay on the map's edge when they're further away.
    auto inParty = [&](net::NetId id)
    {
        if (!m_game.party) return false;
        for (const auto& m : m_game.party->members)
            if (m.entity == id && id != 0) return true;
        return false;
    };
    const ActiveQuest* tracked = !m_game.trackedQuest.empty() ? m_game.quests.find(m_game.trackedQuest) : nullptr;
    const QuestDef* trackedDef = tracked ? m_content.quests.find(tracked->id) : nullptr;
    std::vector<std::string_view> trackedKills;
    if (tracked && trackedDef)
        for (size_t i = 0; i < trackedDef->objectives.size(); ++i)
            if (trackedDef->objectives[i].kind == ObjectiveKind::Kill &&
                m_game.quests.count(*trackedDef, *tracked, i, &m_game.inv) < trackedDef->objectives[i].count)
                trackedKills.push_back(trackedDef->objectives[i].target);
    const net::NetId me = m_net.welcome() ? m_net.welcome()->entityId : 0;
    const u32 crown = m_ui.iconCodepoint("crown");
    for (const auto& [id, e] : m_remotes.entities())
    {
        if (id == me) continue;
        glm::vec2 p = toMap(e.current.position.x, e.current.position.z);
        const bool party = e.kind == net::EntityKind::Player && inParty(id);
        if (party) p = glm::clamp(p, glm::vec2(r.x + 4.0f, r.y + 4.0f), glm::vec2(r.x + r.w - 4.0f, r.y + r.h - 4.0f));
        else if (!inside(p, 2.0f)) continue;
        if (id == m_game.currentTarget) disc(p, 5.5f, 0xFFDC5AFFu);
        if (e.kind == net::EntityKind::Creature)
        {
            if (e.state & net::kStateDead) continue;
            // Stage 15: a rare is a gold crown (docs/COMBAT.md#rare-creatures).
            const CreatureDef* def = m_content.combat.creatureByHash(e.archetype);
            if (def && def->rare && crown)
            {
                std::string s;
                ui::appendUtf8(s, crown);
                const glm::vec2 sz = m_ui.measure("icons", s);
                m_ui.drawText(out, "icons", p - sz * 0.5f + glm::vec2(1.0f), s, 0x000000D0u);
                m_ui.drawText(out, "icons", p - sz * 0.5f, s, 0xFFCD3CFFu);
                continue;
            }
            if (!trackedKills.empty() && def &&
                std::find(trackedKills.begin(), trackedKills.end(), def->id) != trackedKills.end())
                disc(p, 4.4f, 0x5CC8F2D0u);
            dot(p, 2.2f, teamColour(true, 0xE0483CFFu));
        }
        else dot(p, party ? 3.2f : 2.6f, party ? teamColour(false, 0x5CDC6CFFu) : m_settings.on(Opt::TeamColours) ? 0xE8E8E8FFu :
                                                                                                                    0x8CC8FFFFu);
    }

    // The player: an arrow pointing where the character faces.
    const glm::vec2 c = m_world ? toMap(rawFeet().x, rawFeet().z) : mid;
    const glm::vec2 f{std::sin(m_yaw), -std::cos(m_yaw)};
    const glm::vec2 side{-f.y, f.x};
    const glm::vec2 tip = c + f * 7.0f, left = c - f * 4.5f + side * 5.0f, right = c - f * 4.5f - side * 5.0f, back = c - f * 2.0f;
    auto grow = [&](glm::vec2 p)
    { return c + (p - c) * 1.4f; }; // the dark outline
    m_ui.drawTriangle(out, grow(tip), grow(left), grow(back), 0x000000D0u);
    m_ui.drawTriangle(out, grow(tip), grow(back), grow(right), 0x000000D0u);
    m_ui.drawTriangle(out, tip, left, back, 0xFFE9A0FFu);
    m_ui.drawTriangle(out, tip, back, right, 0xE0B84AFFu);

    // North.
    m_ui.drawText(out, "small", {mid.x + 1.0f, r.y + 3.0f}, "N", 0x000000D0u, ui::Align::Center);
    m_ui.drawText(out, "small", {mid.x, r.y + 2.0f}, "N", 0xF2D27AFFu, ui::Align::Center);
}

} // namespace bq::client
