// Town signposts (docs/TOWNS.md, "Signposts"). Towns place town_sign parts by the roads that lead
// in; the client writes the town's generated name on both faces of each board. The name never
// travels: client and server lay out the same towns from the seed, so the client reads it from its
// own TownPlan. Each name is baked once into a texture (a painted panel with the name on it,
// rasterised from ImGui's font) and the renderer draws it on a quad just off each face of the
// board, in the world pass: it is depth-tested like the blocks around it, and lit and fogged.
#include "ClientApp.h"

#include "bq/worldgen/TownPlanner.h"
#include "bq/worldgen/WorldGenerator.h"

#include <imgui.h>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <unordered_set>

namespace bq::client
{

namespace
{

constexpr float kSignRange = 128.0f;      // faces drawn within this distance (fog hides them further out)
constexpr float kGather = 160.0f;         // town plans this close are searched for signs
constexpr float kRegather = 32.0f;        // gathered again after the camera moves this far
constexpr float kBakeSize = 96.0f;        // font size the glyphs are rasterised at
constexpr float kPixelsPerMetre = 128.0f; // sign texture resolution
constexpr float kMargin = 0.32f;          // metres of board kept clear around the name
constexpr float kPanelInset = 0.14f;      // the painted panel, inside the board's edge
constexpr float kBorder = 0.035f;         // metres: the panel's dark outline
constexpr float kStroke = 0.022f;         // metres: each glyph is drawn a little to each side (bolder)
constexpr float kFaceGap = 0.51f;         // the quad's distance from the board's middle (it is 1 m deep)
// The board in the town_sign stamp: layers 3-4, the whole 5-wide, 1-deep part.
constexpr int kBoardY = 3, kBoardW = 5, kBoardH = 2;

constexpr std::array<u8, 3> kPanel{226, 206, 160}, kOutline{70, 46, 26}, kInk{40, 26, 16};

// Glyph coverage (0..1) at atlas pixel (x, y), bilinear, clamped to the glyph's own rectangle.
float atlasCoverage(const ImTextureData& tex, float x, float y, float x0, float y0, float x1, float y1)
{
    x = std::clamp(x, x0, x1);
    y = std::clamp(y, y0, y1);
    const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y));
    const float fx = x - static_cast<float>(ix), fy = y - static_cast<float>(iy);
    auto at = [&](int px, int py) -> float
    {
        px = std::clamp(px, static_cast<int>(x0), static_cast<int>(x1));
        py = std::clamp(py, static_cast<int>(y0), static_cast<int>(y1));
        px = std::clamp(px, 0, tex.Width - 1);
        py = std::clamp(py, 0, tex.Height - 1);
        const unsigned char* p = tex.Pixels + (static_cast<size_t>(py) * static_cast<size_t>(tex.Width) + static_cast<size_t>(px)) * static_cast<size_t>(tex.BytesPerPixel);
        return static_cast<float>(tex.Format == ImTextureFormat_Alpha8 ? p[0] : p[3]) / 255.0f;
    };
    const float top = at(ix, iy) * (1.0f - fx) + at(ix + 1, iy) * fx;
    const float bottom = at(ix, iy + 1) * (1.0f - fx) + at(ix + 1, iy + 1) * fx;
    return top * (1.0f - fy) + bottom * fy;
}

// A board's size and the room kept round its lettering (metres).
struct BoardShape
{
    float width = static_cast<float>(kBoardW), height = static_cast<float>(kBoardH);
    float inset = kPanelInset, margin = kMargin;
};

