#pragma once
// World marks (docs/GAME_UI.md, "World marks"): screen-space shapes anchored to points in the
// world - quest marks over NPCs, target and telegraph rings, the duel ring. They are built with
// ImGui's ImDrawList API (fixed pixel size, ImGui's font, anti-aliased lines), but every vertex
// also carries the scene depth of the world point it marks. Renderer draws them after the colour
// grade in a pass that depth-tests against the world's depth buffer (no depth write, straight
// alpha), so walls, hills and blocks hide them like any other object.
#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <imgui.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

namespace bq::client
{

class WorldMarks
{
public:
    // A world point on screen: pixel position and its reversed-Z depth (1 near, 0 far).
    struct Point
    {
        ImVec2 pos;
        float depth;
    };

    WorldMarks() = default;
    WorldMarks(const WorldMarks&) = delete;
    WorldMarks& operator=(const WorldMarks&) = delete;
    ~WorldMarks() { release(); }

    // Call each frame after ImGui::NewFrame(), before adding marks.
    void begin()
    {
        if (!m_list) m_list = std::make_unique<ImDrawList>(ImGui::GetDrawListSharedData());
        m_list->_ResetForNewFrame();
        m_list->PushTexture(ImGui::GetIO().Fonts->TexRef);
        m_list->PushClipRect({0.0f, 0.0f}, ImGui::GetIO().DisplaySize, false);
        m_depth.clear();
    }

    // Before ImGui's context is destroyed: the list is registered with its shared data.
    void release()
    {
        if (m_list && ImGui::GetCurrentContext()) m_list.reset();
        else (void)m_list.release(); // the context (and its registry) is gone: nothing safe to unlink from
        m_depth.clear();
    }

    // Draw into this, then call fill() or fillNearest() to give the new vertices their depth.
    ImDrawList* list() { return m_list.get(); }
    const ImDrawList* list() const { return m_list.get(); }
    const std::vector<float>& depth() const { return m_depth; }
    bool empty() const { return !m_list || m_list->VtxBuffer.Size == 0; }

    // `p` projected by viewProj, pulled `pull` metres towards the eye first (at most half the
    // way): marks drawn just above or on a surface then win the depth test against it instead
    // of z-fighting, while anything really in front still hides them.
    static std::optional<Point> project(const glm::mat4& viewProj, const glm::vec3& eye, const glm::vec3& p, ImVec2 display,
        float pull = 0.0f)
    {
        const glm::vec4 clip = viewProj * glm::vec4(p, 1.0f);
        if (clip.w <= 0.1f) return std::nullopt;
        glm::vec3 q = p;
        const glm::vec3 toEye = eye - p;
        const float d = glm::length(toEye);
        if (pull > 0.0f && d > 1e-4f) q += toEye * (std::min(pull, d * 0.5f) / d);
        const glm::vec4 qc = viewProj * glm::vec4(q, 1.0f);
        const float z = qc.w > 1e-4f ? std::clamp(qc.z / qc.w, 0.0f, 1.0f) : 1.0f;
        return Point{{(clip.x / clip.w * 0.5f + 0.5f) * display.x, (1.0f - (clip.y / clip.w * 0.5f + 0.5f)) * display.y}, z};
    }

    // Every vertex added since the last fill sits at `depth`.
    void fill(float depth)
    {
        if (m_list) m_depth.resize(static_cast<size_t>(m_list->VtxBuffer.Size), depth);
    }

    // Vertices added since the last fill take the depth of the nearest of `pts` on screen (for
    // shapes spanning depths, such as a ring on the ground drawn as one polyline).
    void fillNearest(const Point* pts, int n)
    {
        if (!m_list || n <= 0) return fill(0.0f);
        const size_t from = m_depth.size();
        m_depth.resize(static_cast<size_t>(m_list->VtxBuffer.Size));
        for (size_t v = from; v < m_depth.size(); ++v)
        {
            const ImVec2 at = m_list->VtxBuffer[static_cast<int>(v)].pos;
            float best = 3.4e38f, z = pts[0].depth;
            for (int i = 0; i < n; ++i)
            {
                const float dx = pts[i].pos.x - at.x, dy = pts[i].pos.y - at.y, d2 = dx * dx + dy * dy;
                if (d2 < best)
                {
                    best = d2;
                    z = pts[i].depth;
                }
            }
            m_depth[v] = z;
        }
    }

private:
    std::unique_ptr<ImDrawList> m_list;
    std::vector<float> m_depth; // per vertex of m_list->VtxBuffer
};

} // namespace bq::client
