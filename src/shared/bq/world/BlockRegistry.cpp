#include "bq/world/BlockRegistry.h"

#include <algorithm>

namespace bq
{

BlockRegistry::BlockRegistry(const std::vector<BlockDef>& defs)
{
    MaterialId maxId = 0;
    for (const auto& d : defs) maxId = std::max(maxId, d.id);
    m_defs.resize(static_cast<size_t>(maxId) + 1);
    m_defs[0].name = "air";
    m_defs[0].solid = false;
    m_defs[0].render = BlockRender::None;
    for (const auto& d : defs) m_defs[d.id] = d;

    m_solid.resize(m_defs.size());
    m_render.resize(m_defs.size());
    for (size_t i = 0; i < m_defs.size(); ++i)
    {
        m_solid[i] = (i != 0 && m_defs[i].solid) ? 1 : 0;
        m_render[i] = i == 0 ? BlockRender::None : m_defs[i].render;
        if (!m_defs[i].name.empty()) m_byName[m_defs[i].name] = static_cast<MaterialId>(i);
    }
}

std::optional<MaterialId> BlockRegistry::find(std::string_view name) const
{
    auto it = m_byName.find(std::string(name));
    if (it == m_byName.end()) return std::nullopt;
    return it->second;
}

ShapeGeom BlockRegistry::collisionGeom(Voxel v) const
{
    if (v.isEmpty() || !solid(v.material())) return ShapeGeom{};
    if (render(v.material()) == BlockRender::Post || render(v.material()) == BlockRender::Cross ||
        render(v.material()) == BlockRender::Model || render(v.material()) == BlockRender::Foliage)
        return shapeGeom(Voxel::make(v.material()));
    return shapeGeom(v);
}

} // namespace bq
