// Gather-node models (docs/ENGINEERING_GUIDE.md 5.1, "Node models"): a block whose `gather` names a
// `model` (coal pieces sticking out of coal ore) shows that model on every face open to the air.
// The mesher lists those blocks per chunk (MeshNode) with the sky light in front of each face;
// harvesting swaps the block for its `depleted` block, the chunk is meshed again and the pieces
// are gone. Models are authored standing on a top face: origin at the face's centre, +Y out.
#include "ClientApp.h"
#include "bq/world/VoxelShapes.h"

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>

namespace bq::client
{

namespace
{

constexpr float kNodeRange = 48.0f;   // node models drawn within this distance of the camera
constexpr u32 kNodeReserve = 1024;    // model instances left for whatever is added after the nodes

// Turns a model standing on +Y so it stands on face `f` (kFaceDir order).
glm::mat4 faceBasis(int f)
{
    const glm::mat4 id(1.0f);
    switch (f)
    {
        case 0: return glm::rotate(id, -glm::half_pi<float>(), {0.0f, 0.0f, 1.0f}); // +X
        case 1: return glm::rotate(id, glm::half_pi<float>(), {0.0f, 0.0f, 1.0f});  // -X
        case 3: return glm::rotate(id, glm::pi<float>(), {1.0f, 0.0f, 0.0f});       // -Y
        case 4: return glm::rotate(id, glm::half_pi<float>(), {1.0f, 0.0f, 0.0f});  // +Z
        case 5: return glm::rotate(id, -glm::half_pi<float>(), {1.0f, 0.0f, 0.0f}); // -Z
        default: return id;                                                          // +Y
    }
}

u32 cellHash(const glm::ivec3& c, int face)
{
    u32 h = static_cast<u32>(c.x) * 0x8DA6B343u ^ static_cast<u32>(c.y) * 0xD8163841u ^ static_cast<u32>(c.z) * 0xCB1AB31Fu ^
        static_cast<u32>(face) * 0x9E3779B9u;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    return h;
}

u8 channel(float v)
{
    return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

} // namespace

void ClientApp::addNodeModels(FrameView& view)
{
    if (!m_models || !m_world || !view.models) return;
    const glm::vec3 eye = view.cameraPos;

    struct Cand
    {
        float d2;
        const MeshNode* node;
    };
    std::vector<Cand> cands;
    for (const auto& [coord, nodes] : m_world->nodes())
    {
        const glm::vec3 centre(static_cast<float>(coord.x * kChunkSize + 16), static_cast<float>(coord.y * kChunkSize + 16),
            static_cast<float>(coord.z * kChunkSize + 16));
        if (glm::length(centre - eye) > kNodeRange + 28.0f) continue;
        for (const auto& n : nodes)
        {
            const glm::vec3 p = glm::vec3(n.cell) + 0.5f;
            const glm::vec3 d = p - eye;
            const float d2 = glm::dot(d, d);
            if (d2 > kNodeRange * kNodeRange) continue;
            if ((view.viewProj * glm::vec4(p, 1.0f)).w < -1.0f) continue; // well behind the camera
            cands.push_back({d2, &n});
        }
    }
    if (cands.empty()) return;
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b)
    { return a.d2 < b.d2; });

