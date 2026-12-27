#include "bq/sim/ChunkStreamer.h"

#include <algorithm>
#include <cmath>

namespace bq::sim
{

namespace
{

ColumnCoord columnOf(const glm::vec3& p)
{
    return {floorDiv(floorToInt(p.x), kChunkSize), floorDiv(floorToInt(p.z), kChunkSize)};
}

i32 chebyshev(ColumnCoord a, ColumnCoord b) { return std::max(std::abs(a.x - b.x), std::abs(a.z - b.z)); }

} // namespace

void ChunkStreamer::addClient(u32 clientId, u8 requestedRadius, double now)
{
    Client c;
    c.radius = static_cast<u8>(std::clamp<int>(requestedRadius, 2, m_cfg.radiusMax));
    c.nextAudit = now + m_cfg.auditInterval;
    m_clients[clientId] = std::move(c);
}

void ChunkStreamer::removeClient(u32 clientId) { m_clients.erase(clientId); }

void ChunkStreamer::setRadius(u32 clientId, i32 radius)
{
    auto it = m_clients.find(clientId);
    if (it == m_clients.end()) return;
    const u8 r = static_cast<u8>(std::clamp<i32>(radius, 2, m_cfg.radiusMax));
    if (r == it->second.radius) return;
    it->second.radius = r;
    it->second.centre = {INT32_MIN, INT32_MIN}; // the next update lists the columns again
}

u8 ChunkStreamer::radiusFor(u32 clientId) const
{
    auto it = m_clients.find(clientId);
    return it == m_clients.end() ? m_cfg.radiusMax : it->second.radius;
}

size_t ChunkStreamer::sentColumns(u32 clientId) const
{
    auto it = m_clients.find(clientId);
    return it == m_clients.end() ? 0 : it->second.sent.size();
}

void ChunkStreamer::onChunkRequest(u32 clientId, const net::ChunkRequest& r)
{
    auto it = m_clients.find(clientId);
    if (it == m_clients.end()) return;
    if (r.cy < kMinChunkY || r.cy > kMaxChunkY) return;
    Client& c = it->second;
    if (!c.sent.contains({r.cx, r.cz})) return; // only for columns we announced
    const ChunkCoord cc{r.cx, r.cy, r.cz};
    if (std::find(c.dataQueue.begin(), c.dataQueue.end(), cc) == c.dataQueue.end()) c.dataQueue.push_back(cc);
    ++m_stats.requests;
}

size_t ChunkStreamer::notifyEdit(ColumnCoord col, const net::Packet& blockUpdate, const SendFn& send)
{
    const u32 version = m_world.version(col);
    size_t n = 0;
    for (auto& [id, c] : m_clients)
    {
        if (!c.sent.contains(col)) continue;
        // A client still waiting for older edits of this column gets them as data first.
        const auto it = c.sentVersion.find(col);
        const u32 had = it == c.sentVersion.end() ? 0 : it->second;
        if (had + 1 != version) continue; // missed an edit: the stale-column path re-sends it
        send(id, blockUpdate);
        m_stats.bytes += blockUpdate.size();
        c.sentVersion[col] = version;
        ++n;
    }
    return n;
}

bool ChunkStreamer::sendHashes(u32 id, Client& c, ColumnCoord col, u32& budget, const SendFn& send)
{
    const ServerColumn* sc = m_world.column(col);
    if (!sc) return false;
    net::ColumnInfo info{col.x, col.z, sc->version, true, {}};
    for (size_t i = 0; i < info.hashes.size(); ++i) info.hashes[i] = sc->hashes[i];
    const auto p = net::encode(info);
    send(id, p);
    budget -= std::min<u32>(budget, static_cast<u32>(p.size()));
    m_stats.bytes += p.size();
    ++m_stats.hashInfos;
    c.hashed.insert(col);
    // Push the modified chunks the client can't generate itself.
    if (sc->version > c.sentVersion[col])
        for (i32 row = 0; row < kChunkRows; ++row)
            if (sc->modified[static_cast<size_t>(row)])
            {
                const ChunkCoord cc{col.x, kMinChunkY + row, col.z};
                if (std::find(c.dataQueue.begin(), c.dataQueue.end(), cc) == c.dataQueue.end()) c.dataQueue.push_back(cc);
            }
    c.sentVersion[col] = sc->version;
    return true;
}

void ChunkStreamer::sendColumn(u32 id, Client& c, ColumnCoord col, u32& budget, const SendFn& send)
{
    if (m_cfg.streamFull || m_world.version(col) > 0)
    {
        if (!sendHashes(id, c, col, budget, send)) return; // not loaded yet: caller requires it
        if (m_cfg.streamFull)
            for (i32 row = 0; row < kChunkRows; ++row) c.dataQueue.push_back({col.x, kMinChunkY + row, col.z});
    }
    else
    {
        const auto p = net::encode(net::ColumnInfo{col.x, col.z, 0, false, {}});
        send(id, p);
        budget -= std::min<u32>(budget, static_cast<u32>(p.size()));
        m_stats.bytes += p.size();
        ++m_stats.generateTokens;
        c.sentVersion[col] = 0;
    }
    c.sent.insert(col);
}

void ChunkStreamer::update(const std::unordered_map<u32, glm::vec3>& clientPositions, double now, const SendFn& send,
    const std::function<u32(u32)>& inFlight)
{
    // Finished audits go to every client that still has the column.
    for (const auto& a : m_world.takeAudits())
    {
        auto w = m_auditWaiters.find(a.coord);
        if (w == m_auditWaiters.end()) continue;
        for (u32 id : w->second)
        {
            auto it = m_clients.find(id);
            if (it == m_clients.end() || !it->second.sent.contains(a.coord)) continue;
            net::ColumnInfo info{a.coord.x, a.coord.z, m_world.version(a.coord), true, {}};
            for (size_t i = 0; i < info.hashes.size(); ++i) info.hashes[i] = a.hashes[i];
            const auto p = net::encode(info);
            send(id, p);
            m_stats.bytes += p.size();
            ++m_stats.audits;
        }
        m_auditWaiters.erase(w);
    }

    for (auto& [id, c] : m_clients)
    {
        auto pos = clientPositions.find(id);
        if (pos == clientPositions.end()) continue;
        const ColumnCoord centre = columnOf(pos->second);

        if (centre != c.centre)
        {
            c.centre = centre;
            c.announced = c.allHashed = false;
            c.order.clear();
            const i32 r = c.radius;
            for (i32 dz = -r; dz <= r; ++dz)
                for (i32 dx = -r; dx <= r; ++dx)
                    if (dx * dx + dz * dz <= r * r) c.order.push_back({centre.x + dx, centre.z + dz});
            std::sort(c.order.begin(), c.order.end(), [&](ColumnCoord a, ColumnCoord b)
            {
                const i32 da = (a.x - centre.x) * (a.x - centre.x) + (a.z - centre.z) * (a.z - centre.z);
                const i32 db = (b.x - centre.x) * (b.x - centre.x) + (b.z - centre.z) * (b.z - centre.z);
                return da != db ? da < db : (a.x != b.x ? a.x < b.x : a.z < b.z);
            });
            // Unload what fell out of radius + 2.
            net::ColumnUnload unload;
            for (auto it = c.sent.begin(); it != c.sent.end();)
            {
                if (chebyshev(*it, centre) > r + 2)
                {
                    unload.columns.push_back({it->x, it->z});
                    c.hashed.erase(*it);
                    c.sentVersion.erase(*it);
                    it = c.sent.erase(it);
                }
                else
                {
                    ++it;
                }
            }
            if (!unload.columns.empty())
            {
                std::erase_if(c.dataQueue, [&](ChunkCoord cc)
                {
                    return !c.sent.contains({cc.x, cc.z});
                });
                const auto p = net::encode(unload);
                send(id, p);
                m_stats.bytes += p.size();
                m_stats.unloads += unload.columns.size();
            }
        }

        if (inFlight(id) > m_cfg.maxInFlightBytes) continue; // backpressure: let the client catch up
        u32 budget = m_cfg.budgetBytesPerTick;

        // 1. Requested / modified / full-mode chunk data.
        while (budget > 0 && !c.dataQueue.empty())
        {
            const ChunkCoord cc = c.dataQueue.front();
            const ServerColumn* sc = m_world.column({cc.x, cc.z});
            if (!sc)
            {
                m_world.require({cc.x, cc.z}, now);
                break;
            }
            const auto p = net::encode(net::ChunkData{sc->chunks[static_cast<size_t>(cc.y - kMinChunkY)].serialize()});
            send(id, p);
            budget -= std::min<u32>(budget, static_cast<u32>(p.size()));
            m_stats.bytes += p.size();
            ++m_stats.chunkDatas;
            c.dataQueue.pop_front();
        }

        // 2. Real hashes for loaded columns in the simulation radius, and for columns edited since sent.
        if (const u64 edits = m_world.edits(); !c.allHashed || c.editsSeen != edits)
        {
            bool hashedAll = true, looked = true;
            for (ColumnCoord col : c.order)
            {
                if (budget == 0)
                {
                    looked = false;
                    break;
                }
                const bool inSim = chebyshev(col, centre) <= m_cfg.simRadius;
                const ServerColumn* sc = c.sent.contains(col) ? m_world.column(col) : nullptr;
                if (!sc)
                {
                    hashedAll = hashedAll && !inSim; // not announced or not loaded yet: look again
                    continue;
                }
                const bool stale = sc->version > c.sentVersion[col];
                if ((inSim && !c.hashed.contains(col)) || stale) sendHashes(id, c, col, budget, send);
            }
            if (looked)
            {
                c.allHashed = hashedAll;
                c.editsSeen = edits;
            }
        }

        // 3. Announce new columns, nearest first.
        if (!c.announced)
        {
            bool all = true;
            for (ColumnCoord col : c.order)
            {
                if (c.sent.contains(col)) continue;
                all = false; // (a column just sent counts next time)
                if (budget == 0) break;
                if (m_cfg.streamFull && !m_world.loaded(col))
                {
                    m_world.require(col, now);
                    break; // keep nearest-first order: wait for this one
                }
                sendColumn(id, c, col, budget, send);
            }
            c.announced = all;
        }

        // 4. Spot audit of one random streamed column outside the simulation radius.
        if (now >= c.nextAudit)
        {
            c.nextAudit = now + m_cfg.auditInterval;
            std::vector<ColumnCoord> candidates;
            for (ColumnCoord col : c.sent)
                if (!c.hashed.contains(col)) candidates.push_back(col);
            if (!candidates.empty())
            {
                std::sort(candidates.begin(), candidates.end(), [](ColumnCoord a, ColumnCoord b)
                {
                    return a.x != b.x ? a.x < b.x : a.z < b.z;
                });
                const ColumnCoord pick = candidates[std::uniform_int_distribution<size_t>(0, candidates.size() - 1)(m_rng)];
                auto& waiters = m_auditWaiters[pick];
                if (waiters.empty()) m_world.requestAudit(pick);
                waiters.push_back(id);
                c.hashed.insert(pick); // don't pick it again
            }
        }
    }
}

} // namespace bq::sim