// The sign's texture: the painted panel (the board less its inset all round) with its outline and
// the name centred on it, RGBA8 sRGB, opaque. Empty when ImGui's font has no pixels to read.
std::vector<u8> bakeSign(const std::string& name, i32& w, i32& h, const BoardShape& board = {})
{
    const float panelW = board.width - 2.0f * board.inset, panelH = board.height - 2.0f * board.inset;
    w = static_cast<i32>(std::lround(panelW * kPixelsPerMetre));
    h = static_cast<i32>(std::lround(panelH * kPixelsPerMetre));
    ImFontBaked* baked = ImGui::GetFont()->GetFontBaked(kBakeSize);
    if (!baked) return {};
    // Find every glyph first: a glyph found for the first time is rasterised into the atlas.
    float textW = 0.0f;
    for (const char ch : name)
        if (const ImFontGlyph* g = baked->FindGlyph(static_cast<ImWchar>(static_cast<unsigned char>(ch)))) textW += g->AdvanceX;
    const ImTextureData* tex = ImGui::GetIO().Fonts->TexData;
    if (!tex || !tex->Pixels) return {};

    // Coverage of the name, in texture pixels.
    const size_t count = static_cast<size_t>(w) * static_cast<size_t>(h);
    std::vector<float> ink(count, 0.0f);
    const float lineH = baked->Size;
    if (textW > 0.0f && lineH > 0.0f)
    {
        const float margin = (board.margin - board.inset) * kPixelsPerMetre;
        const float scale = std::min((static_cast<float>(w) - 2.0f * margin) / textW, (static_cast<float>(h) - 2.0f * margin) / lineH); // texture px per font px
        const float ox = (static_cast<float>(w) - textW * scale) * 0.5f, oy = (static_cast<float>(h) - lineH * scale) * 0.5f;
        const float stroke = kStroke * kPixelsPerMetre;
        const std::array<std::array<float, 2>, 5> offsets{{{0.0f, 0.0f}, {-stroke, 0.0f}, {stroke, 0.0f}, {0.0f, -stroke}, {0.0f, stroke}}};
        const float texW = static_cast<float>(tex->Width), texH = static_cast<float>(tex->Height);
        float pen = 0.0f;
        for (const char ch : name)
        {
            const ImFontGlyph* g = baked->FindGlyph(static_cast<ImWchar>(static_cast<unsigned char>(ch)));
            if (!g) continue;
            if (g->Visible && g->X1 > g->X0 && g->Y1 > g->Y0)
            {
                // The glyph's texels in the atlas (first and last), and atlas texels per font pixel.
                const float ax0 = g->U0 * texW, ay0 = g->V0 * texH;
                const float ax1 = g->U1 * texW - 1.0f, ay1 = g->V1 * texH - 1.0f;
                const float sx = (g->U1 - g->U0) * texW / (g->X1 - g->X0), sy = (g->V1 - g->V0) * texH / (g->Y1 - g->Y0);
                const int px0 = std::max(0, static_cast<int>(std::floor(ox + (pen + g->X0) * scale - stroke)) - 1);
                const int px1 = std::min(w - 1, static_cast<int>(std::ceil(ox + (pen + g->X1) * scale + stroke)) + 1);
                const int py0 = std::max(0, static_cast<int>(std::floor(oy + g->Y0 * scale - stroke)) - 1);
                const int py1 = std::min(h - 1, static_cast<int>(std::ceil(oy + g->Y1 * scale + stroke)) + 1);
                for (int py = py0; py <= py1; ++py)
                    for (int px = px0; px <= px1; ++px)
                    {
                        float c = 0.0f;
                        for (const auto& o : offsets)
                        {
                            const float fx = (static_cast<float>(px) + 0.5f - o[0] - ox) / scale - pen;
                            const float fy = (static_cast<float>(py) + 0.5f - o[1] - oy) / scale;
                            if (fx < g->X0 || fx > g->X1 || fy < g->Y0 || fy > g->Y1) continue;
                            c = std::max(c, atlasCoverage(*tex, ax0 + (fx - g->X0) * sx - 0.5f, ay0 + (fy - g->Y0) * sy - 0.5f, ax0, ay0, ax1, ay1));
                        }
                        float& dst = ink[static_cast<size_t>(py) * static_cast<size_t>(w) + static_cast<size_t>(px)];
                        dst = std::max(dst, c);
                    }
            }
            pen += g->AdvanceX;
        }
    }

    std::vector<u8> rgba(count * 4);
    const float border = kBorder * kPixelsPerMetre;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            const float edge = std::min(std::min(static_cast<float>(x) + 0.5f, static_cast<float>(w - x) - 0.5f),
                std::min(static_cast<float>(y) + 0.5f, static_cast<float>(h - y) - 0.5f));
            const float outline = std::clamp(border - edge + 0.5f, 0.0f, 1.0f);
            const size_t i = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
            const float c = ink[i];
            for (size_t ch = 0; ch < 3; ++ch)
            {
                float v = static_cast<float>(kPanel[ch]) + (static_cast<float>(kOutline[ch]) - static_cast<float>(kPanel[ch])) * outline;
                v += (static_cast<float>(kInk[ch]) - v) * c;
                rgba[i * 4 + ch] = static_cast<u8>(std::lround(v));
            }
            rgba[i * 4 + 3] = 255;
        }
    return rgba;
}

} // namespace

