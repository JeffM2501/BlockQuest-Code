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

#include <algorithm>
#include <array>
#include <cmath>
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

// The sign's texture: the painted panel (the board less kPanelInset all round) with its outline and
// the name centred on it, RGBA8 sRGB, opaque. Empty when ImGui's font has no pixels to read.
std::vector<u8> bakeSign(const std::string& name, i32& w, i32& h)
{
    const float panelW = static_cast<float>(kBoardW) - 2.0f * kPanelInset, panelH = static_cast<float>(kBoardH) - 2.0f * kPanelInset;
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
        const float margin = (kMargin - kPanelInset) * kPixelsPerMetre;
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

} // namespace bq::client
