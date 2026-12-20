#pragma once
// Flat lookup tables over the block definitions, indexed by material id. Hot loops (meshing,
// collision, generation) read these instead of the BlockDef vector.
#include "bq/schema/Definitions.h"
#include "bq/world/VoxelShapes.h"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace bq
{

class BlockRegistry
{
public:
    BlockRegistry() = default;
    explicit BlockRegistry(const std::vector<BlockDef>& defs);

    size_t size() const { return m_defs.size(); }
    const BlockDef& def(MaterialId id) const { return m_defs[id < m_defs.size() ? id : 0]; }
    std::optional<MaterialId> find(std::string_view name) const;

    // Collides with characters.
    bool solid(MaterialId id) const { return id < m_solid.size() && m_solid[id]; }
    BlockRender render(MaterialId id) const { return id < m_render.size() ? m_render[id] : BlockRender::None; }
    // Cube-rendered: participates in face culling and AO.
    bool opaqueCube(MaterialId id) const { return render(id) == BlockRender::Cube; }
    // Its side faces can be climbed (docs/CLIMBING.md).
    bool climbable(MaterialId id) const { return solid(id) && m_defs[id].climbable; }
    bool emissive(MaterialId id) const { return id < m_defs.size() && m_defs[id].light.has_value(); }
    bool hasParticles(MaterialId id) const { return id < m_defs.size() && m_defs[id].particles.has_value(); }
    // A gather node with a model drawn on its exposed faces (ore pieces; GatherDef::model).
    bool nodeModel(MaterialId id) const { return id < m_defs.size() && m_defs[id].gather && !m_defs[id].gather->model.empty(); }
    // Liquid (water, lava): not solid, drawn in the liquid pass; the voxel shape holds the level.
    bool liquid(MaterialId id) const { return render(id) == BlockRender::Liquid; }
    bool liquid(Voxel v) const { return !v.isEmpty() && liquid(v.material()); }
    int flowRange(MaterialId id) const { return id < m_defs.size() ? m_defs[id].flowRange : 0; }
    float contactDamage(MaterialId id) const { return id < m_defs.size() ? m_defs[id].contactDamage : 0.0f; }

    // Geometry used for culling/AO: only cube blocks occlude anything.
    ShapeGeom occluderGeom(Voxel v) const { return opaqueCube(v.material()) ? shapeGeom(v) : ShapeGeom{}; }
    // Geometry used for collision: non-solid blocks are empty, solid posts are full-height cells.
    ShapeGeom collisionGeom(Voxel v) const;

private:
    std::vector<BlockDef> m_defs;
    std::vector<u8> m_solid;
    std::vector<BlockRender> m_render;
    std::unordered_map<std::string, MaterialId> m_byName;
};

} // namespace bq
