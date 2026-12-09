// Town signposts (docs/TOWNS.md, "Signposts"). Towns place town_sign parts by the roads that lead
// in; the client writes the town's generated name on both faces of each board. The name never
// travels: client and server lay out the same towns from the seed, so the client reads it from its
// own TownPlan. Each glyph is a quad of the ImGui font atlas mapped onto the board's projected
// corners, so the lettering sits on the board in perspective; a ray from the camera hides it when
// something stands in front, and it fades out with distance.
#include "ClientApp.h"

#include "bq/physics/VoxelCollision.h"
#include "bq/worldgen/TownPlanner.h"
#include "bq/worldgen/WorldGenerator.h"

#include <imgui.h>

#include <glm/geometric.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>

namespace bq::client
{

namespace
{

constexpr float kSignRange = 56.0f;    // lettering drawn within this distance
constexpr float kFadeFrom = 40.0f;     // ... fading out from here
constexpr float kGather = 160.0f;      // town plans this close are searched for signs
constexpr float kRegather = 32.0f;     // gathered again after the camera moves this far
constexpr float kBakeSize = 48.0f;     // font size the glyphs are rasterised at
constexpr float kMargin = 0.32f;       // metres of board kept clear around the name
constexpr float kPanelInset = 0.14f;   // the painted panel behind the name, inside the board's edge
constexpr float kStroke = 0.022f;      // metres: each glyph is drawn a little to each side (bolder)
// The board in the town_sign stamp: layers 3-4, the whole 5-wide, 1-deep part.
constexpr int kBoardY = 3, kBoardW = 5, kBoardH = 2;

std::optional<ImVec2> project(const FrameView& view, const glm::vec3& p, ImVec2 ds)
{
    const glm::vec4 clip = view.viewProj * glm::vec4(p, 1.0f);
    if (clip.w <= 0.1f) return std::nullopt;
    return ImVec2{(clip.x / clip.w * 0.5f + 0.5f) * ds.x, (1.0f - (clip.y / clip.w * 0.5f + 0.5f)) * ds.y};
}

} // namespace

void ClientApp::drawTownSigns(const FrameView& view)
{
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
    }
    if (m_signs.empty()) return;

    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    ImFontBaked* baked = ImGui::GetFont()->GetFontBaked(kBakeSize);
    if (!baked) return;
    const ImTextureRef atlas = ImGui::GetIO().Fonts->TexRef;
    const VoxelCollision collision(*m_world, &m_content.blockRegistry);
    const glm::vec3 up{0.0f, 1.0f, 0.0f};

    for (const auto& s : m_signs)
    {
        if (s.name.empty()) continue;
        const glm::vec3 toCam = cam - s.centre;
        const float dist = glm::length(toCam);
        if (dist > kSignRange || dist < 0.5f) continue;
        // The face the camera sees; skip it edge-on.
        glm::vec3 n{s.along.z, 0.0f, -s.along.x};
        if (glm::dot(n, toCam) < 0.0f) n = -n;
        if (glm::dot(n, toCam) < 0.12f * dist) continue;
        const glm::vec3 face = s.centre + n * 0.52f;
        // Hidden when something solid stands between the camera and the board.
        const glm::vec3 ray = face - cam;
        const float rayLen = glm::length(ray);
        if (auto hit = collision.raycast(cam, ray / rayLen, rayLen, true); hit && hit->distance < rayLen - 0.3f) continue;

        // Read left to right from where the camera stands.
        const glm::vec3 right = glm::cross(-n, up);
        float textW = 0.0f;
        for (const char ch : s.name)
            if (const ImFontGlyph* g = baked->FindGlyph(static_cast<ImWchar>(static_cast<unsigned char>(ch)))) textW += g->AdvanceX;
        const float lineH = baked->Size;
        if (textW <= 0.0f || lineH <= 0.0f) continue;
        const float scale = std::min((s.width - 2.0f * kMargin) / textW, (s.height - 2.0f * kMargin) / lineH); // metres per font pixel
        const glm::vec3 origin = face - right * (textW * scale * 0.5f) + up * (lineH * scale * 0.5f);
        const float fade = std::clamp((kSignRange - dist) / (kSignRange - kFadeFrom), 0.0f, 1.0f);
        const ImU32 ink = IM_COL32(40, 26, 16, static_cast<int>(240.0f * fade));

        // A painted panel behind the name, so the plank seams don't run through the letters.
        {
            const float hw = s.width * 0.5f - kPanelInset, hh = s.height * 0.5f - kPanelInset;
            const auto c1 = project(view, face - right * hw + up * hh, ds), c2 = project(view, face + right * hw + up * hh, ds);
            const auto c3 = project(view, face + right * hw - up * hh, ds), c4 = project(view, face - right * hw - up * hh, ds);
            if (!(c1 && c2 && c3 && c4)) continue;
            bg->AddQuadFilled(*c1, *c2, *c3, *c4, IM_COL32(226, 206, 160, static_cast<int>(225.0f * fade)));
            bg->AddQuad(*c1, *c2, *c3, *c4, IM_COL32(70, 46, 26, static_cast<int>(200.0f * fade)), 1.5f);
        }

        float pen = 0.0f;
        for (const char ch : s.name)
        {
            const ImFontGlyph* g = baked->FindGlyph(static_cast<ImWchar>(static_cast<unsigned char>(ch)));
            if (!g) continue;
            if (g->Visible)
            {
                for (const glm::vec2 o : {glm::vec2(-kStroke, 0.0f), glm::vec2(kStroke, 0.0f), glm::vec2(0.0f, kStroke), glm::vec2(0.0f, -kStroke)})
                {
                    auto at = [&](float gx, float gy)
                    { return origin + right * ((pen + gx) * scale + o.x) - up * (gy * scale + o.y); };
                    const auto p1 = project(view, at(g->X0, g->Y0), ds), p2 = project(view, at(g->X1, g->Y0), ds);
                    const auto p3 = project(view, at(g->X1, g->Y1), ds), p4 = project(view, at(g->X0, g->Y1), ds);
                    if (p1 && p2 && p3 && p4)
                        bg->AddImageQuad(atlas, *p1, *p2, *p3, *p4, {g->U0, g->V0}, {g->U1, g->V0}, {g->U1, g->V1}, {g->U0, g->V1}, ink);
                }
            }
            pen += g->AdvanceX;
        }
    }
}

} // namespace bq::client