void ClientApp::updateTownSigns(FrameView& view)
{
    m_signDraws.clear();
    view.signs = nullptr;
    if (!m_world || m_game.inDungeon) return;
    const glm::vec3 cam = view.cameraPos;

    if (glm::length(glm::vec2(cam.x - m_signsAt.x, cam.z - m_signsAt.y)) > kRegather)
    {
        m_signsAt = {cam.x, cam.z};
        m_signs.clear();
        const TownPlanner& towns = m_world->generator().placer().towns();
        if (towns.enabled())
        {
            const i32 x = static_cast<i32>(std::floor(cam.x)), z = static_cast<i32>(std::floor(cam.z)), r = static_cast<i32>(kGather);
            for (const auto& plan : towns.plansTouching(x - r, z - r, x + r, z + r))
            {
                if (!plan || !plan->ok()) continue;
                for (const auto& part : plan->parts)
                {
                    if (!part.stamp || part.stamp->meta.id != "town_sign") continue;
                    // The board's end cells, in the world: their line gives the board's direction.
                    const glm::vec3 a = glm::vec3(part.toWorld({0, kBoardY, 0})) + 0.5f;
                    const glm::vec3 b = glm::vec3(part.toWorld({kBoardW - 1, kBoardY, 0})) + 0.5f;
                    TownSignBoard s;
                    s.along = glm::normalize(glm::vec3(b.x - a.x, 0.0f, b.z - a.z));
                    s.centre = (a + b) * 0.5f + glm::vec3(0.0f, static_cast<float>(kBoardH) * 0.5f - 0.5f, 0.0f);
                    s.width = static_cast<float>(kBoardW);
                    s.height = static_cast<float>(kBoardH);
                    s.name = plan->site.name;
                    m_signs.push_back(std::move(s));
                }
            }
        }
        // Textures of towns no longer near are released; they are baked again on the way back.
        std::unordered_set<std::string> near;
        for (const auto& s : m_signs) near.insert(s.name);
        for (auto it = m_signTextures.begin(); it != m_signTextures.end();)
        {
            if (near.contains(it->first)) ++it;
            else
            {
                m_renderer.releaseSignTexture(it->second);
                it = m_signTextures.erase(it);
            }
        }
    }

    const glm::vec3 up{0.0f, 1.0f, 0.0f};
    const float hw = static_cast<float>(kBoardW) * 0.5f - kPanelInset, hh = static_cast<float>(kBoardH) * 0.5f - kPanelInset;
    for (const auto& s : m_signs)
    {
        if (s.name.empty() || glm::length(cam - s.centre) > kSignRange) continue;
        auto tex = m_signTextures.find(s.name);
        if (tex == m_signTextures.end())
        {
            // Baked once per name, the first frame it is in range (0: baking failed; not retried).
            i32 w = 0, h = 0;
            const std::vector<u8> rgba = bakeSign(s.name, w, h);
            tex = m_signTextures.emplace(s.name, rgba.empty() ? 0u : m_renderer.createSignTexture(rgba.data(), w, h)).first;
        }
        if (tex->second == 0) continue;
        // Both faces; each reads left to right from its own side (the far one is culled).
        const glm::vec3 n{s.along.z, 0.0f, -s.along.x};
        for (const glm::vec3 face : {n, -n})
        {
            SignDraw d;
            d.centre = s.centre + face * kFaceGap;
            d.right = glm::cross(up, face) * hw; // the reader's right: cross(right, up) is the face
            d.up = up * hh;
            d.texture = tex->second;
            m_signDraws.push_back(d);
        }
    }
    if (!m_signDraws.empty()) view.signs = &m_signDraws;
}

