#include "world/ClientWorld.h"

#include "bq/core/Clock.h"
#include "bq/core/FrameWatch.h"
#include "bq/core/Log.h"

#include <glm/vec2.hpp>

#include <algorithm>
#include <cmath>

namespace bq::client
{

namespace
{

ColumnCoord columnOf(const glm::vec3& p)
{
    return {floorDiv(floorToInt(p.x), kChunkSize), floorDiv(floorToInt(p.z), kChunkSize)};
}

// Highest cube-rendered voxel per x/z (sky visibility input for the mesher).
void computeTops(ColumnData& col, const BlockRegistry& blocks)
{
    col.top.fill(kNoColumnTop);
    for (i32 z = 0; z < kChunkSize; ++z)
        for (i32 x = 0; x < kChunkSize; ++x)
        {
            for (i32 row = kChunkRows - 1; row >= 0; --row)
            {
                const Chunk& c = col.chunks[static_cast<size_t>(row)];
                if (c.isEmpty()) continue;
                bool found = false;
                for (i32 y = kChunkSize - 1; y >= 0; --y)
                {
                    const Voxel v = c.get(x, y, z);
                    if (!v.isEmpty() && blocks.opaqueCube(v.material()))
                    {
                        col.top[static_cast<size_t>(z * kChunkSize + x)] = (kMinChunkY + row) * kChunkSize + y;
                        found = true;
                        break;
                    }
                }
                if (found) break;
            }
        }
}

} // namespace

ClientWorld::ClientWorld(const GameContent& content, JobSystem& jobs) : m_content(content), m_jobs(jobs) {}

ClientWorld::~ClientWorld()
{
    ++m_epoch; // jobs that haven't begun give up
    m_jobs.waitIdle();
}

void ClientWorld::reset(u64 seed)
{
    // The same world again (entering and leaving a server, a dungeon): keep the generator, since
    // finding the towns near spawn anew takes seconds.
    if (!m_generator || m_seed != seed)
        m_generator = std::make_shared<WorldGenerator>(seed, m_content.worldgen, m_content.blockRegistry, m_content.stamps);
    m_seed = seed;
    ++m_resets;
    m_dungeon.reset();
    m_source = m_generator;
    clearColumns();
    BQ_LOG_INFO("world", "client world reset, seed {}", seed);
}

bool ClientWorld::resetDungeon(const DungeonDef& def, u64 seed, const std::vector<std::string>& themeTags)
{
    std::string err;
    auto layout = assembleDungeon(def, m_content.stamps, seed, &err, themeTags);
    if (!layout)
    {
        BQ_LOG_ERROR("world", "{}", err);
        return false;
    }
    m_dungeon = std::make_shared<DungeonGenerator>(def, std::move(*layout), m_content.blockRegistry);
    m_source = m_dungeon;
    clearColumns();
    BQ_LOG_INFO("world", "client world: dungeon {} (seed {}, {} rooms)", def.id, seed, m_dungeon->layout().rooms.size());
    return true;
}

void ClientWorld::clearColumns()
{
    ++m_epoch;
    for (const auto& [c, _] : m_columns) m_unloaded.push_back(c);
    m_columns.clear();
    m_colliders.clear();
    m_genInFlight.clear();
    m_meshedRows.clear();
    m_lights.clear();
    m_particles.clear();
    m_nodes.clear();
    m_ready.clear();
    m_meshInFlight = 0;
    m_lastCenter = {INT32_MIN, INT32_MIN};
    m_authorized.clear();
    m_expected.clear();
    m_overrides.clear();
    m_requests.clear();
    m_verify = {};
    {
        std::lock_guard lock(m_resultMutex);
        m_genResults.clear();
        m_meshResults.clear();
    }
}

Voxel ClientWorld::voxelAt(i32 wx, i32 wy, i32 wz) const
{
    if (wy < kWorldMinY || wy >= kWorldMaxY) return Voxel::air();
    auto it = m_columns.find({floorDiv(wx, kChunkSize), floorDiv(wz, kChunkSize)});
    if (it == m_columns.end()) return Voxel::air();
    const i32 ry = wy - kWorldMinY;
    return it->second->chunks[static_cast<size_t>(ry / kChunkSize)].get(localOf(wx), ry % kChunkSize, localOf(wz));
}

bool ClientWorld::columnReadyAt(const glm::vec3& p) const { return m_columns.contains(columnOf(p)); }

void ClientWorld::update(const glm::vec3& focus, const glm::vec3& viewDir)
{
    if (!m_source) return;
    const ColumnCoord center = columnOf(focus);

    std::vector<GenResult> gens;
    std::vector<MeshResult> meshes;
    {
        std::lock_guard lock(m_resultMutex);
        gens.swap(m_genResults);
        meshes.swap(m_meshResults);
    }
    const i32 keep = m_viewRadius + 2;
    for (auto& g : gens)
    {
        if (g.epoch != m_epoch) continue; // (this world may be making the same column)
        m_genInFlight.erase(g.column->coord);
        const ColumnCoord c = g.column->coord;
        if (m_network ? !m_authorized.contains(c) : (std::abs(c.x - center.x) > keep || std::abs(c.z - center.z) > keep)) continue;
        insertColumn(std::move(g.column));
        m_colliders.setColumn(c, std::move(g.colliders));
        m_lastGenMs = g.ms;
    }
    if (m_network) verifyPending();
    for (auto& m : meshes)
    {
        if (m.epoch != m_epoch) continue;
        if (m_meshInFlight > 0) --m_meshInFlight;
        if (!m_columns.contains({m.coord.x, m.coord.z})) continue;
        if (m.mesh.lights.empty()) m_lights.erase(m.coord);
        else m_lights[m.coord] = m.mesh.lights;
        if (m.mesh.particles.empty()) m_particles.erase(m.coord);
        else m_particles[m.coord] = m.mesh.particles;
        if (m.mesh.nodes.empty()) m_nodes.erase(m.coord);
        else m_nodes[m.coord] = m.mesh.nodes;
        m_lastMeshMs = m.ms;
        ++m_chunksMeshed;
        m_ready.push_back({m.coord, std::move(m.mesh)});
    }

    unloadFar(center);
    scheduleGeneration(center, viewDir);
    scheduleMeshing(center);
    m_lastCenter = center;
}

void ClientWorld::insertColumn(std::shared_ptr<const ColumnData> col)
{
    const ColumnCoord c = col->coord;
    // Server data that arrived before our generation finished wins over the generated chunk.
    bool patched = false;
    auto copy = std::make_shared<ColumnData>(*col);
    for (i32 row = 0; row < kChunkRows; ++row)
    {
        auto it = m_overrides.find({c.x, kMinChunkY + row, c.z});
        if (it == m_overrides.end()) continue;
        copy->chunks[static_cast<size_t>(row)] = it->second;
        copy->hashes[static_cast<size_t>(row)] = it->second.contentHash();
        patched = true;
    }
    if (patched)
    {
        computeTops(*copy, m_content.blockRegistry);
        m_columns[c] = std::move(copy);
    }
    else
    {
        m_columns[c] = std::move(col);
    }
}

void ClientWorld::verifyPending()
{
    for (auto it = m_expected.begin(); it != m_expected.end();)
    {
        auto col = m_columns.find(it->first);
        if (col == m_columns.end() || it->second.waitFrames > 0)
        {
            if (it->second.waitFrames > 0) --it->second.waitFrames;
            ++it;
            continue;
        }
        bool ok = true;
        for (i32 row = 0; row < kChunkRows; ++row)
        {
            const ChunkCoord cc{it->first.x, kMinChunkY + row, it->first.z};
            if (col->second->hashes[static_cast<size_t>(row)] == it->second.hashes[static_cast<size_t>(row)]) continue;
            if (m_overrides.contains(cc)) continue; // server data already applied / on its way
            ok = false;
            ++m_verify.mismatched;
            m_requests.push_back(cc);
            BQ_LOG_WARN("world", "chunk ({}, {}, {}) differs from the server: requesting data", cc.x, cc.y, cc.z);
        }
        if (ok) ++m_verify.verified;
        it = m_expected.erase(it);
    }
}

void ClientWorld::authorize(const net::ColumnInfo& info)
{
    const ColumnCoord c{info.cx, info.cz};
    if (m_authorized.insert(c).second) ++m_verify.announced;
    if (info.hasHashes)
    {
        Expected e;
        for (size_t i = 0; i < e.hashes.size(); ++i) e.hashes[i] = info.hashes[i];
        e.waitFrames = info.version > 0 ? 30 : 0; // the server pushes data for edited chunks right after
        m_expected[c] = e; // checked in update(), after this frame's ChunkData has been applied
    }
}

void ClientWorld::revoke(ColumnCoord c)
{
    if (!m_authorized.erase(c)) return;
    ++m_verify.revoked;
    m_expected.erase(c);
    for (i32 row = 0; row < kChunkRows; ++row) m_overrides.erase({c.x, kMinChunkY + row, c.z});
    if (m_columns.contains(c)) dropColumn(c);
}

void ClientWorld::markRemesh(ChunkCoord cc)
{
    for (i32 dz = -1; dz <= 1; ++dz)
        for (i32 dx = -1; dx <= 1; ++dx)
        {
            auto it = m_meshedRows.find({cc.x + dx, cc.z + dz});
            if (it == m_meshedRows.end()) continue;
            for (i32 dy = -1; dy <= 1; ++dy)
            {
                const i32 row = cc.y + dy - kMinChunkY;
                if (row >= 0 && row < kChunkRows) it->second &= ~(1u << row);
            }
        }
}

void ClientWorld::applyChunkData(Chunk chunk)
{
    const ChunkCoord cc = chunk.coord();
    if (cc.y < kMinChunkY || cc.y > kMaxChunkY) return;
    const ColumnCoord c{cc.x, cc.z};
    if (m_network && !m_authorized.contains(c)) return;
    ++m_verify.downloaded;
    auto it = m_columns.find(c);
    if (it != m_columns.end())
    {
        auto copy = std::make_shared<ColumnData>(*it->second);
        copy->chunks[static_cast<size_t>(cc.y - kMinChunkY)] = chunk;
        copy->hashes[static_cast<size_t>(cc.y - kMinChunkY)] = chunk.contentHash();
        computeTops(*copy, m_content.blockRegistry);
        it->second = std::move(copy);
        markRemesh(cc);
    }
    m_overrides.insert_or_assign(cc, std::move(chunk));
}

bool ClientWorld::applyBlockUpdate(i32 wx, i32 wy, i32 wz, Voxel v)
{
    if (wy < kWorldMinY || wy >= kWorldMaxY) return false;
    const ColumnCoord c{floorDiv(wx, kChunkSize), floorDiv(wz, kChunkSize)};
    if (m_network && !m_authorized.contains(c)) return false;
    const i32 ry = wy - kWorldMinY;
    const i32 row = ry / kChunkSize;
    const ChunkCoord cc{c.x, kMinChunkY + row, c.z};
    auto it = m_columns.find(c);
    if (it == m_columns.end())
    {
        if (auto o = m_overrides.find(cc); o != m_overrides.end())
        {
            o->second.set(localOf(wx), ry % kChunkSize, localOf(wz), v);
            return true;
        }
        m_requests.push_back(cc); // still generating: fetch the server's chunk instead
        return false;
    }
    auto copy = std::make_shared<ColumnData>(*it->second);
    Chunk& chunk = copy->chunks[static_cast<size_t>(row)];
    chunk.set(localOf(wx), ry % kChunkSize, localOf(wz), v);
    copy->hashes[static_cast<size_t>(row)] = chunk.contentHash();
    computeTops(*copy, m_content.blockRegistry);
    m_overrides.insert_or_assign(cc, chunk); // keep the edit if the column is rebuilt
    it->second = std::move(copy);
    markRemesh(cc);
    return true;
}

std::vector<ChunkCoord> ClientWorld::takeChunkRequests()
{
    std::vector<ChunkCoord> out;
    out.swap(m_requests);
    return out;
}

void ClientWorld::dropColumn(ColumnCoord c)
{
    m_unloaded.push_back(c);
    m_meshedRows.erase(c);
    for (i32 row = 0; row < kChunkRows; ++row)
    {
        m_lights.erase({c.x, kMinChunkY + row, c.z});
        m_particles.erase({c.x, kMinChunkY + row, c.z});
        m_nodes.erase({c.x, kMinChunkY + row, c.z});
    }
    m_columns.erase(c);
    m_colliders.eraseColumn(c);
}

void ClientWorld::unloadFar(ColumnCoord center)
{
    if (m_network) return; // the server unloads columns explicitly (revoke)
    const i32 keep = m_viewRadius + 2;
    for (auto it = m_columns.begin(); it != m_columns.end();)
    {
        const ColumnCoord c = it->first;
        if (std::abs(c.x - center.x) > keep || std::abs(c.z - center.z) > keep)
        {
            m_unloaded.push_back(c);
            m_meshedRows.erase(c);
            for (i32 row = 0; row < kChunkRows; ++row)
            {
                m_lights.erase({c.x, kMinChunkY + row, c.z});
                m_particles.erase({c.x, kMinChunkY + row, c.z});
                m_nodes.erase({c.x, kMinChunkY + row, c.z});
            }
            m_colliders.eraseColumn(c);
            it = m_columns.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

void ClientWorld::scheduleGeneration(ColumnCoord center, const glm::vec3& viewDir)
{
    const u32 maxInFlight = std::max(2u, m_jobs.workerCount() * 2);
    if (m_genInFlight.size() >= maxInFlight) return;

    glm::vec2 dir{viewDir.x, viewDir.z};
    const float len = std::sqrt(dir.x * dir.x + dir.y * dir.y);
    dir = len > 1e-3f ? dir / len : glm::vec2{0.0f};

    struct Candidate { ColumnCoord c; float score; };
    std::vector<Candidate> todo;
    auto consider = [&](ColumnCoord c)
    {
        if (m_columns.contains(c) || m_genInFlight.contains(c)) return;
        const i32 dx = c.x - center.x, dz = c.z - center.z;
        const float d = std::sqrt(static_cast<float>(dx * dx + dz * dz));
        const float facing = d > 0.0f ? (dir.x * static_cast<float>(dx) + dir.y * static_cast<float>(dz)) / d : 1.0f;
        todo.push_back({c, d - facing * std::min(d, 3.0f)}); // prefer what the player looks at
    };
    if (m_network)
    {
        for (ColumnCoord c : m_authorized) consider(c);
    }
    else
    {
        const i32 r = m_viewRadius;
        for (i32 dz = -r; dz <= r; ++dz)
            for (i32 dx = -r; dx <= r; ++dx)
                if (dx * dx + dz * dz <= r * r) consider({center.x + dx, center.z + dz});
    }
    std::sort(todo.begin(), todo.end(), [](const Candidate& a, const Candidate& b)
    {
        return a.score < b.score;
    });

    const BlockRegistry* blocks = &m_content.blockRegistry;
    const u64 epoch = m_epoch;
    for (const auto& cand : todo)
    {
        if (m_genInFlight.size() >= maxInFlight) break;
        const ColumnCoord c = cand.c;
        m_genInFlight.insert(c);
        m_jobs.submit([this, gen = m_source, blocks, c, epoch]
        {
            if (m_epoch != epoch) return;
            const auto t0 = Clock::now();
            auto col = std::make_shared<ColumnData>();
            col->coord = c;
            col->chunks = gen->generateColumn(c);
            computeTops(*col, *blocks);
            for (size_t i = 0; i < col->hashes.size(); ++i) col->hashes[i] = col->chunks[i].contentHash();
            auto colliders = gen->columnColliders(c);
            const double ms = secondsSince(t0) * 1000.0;
            std::lock_guard lock(m_resultMutex);
            m_genResults.push_back({epoch, std::move(col), std::move(colliders), ms});
        });
    }
}

void ClientWorld::scheduleMeshing(ColumnCoord center)
{
    const u32 maxInFlight = std::max(2u, m_jobs.workerCount() * 2);
    if (m_meshInFlight >= maxInFlight) return;

    // Nearest columns first.
    std::vector<std::pair<i32, ColumnCoord>> order;
    order.reserve(m_columns.size());
    for (const auto& [c, _] : m_columns)
    {
        const u32 rows = m_meshedRows.contains(c) ? m_meshedRows.at(c) : 0u;
        if (rows == (1u << kChunkRows) - 1u) continue;
        const i32 dx = c.x - center.x, dz = c.z - center.z;
        if (dx * dx + dz * dz > m_viewRadius * m_viewRadius) continue;
        order.push_back({dx * dx + dz * dz, c});
    }
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b)
    {
        return a.first < b.first;
    });

    const BlockRegistry* blocks = &m_content.blockRegistry;
    const u64 epoch = m_epoch;
    for (const auto& [dist, c] : order)
    {
        if (m_meshInFlight >= maxInFlight) break;
        std::array<std::shared_ptr<const ColumnData>, 9> hood;
        bool complete = true;
        for (i32 dz = -1; dz <= 1 && complete; ++dz)
            for (i32 dx = -1; dx <= 1; ++dx)
            {
                auto it = m_columns.find({c.x + dx, c.z + dz});
                if (it == m_columns.end())
                {
                    complete = false;
                    break;
                }
                hood[static_cast<size_t>((dz + 1) * 3 + (dx + 1))] = it->second;
            }
        if (!complete) continue;

        u32& rows = m_meshedRows[c];
        for (i32 row = 0; row < kChunkRows; ++row)
        {
            if (rows & (1u << row)) continue;
            if (m_meshInFlight >= maxInFlight) break;
            rows |= 1u << row;
            const ChunkCoord cc{c.x, kMinChunkY + row, c.z};
            if (hood[4]->chunks[static_cast<size_t>(row)].isEmpty())
            {
                m_lights.erase(cc);
                m_particles.erase(cc);
                m_nodes.erase(cc);
                m_ready.push_back({cc, {}}); // clears any mesh it had (e.g. after an edit emptied it)
                continue;
            }
            ++m_meshInFlight;
            m_jobs.submit([this, hood, blocks, cc, row, epoch]
            {
                if (m_epoch != epoch) return;
                const auto t0 = Clock::now();
                MeshInput in;
                in.coord = cc;
                for (i32 y = -1; y <= kChunkSize; ++y)
                {
                    const i32 r = row + (y < 0 ? -1 : (y >= kChunkSize ? 1 : 0));
                    const i32 ly = (y + kChunkSize) % kChunkSize;
                    for (i32 z = -1; z <= kChunkSize; ++z)
                    {
                        const i32 cz = z < 0 ? 0 : (z >= kChunkSize ? 2 : 1);
                        const i32 lz = (z + kChunkSize) % kChunkSize;
                        for (i32 x = -1; x <= kChunkSize; ++x)
                        {
                            const i32 cx = x < 0 ? 0 : (x >= kChunkSize ? 2 : 1);
                            const i32 lx = (x + kChunkSize) % kChunkSize;
                            Voxel v = Voxel::air();
                            if (r >= 0 && r < kChunkRows)
                                v = hood[static_cast<size_t>(cz * 3 + cx)]->chunks[static_cast<size_t>(r)].get(lx, ly, lz);
                            in.set(x, y, z, v);
                        }
                    }
                }
                for (i32 z = -1; z <= kChunkSize; ++z)
                {
                    const i32 cz = z < 0 ? 0 : (z >= kChunkSize ? 2 : 1);
                    const i32 lz = (z + kChunkSize) % kChunkSize;
                    for (i32 x = -1; x <= kChunkSize; ++x)
                    {
                        const i32 cx = x < 0 ? 0 : (x >= kChunkSize ? 2 : 1);
                        const i32 lx = (x + kChunkSize) % kChunkSize;
                        in.top(x, z) = hood[static_cast<size_t>(cz * 3 + cx)]->top[static_cast<size_t>(lz * kChunkSize + lx)];
                    }
                }
                ChunkMesh mesh = meshChunk(in, *blocks);
                const double ms = secondsSince(t0) * 1000.0;
                std::lock_guard lock(m_resultMutex);
                m_meshResults.push_back({epoch, cc, std::move(mesh), ms});
            });
        }
    }
}

std::vector<ReadyMesh> ClientWorld::takeMeshes(size_t budget)
{
    std::vector<ReadyMesh> out;
    while (!m_ready.empty() && out.size() < budget)
    {
        ReadyMesh m = std::move(m_ready.front());
        m_ready.pop_front();
        if (!m_columns.contains({m.coord.x, m.coord.z})) continue;
        out.push_back(std::move(m));
    }
    return out;
}

std::vector<ColumnCoord> ClientWorld::takeUnloaded()
{
    std::vector<ColumnCoord> out;
    out.swap(m_unloaded);
    return out;
}

WorldStats ClientWorld::stats() const
{
    WorldStats s;
    s.columnsLoaded = static_cast<u32>(m_columns.size());
    s.columnsPending = static_cast<u32>(m_genInFlight.size());
    s.meshesPending = m_meshInFlight;
    s.meshesQueued = static_cast<u32>(m_ready.size());
    s.chunksMeshed = m_chunksMeshed;
    for (const auto& [_, l] : m_lights) s.lights += static_cast<u32>(l.size());
    for (const auto& [_, col] : m_columns)
        for (const auto& c : col->chunks) s.voxelBytes += c.memoryBytes();
    s.lastGenMs = m_lastGenMs;
    s.lastMeshMs = m_lastMeshMs;
    return s;
}

bool ClientWorld::settled() const
{
    if (!m_genInFlight.empty() || m_meshInFlight > 0 || !m_ready.empty()) return false;
    if (m_network)
    {
        if (m_authorized.empty()) return false;
        for (ColumnCoord c : m_authorized)
            if (!m_columns.contains(c)) return false;
        return true;
    }
    const i32 r = m_viewRadius;
    for (i32 dz = -r; dz <= r; ++dz)
        for (i32 dx = -r; dx <= r; ++dx)
        {
            if (dx * dx + dz * dz > r * r) continue;
            const ColumnCoord c{m_lastCenter.x + dx, m_lastCenter.z + dz};
            if (!m_columns.contains(c)) return false;
            // A column can only be meshed once all 8 neighbours exist; columns on the rim of the
            // view circle never get them, so only require meshing where the neighbourhood is loaded.
            bool hoodLoaded = true;
            for (i32 nz = -1; nz <= 1 && hoodLoaded; ++nz)
                for (i32 nx = -1; nx <= 1; ++nx)
                    if (!m_columns.contains({c.x + nx, c.z + nz}))
                    {
                        hoodLoaded = false;
                        break;
                    }
            if (hoodLoaded)
            {
                auto it = m_meshedRows.find(c);
                if (it == m_meshedRows.end() || it->second != (1u << kChunkRows) - 1u) return false;
            }
        }
    return true;
}

} // namespace bq::client
