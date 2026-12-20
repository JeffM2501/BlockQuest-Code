#include "bq/sim/WaterFlow.h"

#include "bq/world/Water.h"
#include "bq/world/WorldCoords.h"

#include <climits>
#include <vector>

namespace bq::sim
{

namespace
{

u64 key(const glm::ivec3& c)
{
    // 24 bits each for x and z, 16 for y: plenty for the playable world.
    return (static_cast<u64>(static_cast<u32>(c.x) & 0xFFFFFFu) << 40) | (static_cast<u64>(static_cast<u32>(c.z) & 0xFFFFFFu) << 16) |
        (static_cast<u64>(static_cast<u32>(c.y) & 0xFFFFu));
}

constexpr glm::ivec3 kSides[4] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};

} // namespace

void WaterFlow::push(const glm::ivec3& cell)
{
    if (cell.y < kWorldMinY || cell.y >= kWorldMaxY) return;
    if (m_queued.insert(key(cell)).second) m_queue.push_back(cell);
}

void WaterFlow::touch(const glm::ivec3& cell)
{
    push(cell);
    for (const auto& s : kSides) push(cell + s);
    push(cell + glm::ivec3(0, 1, 0));
    push(cell - glm::ivec3(0, 1, 0));
}

void WaterFlow::clear()
{
    m_queue.clear();
    m_queued.clear();
}

bool WaterFlow::open(Voxel v) const
{
    if (v.isEmpty()) return true;
    const BlockDef& d = m_blocks.def(v.material());
    return d.replaceable && !d.solid && !m_blocks.liquid(v);
}

std::optional<Voxel> WaterFlow::desired(const glm::ivec3& c, Voxel cur, const Get& get) const
{
    const bool wet = m_blocks.liquid(cur);
    if (wet && water::isSource(cur)) return std::nullopt; // sources stay put
    if (!wet && !open(cur)) return std::nullopt;          // solid ground, props, ...

    // Liquid above: a fall.
    if (const auto above = get(c + glm::ivec3(0, 1, 0)); above && m_blocks.liquid(*above)) return water::make(above->material(), 1);

    // Fed from the side by liquid that rests on something, up to its own flow_range.
    int best = INT_MAX;
    MaterialId material = 0;
    for (const auto& s : kSides)
    {
        const glm::ivec3 n = c + s;
        const auto nv = get(n);
        if (!nv || !m_blocks.liquid(*nv)) continue;
        // It spreads only when resting on solid ground or a source (a lake): liquid over air
        // falls, and liquid over flowing liquid is part of a fall, which never sheets sideways.
        const auto below = get(n - glm::ivec3(0, 1, 0));
        if (!below || open(*below) || (m_blocks.liquid(*below) && !water::isSource(*below))) continue;
        const auto over = get(n + glm::ivec3(0, 1, 0));
        const int lvl = over && over->material() == nv->material() ? 0 : water::level(*nv);
        const int maxLevel = std::clamp(m_blocks.flowRange(nv->material()), 0, water::kMaxLevel);
        if (lvl >= maxLevel) continue;
        if (lvl < best || (lvl == best && nv->material() < material))
        {
            best = lvl;
            material = nv->material();
        }
    }
    if (best < water::kMaxLevel) return water::make(material, best + 1);
    return wet ? std::optional<Voxel>(Voxel::air()) : std::nullopt; // nothing feeds it: drain
}

size_t WaterFlow::tick(const Get& get, const Set& set, size_t budget)
{
    std::vector<glm::ivec3> batch;
    batch.reserve(std::min(budget, m_queue.size()));
    while (!m_queue.empty() && batch.size() < budget)
    {
        batch.push_back(m_queue.front());
        m_queue.pop_front();
        m_queued.erase(key(batch.back()));
    }
    size_t changed = 0;
    for (const auto& c : batch)
    {
        const auto cur = get(c);
        if (!cur) continue; // unloaded: dropped
        const auto want = desired(c, *cur, get);
        if (!want || *want == *cur) continue;
        if (!set(c, *want)) continue;
        ++changed;
        touch(c); // its neighbours look again next tick
    }
    return changed;
}

} // namespace bq::sim