// ---- Bazaar stalls in the world (Stage 13 milestone 8; docs/SOCIAL.md "Bazaar stalls") ---------
// Every bazaar_stall part near the camera is found in the town plan, as the signposts are: its
// stall merchant's npc_anchor names it, a stall_sign marker is where its sign hangs (facing the
// part's front, its local +z), and stall_display markers are the counter's cells. The server says
// which stalls are rented, by whom and with what (StallShow); the rest read "For Rent".

namespace
{
constexpr float kStallRange = 96.0f;  // stall signs drawn within this distance
constexpr float kGoodsRange = 64.0f;  // goods on the counters within this
constexpr float kStallGather = 160.0f;
constexpr BoardShape kStallBoard{4.0f, 0.8f, 0.06f, 0.14f};
constexpr float kStallSignLift = 0.6f; // the sign's centre above its marker cell's floor
constexpr float kGoodMax = 0.6f;       // a good's size on the counter when there is room
constexpr float kGoodSpin = 0.6f;      // radians a second: models turn on the counter
constexpr const char* kForRent = "For Rent";
} // namespace

u32 ClientApp::stallGoodTexture(const SlotContent& c)
{
    // A card's picture: the item's own icon (a part's, tinted with its material, as in the bag), or
    // a swatch of its colour when it has none (no file, or a file that doesn't load).
    const ItemDatabase& db = m_content.items;
    std::string file;
    u32 tint = 0xFFFFFFFFu, color = 0x8A8A8AFFu;
    if (const auto* st = std::get_if<ItemStack>(&c))
    {
        const MaterialDef* m = db.material(st->variant);
        if (const StackItemDef* d = db.item(st->item))
        {
            file = d->id;
            color = m ? m->color : d->color;
        }
        else if (db.part(st->item))
        {
            file = "part_" + st->item;
            if (m) tint = color = m->color | 0xFFu;
        }
    }
    else if (const auto* g = std::get_if<GearInstance>(&c))
    {
        if (!g->parts.empty())
            if (const MaterialDef* m = db.material(g->parts.front().material)) color = m->color;
    }
    color |= 0xFFu;
    const std::string key = file.empty() ? std::format("swatch:{:08x}", color) : std::format("{}:{:08x}", file, tint);
    if (const auto it = m_stallGoodTextures.find(key); it != m_stallGoodTextures.end()) return it->second;
    u32 tex = 0;
    if (!file.empty())
        if (auto bytes = m_assets.vfs.read("assets:/textures/items/" + file + ".png"))
            if (auto img = decodePng(*bytes, file); img && !img->rgba.empty())
            {
                std::vector<u8>& px = img->rgba;
                if (tint != 0xFFFFFFFFu)
                {
                    const u32 tr = (tint >> 24) & 0xFFu, tg = (tint >> 16) & 0xFFu, tb = (tint >> 8) & 0xFFu;
                    for (size_t i = 0; i + 3 < px.size(); i += 4)
                    {
                        if (px[i + 3] == 0 || (px[i] <= 40 && px[i + 1] <= 40 && px[i + 2] <= 40)) continue; // keep the ink outline
                        px[i] = static_cast<u8>((px[i] * tr + 127u) / 255u);
                        px[i + 1] = static_cast<u8>((px[i + 1] * tg + 127u) / 255u);
                        px[i + 2] = static_cast<u8>((px[i + 2] * tb + 127u) / 255u);
                    }
                }
                tex = m_renderer.createSignTexture(px.data(), img->width, img->height);
            }
    if (tex == 0) // no icon (or none drawn yet): a swatch
    {
        // A small painted tile: the colour, inside a dark rim.
        constexpr i32 kTile = 16;
        std::vector<u8> px(static_cast<size_t>(kTile) * kTile * 4);
        for (i32 y = 0; y < kTile; ++y)
            for (i32 x = 0; x < kTile; ++x)
            {
                const bool rim = x < 2 || y < 2 || x >= kTile - 2 || y >= kTile - 2;
                u8* o = &px[(static_cast<size_t>(y) * kTile + static_cast<size_t>(x)) * 4];
                for (int ch = 0; ch < 3; ++ch)
                {
                    const u32 v = (color >> (24 - 8 * ch)) & 0xFFu;
                    o[ch] = static_cast<u8>(rim ? v / 3 : v);
                }
                o[3] = 255;
            }
        tex = m_renderer.createSignTexture(px.data(), kTile, kTile);
    }
    m_stallGoodTextures[key] = tex;
    return tex;
}

