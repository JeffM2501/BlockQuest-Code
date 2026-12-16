// Gather-node models (docs/ENGINEERING_GUIDE.md 5.1, "Node models"): a block whose `gather` names a
// `model` (coal pieces sticking out of coal ore) shows that model on every face open to the air.
// The mesher lists those blocks per chunk (MeshNode) with the sky light in front of each face;
// harvesting swaps the block for its `depleted` block, the chunk is meshed again and the pieces
// are gone. Models are authored standing on a top face: origin at the face's centre, +Y out.
//
// Model blocks (render "model": fences, benches) are listed the same way: their model stands on
// the cell's floor, turned to the voxel's orientation, with `connect.model` drawn toward each
// joined side. Both kinds share the instance budget, nearest first.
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
constexpr float kModelBlockRange = 96.0f; // model blocks (fences) are part of the scenery: further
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

u32 mulRgba(u32 a, u32 b)
{
    if (b == 0xFFFFFFFFu) return a;
    if (a == 0xFFFFFFFFu) return b;
    u32 out = 0;
    for (int s = 0; s < 32; s += 8)
    {
        const u32 ca = (a >> s) & 0xFFu;
        const u32 cb = (b >> s) & 0xFFu;
        out |= ((ca * cb + 127u) / 255u) << s;
    }
    return out;
}

} // namespace

void ClientApp::refreshNearbyStamps(const glm::vec3& eye)
{
    if (!m_world) return;
    if (glm::length(eye - m_nearbyStampOrigin) < 24.0f) return;
    m_nearbyStampOrigin = eye;
    const i32 cx = static_cast<i32>(std::floor(eye.x));
    const i32 cz = static_cast<i32>(std::floor(eye.z));
    constexpr i32 kReach = 128;
    m_nearbyStamps = m_world->generator().placer().placementsTouching(cx - kReach, cz - kReach, cx + kReach, cz + kReach);
}