    const model::ModelAtlas* atlas = m_modelAtlas ? &*m_modelAtlas : nullptr;
    for (const auto& c : cands)
    {
        const MeshNode& n = *c.node;
        const auto& def = m_content.blockRegistry.def(n.material);
        if (!def.gather || def.gather->model.empty()) continue;
        const model::Model* m = m_models->model(def.gather->model);
        if (!m) continue;
        auto [it, fresh] = m_partMats.try_emplace(m);
        if (fresh) model::evaluate(*m, nullptr, it->second); // nodes don't animate: their rest pose
        const glm::vec3 centre = glm::vec3(n.cell) + 0.5f;
        const bool jiggle = view.jiggleBlock && n.cell == view.jiggleCell; // moves with its block
        for (int f = 0; f < kFaceCount; ++f)
        {
            if (!(n.faces & (1u << f))) continue;
            if (m_modelDraw.draws.size() + m->nodes.size() + kNodeReserve > kMaxModelInstances) return;
            const glm::vec3 normal(static_cast<float>(kFaceDir[static_cast<size_t>(f)][0]), static_cast<float>(kFaceDir[static_cast<size_t>(f)][1]),
                static_cast<float>(kFaceDir[static_cast<size_t>(f)][2]));
            // Each face gets its own quarter turn, so a vein doesn't repeat. (No mirroring: that
            // would turn the primitives' faces inside out.)
            const u32 h = cellHash(n.cell, f);
            const glm::mat4 spin = glm::rotate(glm::mat4(1.0f), glm::half_pi<float>() * static_cast<float>(h & 3u), {0.0f, 1.0f, 0.0f});
            glm::mat4 world = glm::translate(glm::mat4(1.0f), centre + normal * 0.5f) * faceBasis(f) * spin;
            if (jiggle) world = glm::translate(glm::mat4(1.0f), centre) * glm::scale(glm::mat4(1.0f), view.jiggleScale) * glm::translate(glm::mat4(1.0f), -centre) * world;

            // The model shader knows only sun and sky: darken by the face's sky light, as the
            // terrain does, and add the nearby point lights (torches, glowing blocks) by hand.
            const float sky = static_cast<float>(n.sky[static_cast<size_t>(f)]) / 15.0f;
            glm::vec3 light(0.16f + 0.84f * sky * sky);
            const glm::vec3 at = centre + normal * 0.6f;
            for (const auto& l : view.lights)
            {
                const glm::vec3 lp(l.posRadius[0], l.posRadius[1], l.posRadius[2]);
                const float r = l.posRadius[3];
                const float d = glm::length(lp - at);
                if (r <= 0.0f || d >= r) continue;
                const float k = (1.0f - d / r) * (1.0f - d / r) * l.colorIntensity[3];
                light += glm::vec3(l.colorIntensity[0], l.colorIntensity[1], l.colorIntensity[2]) * k;
            }
            const u32 tint = (static_cast<u32>(channel(light.r)) << 24) | (static_cast<u32>(channel(light.g)) << 16) |
                (static_cast<u32>(channel(light.b)) << 8) | 0xFFu;
            model::appendModel(m_modelDraw, *m, it->second, world, m->slotColors, atlas, tint);
        }
    }
}

// Harvesting: a hit lands every kHitPeriod seconds from the start, and each one makes the node
// bulge and wobble (squash and stretch), dying away before the next. Every axis stays >= 1 so the
// faces only ever move outward: the faces hidden against its neighbours aren't in the mesh, and
// shrinking would open gaps onto them. The voxel shader moves the block's faces, and
// addNodeModels moves its ore pieces the same way.
void ClientApp::setNodeJiggle(FrameView& view, double t) const
{
    constexpr double kHitPeriod = 0.5;
    const auto& g = m_game.gather;
    if (!g || g->state != net::GatherState::Active || !m_world) return;
    const glm::ivec3 cell{g->x, g->y, g->z};
    const Voxel v = m_world->voxelAt(cell.x, cell.y, cell.z);
    if (v.isEmpty() || !m_content.blockRegistry.def(v.material()).gather || !shapeGeom(v).isFullCube()) return;

    const float h = static_cast<float>(std::fmod(std::max(0.0, t - m_game.gatherStart), kHitPeriod));
    const float e = std::exp(-h * 8.0f);
    const float w = std::sin(h * 38.0f);
    const float side = 1.0f + e * (0.06f + 0.045f * w), up = 1.0f + e * (0.06f - 0.045f * w);
    view.jiggleBlock = true;
    view.jiggleCell = cell;
    view.jiggleScale = {side, up, side};
    view.jiggleMaterial = v.material();
}

} // namespace bq::client