void ClientApp::stallDemo()
{
    if (m_game.stallShow.empty())
    {
        // Every stall but the first rented, with 1 to 12 goods from a sample list.
        const std::vector<SlotContent> samples{
            ItemStack{"hide", "", 4},
            GearInstance{1, "sword", {{"blade", "blade", "iron"}, {"hilt", "hilt", "oak"}, {"guard", "guard", "iron"}}},
            ItemStack{"coal", "", 10},
            ItemStack{"copper_ingot", "", 5},
            GearInstance{2, "helm", {{"shell", "helm_shell", "iron"}, {"lining", "lining", "leather"}}},
            ItemStack{"minor_healing_potion", "", 3},
            ItemStack{"flax", "", 8},
            ItemStack{"amethyst_shard", "", 2},
            GearInstance{3, "boots", {{"soles", "boot_soles", "leather"}, {"lining", "lining", "linen"}}},
            ItemStack{"clay", "", 6},
            ItemStack{"copper_ore", "", 12},
            ItemStack{"bone_dust", "", 4},
        };
        const char* names[] = {"Mara Fenwick", "Old Tobin", "Ysolde", "Brannoc", "Pell & Daughters", "Quill", "Hestia Vane", "Dunmore"};
        for (size_t i = 1; i < m_stallSpots.size(); ++i)
        {
            net::StallShow::Stall s;
            s.anchor = m_stallSpots[i].anchor;
            s.renter = names[(i - 1) % std::size(names)];
            const size_t n = 1 + (i * 5) % samples.size();
            for (size_t g = 0; g < n; ++g) s.goods.push_back(samples[(g + i) % samples.size()]);
            m_game.stallShow.push_back(std::move(s));
        }
    }
    if (!m_stallDemoPlaced && m_stallSpots.size() > 1)
    {
        // In front of a rented stall, facing its counter.
        m_stallDemoPlaced = true;
        const BazaarStallSpot& s = m_stallSpots[1];
        const glm::vec3 at = glm::vec3(s.anchor) + glm::vec3(0.5f, 0.0f, 0.5f) + s.front * 4.0f;
        spawnAt(at.x, at.z);
        const glm::vec3 look = -s.front;
        m_yaw = std::atan2(look.x, -look.z);
        m_pitch = glm::radians(-14.0f);
    }
}