void ClientApp::addNodeModels(FrameView& view)
{
    if (!m_models || !m_world || !view.models) return;
    const glm::vec3 eye = view.cameraPos;
    refreshNearbyStamps(eye);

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
        if (glm::length(centre - eye) > kModelBlockRange + 28.0f) continue;
        for (const auto& n : nodes)
        {
            const glm::vec3 p = glm::vec3(n.cell) + 0.5f;
            const glm::vec3 d = p - eye;
            const float d2 = glm::dot(d, d);
            const float range = n.modelBlock ? kModelBlockRange : kNodeRange;
            if (d2 > range * range) continue;
            if ((view.viewProj * glm::vec4(p, 1.0f)).w < -1.0f) continue; // well behind the camera
            cands.push_back({d2, &n});
        }
    }
    if (cands.empty() && m_nearbyStamps.empty()) return;
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b)
    { return a.d2 < b.d2; });

    const model::ModelAtlas* atlas = m_modelAtlas ? &*m_modelAtlas : nullptr;
    // The model shader knows only sun and sky: darken by the sky light, as the terrain does, and
    // add the nearby point lights (torches, glowing blocks) by hand.
    auto tintAt = [&](const glm::vec3& at, u8 skyLevel)
    {
        const float sky = static_cast<float>(skyLevel) / 15.0f;
        glm::vec3 light(0.16f + 0.84f * sky * sky);
        for (const auto& l : view.lights)
        {
            const glm::vec3 lp(l.posRadius[0], l.posRadius[1], l.posRadius[2]);
            const float r = l.posRadius[3];
            const float d = glm::length(lp - at);
            if (r <= 0.0f || d >= r) continue;
            const float k = (1.0f - d / r) * (1.0f - d / r) * l.colorIntensity[3];
            light += glm::vec3(l.colorIntensity[0], l.colorIntensity[1], l.colorIntensity[2]) * k;
        }
        return (static_cast<u32>(channel(light.r)) << 24) | (static_cast<u32>(channel(light.g)) << 16) | (static_cast<u32>(channel(light.b)) << 8) | 0xFFu;
    };
    auto rest = [&](const model::Model& m) -> const std::vector<glm::mat4>&
    {
        auto [it, fresh] = m_partMats.try_emplace(&m);
        if (fresh) model::evaluate(m, nullptr, it->second); // not animated: the rest pose
        return it->second;
    };
    for (const auto& c : cands)
    {
        const MeshNode& n = *c.node;
        if (n.modelBlock)
        {
            const auto& def = m_content.blockRegistry.def(n.material);
            const model::Model* m = def.render == BlockRender::Model ? m_models->model(def.model) : nullptr;
            if (!m) continue;
            const model::Model* link = n.connect && !def.connectModel.empty() ? m_models->model(def.connectModel) : nullptr;
            const size_t need = m->nodes.size() + (link ? link->nodes.size() * 4 : 0);
            if (m_modelDraw.draws.size() + need + kNodeReserve > kMaxModelInstances) return;
            const glm::vec3 floor = glm::vec3(n.cell) + glm::vec3(0.5f, 0.0f, 0.5f);
            const u32 tint = tintAt(floor + glm::vec3(0.0f, 0.6f, 0.0f), n.sky[0]);
            // Orientation N/E/S/W: a quarter turn clockwise (seen from above) per step, -Z to +X.
            auto turn = [&](int quarter)
            { return glm::translate(glm::mat4(1.0f), floor) * glm::rotate(glm::mat4(1.0f), -glm::half_pi<float>() * static_cast<float>(quarter), {0.0f, 1.0f, 0.0f}); };
            model::appendModel(m_modelDraw, *m, rest(*m), turn(static_cast<int>(n.orient)), m->slotColors, atlas, tint);
            if (link)
                for (int s = 0; s < 4; ++s)
                    if (n.connect & (1u << s)) model::appendModel(m_modelDraw, *link, rest(*link), turn(s), link->slotColors, atlas, tint);
            continue;
        }
        const auto& def = m_content.blockRegistry.def(n.material);
        if (!def.gather || def.gather->model.empty()) continue;
        const model::Model* m = m_models->model(def.gather->model);
        if (!m) continue;
        const std::vector<glm::mat4>& mats = rest(*m);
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

            const u32 tint = tintAt(centre + normal * 0.6f, n.sky[static_cast<size_t>(f)]);
            model::appendModel(m_modelDraw, *m, mats, world, m->slotColors, atlas, tint);
        }
    }

    // Stamp decorations (tables, chairs, sconces, barrels, chests, etc.) from nearby POIs & town parts.
    struct DecCand
    {
        float d2;
        WorldDecoration dec;
    };
    std::vector<DecCand> decs;
    for (const auto& p : m_nearbyStamps)
    {
        if (!p.stamp || p.stamp->meta.decorations.empty()) continue;
        for (auto& d : p.decorations())
        {
            const glm::vec3 delta = d.pos - eye;
            const float d2 = glm::dot(delta, delta);
            if (d2 > kModelBlockRange * kModelBlockRange) continue;
            if (d.light && view.lights.size() < 256 && d2 < 64.0f * 64.0f)
            {
                const glm::vec3 lp = glm::vec3(d.worldMatrix * glm::vec4(d.light->offset, 1.0f));
                GpuPointLight pl{};
                pl.posRadius[0] = lp.x;
                pl.posRadius[1] = lp.y;
                pl.posRadius[2] = lp.z;
                pl.posRadius[3] = d.light->radius;
                pl.colorIntensity[0] = static_cast<float>((d.light->color >> 24) & 0xFFu) / 255.0f;
                pl.colorIntensity[1] = static_cast<float>((d.light->color >> 16) & 0xFFu) / 255.0f;
                pl.colorIntensity[2] = static_cast<float>((d.light->color >> 8) & 0xFFu) / 255.0f;
                pl.colorIntensity[3] = d.light->intensity;
                view.lights.push_back(pl);
            }
            if ((view.viewProj * glm::vec4(d.pos + glm::vec3(0.0f, 0.5f, 0.0f), 1.0f)).w < -1.5f) continue;
            decs.push_back({d2, std::move(d)});
        }
    }
    std::sort(decs.begin(), decs.end(), [](const DecCand& a, const DecCand& b) { return a.d2 < b.d2; });
    for (const auto& dc : decs)
    {
        const WorldDecoration& d = dc.dec;
        const model::Model* m = m_models->model(d.model);
        if (!m) continue;
        if (m_modelDraw.draws.size() + m->nodes.size() + kNodeReserve > kMaxModelInstances) return;
        const u32 lightTint = tintAt(d.pos + glm::vec3(0.0f, 0.5f, 0.0f), 15);
        model::appendModel(m_modelDraw, *m, rest(*m), d.worldMatrix, m->slotColors, atlas, mulRgba(lightTint, d.tint));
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
