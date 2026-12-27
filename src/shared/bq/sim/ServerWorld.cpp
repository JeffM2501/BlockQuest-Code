#include "bq/sim/ServerWorld.h"

#include "bq/core/Clock.h"

#include <algorithm>
#include <optional>

namespace bq::sim
{

std::array<u64, kChunkRows> hashColumn(const std::vector<Chunk>& chunks)
{
    std::array<u64, kChunkRows> h{};
    for (size_t i = 0; i < h.size() && i < chunks.size(); ++i) h[i] = chunks[i].contentHash();
    return h;
}

ServerWorld::ServerWorld(const ColumnSource& gen, JobSystem& jobs)
    : m_gen(gen), m_jobs(jobs) {}

ServerWorld::~ServerWorld() { m_jobs.waitIdle(); }

void ServerWorld::require(ColumnCoord c, double now)
{
    if (auto it = m_columns.find(c); it != m_columns.end())
    {
        it->second->lastWanted = now;
        return;
    }
    if (m_inFlight.contains(c)) return;
    m_inFlight.insert(c);
    std::optional<persist::SavedColumn> saved;
    if (auto it = m_saved.find(c); it != m_saved.end())
    {
        saved = std::move(it->second);
        m_saved.erase(it);
    }
    m_jobs.submit([this, c, saved = std::move(saved)]
    {
        const auto t0 = Clock::now();
        auto col = std::make_unique<ServerColumn>();
        col->coord = c;
        col->chunks = m_gen.generateColumn(c);
        if (saved)
        {
            // Edited chunks from the region file replace the generated ones.
            for (const auto& [row, blob] : saved->chunks)
            {
                auto chunk = Chunk::deserialize(blob);
                const ChunkCoord want{c.x, kMinChunkY + row, c.z};
                if (!chunk || chunk->coord() != want || row >= col->chunks.size()) continue;
                col->chunks[row] = std::move(*chunk);
                col->modified[row] = true;
            }
            col->version = std::max<u32>(1, saved->version);
        }
        col->hashes = hashColumn(col->chunks);
        auto colliders = m_gen.columnColliders(c);
        const double ms = secondsSince(t0) * 1000.0;
        std::lock_guard lock(m_mutex);
        m_results.push_back({std::move(col), std::move(colliders), ms});
    });
}

void ServerWorld::update(double now, double keepSeconds)
{
    std::vector<GenResult> results;
    {
        std::lock_guard lock(m_mutex);
        results.swap(m_results);
    }
    m_last = nullptr; // columns come and go below
    for (auto& r : results)
    {
        const ColumnCoord c = r.column->coord;
        m_inFlight.erase(c);
        r.column->lastWanted = now;
        if (r.column->version > 0) ++m_edits;
        m_columns[c] = std::move(r.column);
        m_colliders.setColumn(c, std::move(r.colliders));
        m_lastGenMs = r.ms;
        ++m_generated;
    }
    for (auto it = m_columns.begin(); it != m_columns.end();)
    {
        const ServerColumn& col = *it->second;
        if (col.version == 0 && now - col.lastWanted > keepSeconds)
        {
            m_colliders.eraseColumn(it->first);
            it = m_columns.erase(it);
        }
        else ++it;
    }
}

const ServerColumn* ServerWorld::column(ColumnCoord c) const
{
    auto it = m_columns.find(c);
    return it == m_columns.end() ? nullptr : it->second.get();
}

ServerColumn* ServerWorld::find(ColumnCoord c) const
{
    if (m_last && m_last->coord == c) return m_last;
    const auto it = m_columns.find(c);
    if (it == m_columns.end()) return nullptr;
    m_last = it->second.get();
    return m_last;
}

Voxel ServerWorld::voxelAt(i32 wx, i32 wy, i32 wz) const
{
    if (wy < kWorldMinY || wy >= kWorldMaxY) return Voxel::air();
    const ServerColumn* col = find({floorDiv(wx, kChunkSize), floorDiv(wz, kChunkSize)});
    if (!col) return Voxel::air();
    const i32 ry = wy - kWorldMinY;
    return col->chunks[static_cast<size_t>(ry / kChunkSize)].get(localOf(wx), ry % kChunkSize, localOf(wz));
}

bool ServerWorld::columnReadyAt(float x, float z) const
{
    return loaded({floorDiv(floorToInt(x), kChunkSize), floorDiv(floorToInt(z), kChunkSize)});
}

bool ServerWorld::setVoxel(i32 wx, i32 wy, i32 wz, Voxel v)
{
    if (wy < kWorldMinY || wy >= kWorldMaxY) return false;
    auto it = m_columns.find({floorDiv(wx, kChunkSize), floorDiv(wz, kChunkSize)});
    if (it == m_columns.end()) return false;
    ServerColumn& col = *it->second;
    const i32 ry = wy - kWorldMinY;
    const size_t row = static_cast<size_t>(ry / kChunkSize);
    col.chunks[row].set(localOf(wx), ry % kChunkSize, localOf(wz), v);
    col.hashes[row] = col.chunks[row].contentHash();
    col.modified[row] = true;
    ++col.version;
    ++m_edits;
    m_dirty.insert(col.coord);
    return true;
}

void ServerWorld::setSavedColumns(persist::SavedColumns saved) { m_saved = std::move(saved); }

std::vector<persist::SavedColumn> ServerWorld::takeDirtyColumns(bool all)
{
    std::vector<persist::SavedColumn> out;
    auto save = [&](const ServerColumn& col)
    {
        persist::SavedColumn s{col.coord, col.version, {}};
        for (size_t row = 0; row < col.chunks.size(); ++row)
            if (col.modified[row]) s.chunks.emplace_back(static_cast<u8>(row), col.chunks[row].serialize());
        out.push_back(std::move(s));
    };
    if (all)
    {
        for (const auto& [_, col] : m_columns)
            if (col->version > 0) save(*col);
    }
    else
    {
        for (ColumnCoord c : m_dirty)
            if (auto it = m_columns.find(c); it != m_columns.end()) save(*it->second);
    }
    m_dirty.clear();
    return out;
}

u32 ServerWorld::version(ColumnCoord c) const
{
    auto it = m_columns.find(c);
    return it == m_columns.end() ? 0 : it->second->version; // modified columns are pinned, so absent = 0
}

void ServerWorld::requestAudit(ColumnCoord c)
{
    if (auto it = m_columns.find(c); it != m_columns.end())
    {
        std::lock_guard lock(m_mutex);
        m_audits.push_back({c, it->second->hashes});
        return;
    }
    ++m_auditsPending;
    m_jobs.submit([this, c]
    {
        AuditResult r{c, hashColumn(m_gen.generateColumn(c))};
        std::lock_guard lock(m_mutex);
        m_audits.push_back(r);
    });
}

std::vector<AuditResult> ServerWorld::takeAudits()
{
    std::lock_guard lock(m_mutex);
    std::vector<AuditResult> out;
    out.swap(m_audits);
    m_auditsPending = 0;
    return out;
}

ServerWorldStats ServerWorld::stats() const
{
    ServerWorldStats s;
    s.loaded = static_cast<u32>(m_columns.size());
    for (const auto& [_, c] : m_columns) s.pinned += c->version > 0 ? 1u : 0u;
    s.generating = static_cast<u32>(m_inFlight.size());
    s.auditsPending = m_auditsPending;
    s.generated = m_generated;
    s.lastGenMs = m_lastGenMs;
    return s;
}

} // namespace bq::sim