void ClientApp::updateBazaarStalls(FrameView& view)
{
    if (!m_world || m_game.inDungeon) return;
    const glm::vec3 cam = view.cameraPos;
    const glm::vec3 up{0.0f, 1.0f, 0.0f};

    if (glm::length(glm::vec2(cam.x - m_stallsAt.x, cam.z - m_stallsAt.y)) > kRegather)
    {
        m_stallsAt = {cam.x, cam.z};
        m_stallSpots.clear();
        const TownPlanner& towns = m_world->generator().placer().towns();
        if (towns.enabled())
        {
            const i32 x = static_cast<i32>(std::floor(cam.x)), z = static_cast<i32>(std::floor(cam.z)), r = static_cast<i32>(kStallGather);
            for (const auto& plan : towns.plansTouching(x - r, z - r, x + r, z + r))
            {
                if (!plan || !plan->ok()) continue;
                for (const auto& part : plan->parts)
                {
                    if (!part.stamp) continue;
                    const auto markers = part.markers(); // world cells, in the stamp's order
                    BazaarStallSpot spot;
                    bool stall = false;
                    std::vector<std::pair<glm::ivec3, glm::ivec3>> displays; // local cell, world cell
                    for (size_t i = 0; i < markers.size() && i < part.stamp->meta.markers.size(); ++i)
                    {
                        const auto& m = markers[i];
                        if (m.type == StampMarkerType::NpcAnchor)
                        {
                            if (const VendorDef* v = m_content.items.vendor(m.tag); v && v->stall)
                            {
                                spot.anchor = m.pos;
                                stall = true;
                            }
                        }
                        else if (m.type == StampMarkerType::Custom && m.tag == "stall_sign")
                        {
                            spot.signCentre = glm::vec3(m.pos) + glm::vec3(0.5f, kStallSignLift, 0.5f);
                            spot.hasSign = true;
                        }
                        else if (m.type == StampMarkerType::Custom && m.tag == "stall_display")
                            displays.emplace_back(part.stamp->meta.markers[i].pos, m.pos);
                    }
                    if (!stall) continue;
                    const glm::vec3 o = part.toWorldF({0.0f, 0.0f, 0.0f});
                    spot.along = glm::normalize(part.toWorldF({1.0f, 0.0f, 0.0f}) - o);
                    spot.front = glm::normalize(part.toWorldF({0.0f, 0.0f, 1.0f}) - o);
                    // The counter left to right (the part's own x), each good resting on its cell's block.
                    std::sort(displays.begin(), displays.end(), [](const auto& a, const auto& b)
                    { return a.first.x != b.first.x ? a.first.x < b.first.x : a.first.z < b.first.z; });
                    for (const auto& [local, cell] : displays)
                    {
                        const Voxel v = part.voxelAt(cell.x, cell.y, cell.z);
                        const float top = v.bits == kStampKeepVoxel.bits ? 0.0f : v.topHeight();
                        spot.counter.push_back(glm::vec3(cell) + glm::vec3(0.5f, top, 0.5f));
                    }
                    m_stallSpots.push_back(std::move(spot));
                }
            }
        }
        // Sign textures no stall near here shows are released (baked again when needed).
        std::unordered_set<std::string> wanted{kForRent};
        for (const auto& s : m_game.stallShow) wanted.insert(s.renter);
        for (auto it = m_stallSignTextures.begin(); it != m_stallSignTextures.end();)
        {
            if (wanted.contains(it->first) && !m_stallSpots.empty()) ++it;
            else
            {
                m_renderer.releaseSignTexture(it->second);
                it = m_stallSignTextures.erase(it);
            }
        }
    }
    if (m_stallSpots.empty()) return;
    if (m_stallDemo && !m_online) stallDemo();

    // A double-sided card: a quad centred at `c`, half `hw` wide and `hh` tall, facing `face` and its back.
    auto card = [&](const glm::vec3& c, const glm::vec3& face, float hw, float hh, u32 tex, float gap)
    {
        for (const glm::vec3 f : {face, -face})
        {
            SignDraw d;
            d.centre = c + f * gap;
            d.right = glm::cross(up, f) * hw;
            d.up = up * hh;
            d.texture = tex;
            m_signDraws.push_back(d);
        }
    };
    const model::ModelAtlas* atlas = m_modelAtlas ? &*m_modelAtlas : nullptr;
    const float spin = static_cast<float>(std::fmod(m_frameTime * kGoodSpin, 6.283185307179586));
    for (const auto& spot : m_stallSpots)
    {
        const net::StallShow::Stall* shown = nullptr;
        for (const auto& s : m_game.stallShow)
            if (s.anchor == spot.anchor) shown = &s;
        if (spot.hasSign && glm::length(cam - spot.signCentre) <= kStallRange)
        {
            const std::string text = shown ? shown->renter : std::string(kForRent);
            auto tex = m_stallSignTextures.find(text);
            if (tex == m_stallSignTextures.end())
            {
                i32 w = 0, h = 0;
                const std::vector<u8> rgba = bakeSign(text, w, h, kStallBoard);
                tex = m_stallSignTextures.emplace(text, rgba.empty() ? 0u : m_renderer.createSignTexture(rgba.data(), w, h)).first;
            }
            if (tex->second != 0)
                card(spot.signCentre, spot.front, kStallBoard.width * 0.5f - kStallBoard.inset, kStallBoard.height * 0.5f - kStallBoard.inset, tex->second, 0.01f);
        }
        if (!shown || shown->goods.empty() || spot.counter.empty()) continue;
        if (glm::length(cam - spot.counter[spot.counter.size() / 2]) > kGoodsRange) continue;

        // The goods spread evenly along the counter, as large as there is room for.
        const size_t n = shown->goods.size(), cells = spot.counter.size();
        const float size = std::min(kGoodMax, 0.9f * static_cast<float>(cells) / static_cast<float>(n));
        for (size_t i = 0; i < n; ++i)
        {
            const float t = (static_cast<float>(i) + 0.5f) * static_cast<float>(cells) / static_cast<float>(n);
            const size_t k = std::min(cells - 1, static_cast<size_t>(t));
            const glm::vec3 at = spot.counter[k] + spot.along * (t - static_cast<float>(k) - 0.5f);
            const SlotContent& item = shown->goods[i];

            // Gear and parts with models stand as themselves, turning slowly.
            std::vector<std::pair<const model::Model*, u32>> parts; // model, material colour
            if (m_useModels && m_models)
            {
                const ItemDatabase& db = m_content.items;
                auto add = [&](const PartDef* pd, const MaterialDef* mat)
                {
                    if (!pd || pd->model.empty()) return;
                    if (const model::Model* pm = m_models->model(pd->model)) parts.emplace_back(pm, mat ? mat->color | 0xFFu : 0u);
                };
                if (const auto* g = std::get_if<GearInstance>(&item))
                    for (const auto& gp : g->parts) add(db.part(gp.part), db.material(gp.material));
                else if (const auto* st = std::get_if<ItemStack>(&item); st && !db.item(st->item))
                    add(db.part(st->item), db.material(st->variant));
            }
            if (!parts.empty())
            {
                glm::vec3 lo{1e9f}, hi{-1e9f};
                for (const auto& [pm, _] : parts)
                {
                    lo = glm::min(lo, pm->boundsMin);
                    hi = glm::max(hi, pm->boundsMax);
                }
                const glm::vec3 ext = hi - lo;
                const float big = std::max(ext.x, std::max(ext.y, ext.z));
                if (big > 1e-4f)
                {
                    const float s = size / big;
                    const glm::vec3 pivot{(lo.x + hi.x) * 0.5f, lo.y, (lo.z + hi.z) * 0.5f};
                    const glm::mat4 world = glm::translate(glm::mat4(1.0f), at) * glm::rotate(glm::mat4(1.0f), spin + static_cast<float>(i), up) *
                        glm::scale(glm::mat4(1.0f), glm::vec3(s)) * glm::translate(glm::mat4(1.0f), -pivot);
                    for (const auto& [pm, matColor] : parts)
                    {
                        if (m_modelDraw.draws.size() + pm->nodes.size() > kMaxModelInstances) break;
                        auto [pit, fresh] = m_partMats.try_emplace(pm);
                        if (fresh) model::evaluate(*pm, nullptr, pit->second);
                        auto colors = pm->slotColors;
                        if (matColor) colors[static_cast<size_t>(model::MaterialSlot::Material)] = matColor;
                        model::appendModel(m_modelDraw, *pm, pit->second, world, colors, atlas, 0xFFFFFFFFu);
                    }
                    continue;
                }
            }
            // Anything else: its icon on a card standing on the counter, facing the customers.
            if (const u32 tex = stallGoodTexture(item))
                card(at + up * (size * 0.5f), spot.front, size * 0.5f, size * 0.5f, tex, 0.005f);
        }
    }
    if (!m_signDraws.empty()) view.signs = &m_signDraws;
}

} // namespace bq::client
