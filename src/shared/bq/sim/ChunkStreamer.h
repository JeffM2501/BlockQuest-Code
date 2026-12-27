#pragma once
// Server side of hybrid, hash-verified chunk streaming (ADR-0009, docs/NETCODE.md).
//
// For every client, columns within its stream radius are announced nearest-first:
//   - unmodified columns: a 14-byte "Generate" token; the client builds them from the seed;
//   - columns inside the simulation radius (which the server has loaded anyway): their 8 chunk
//     hashes follow as soon as the server has generated them, and the client verifies;
//   - spot audits: every `auditInterval` one random streamed column is hashed on a worker and
//     its hashes are sent, so every column can be checked over time;
//   - modified columns (version > 0), clients that asked for data after a hash mismatch, and
//     `streamFull` mode get full ChunkData blobs.
// Columns leaving radius + 2 are unloaded with ColumnUnload. Sending is capped per tick in bytes
// and paused while too much reliable data is unacknowledged (backpressure).
#include "bq/net/GameMessages.h"
#include "bq/sim/ServerWorld.h"

#include <deque>
#include <functional>
#include <random>
#include <unordered_map>
#include <unordered_set>

namespace bq::sim
{

struct StreamConfig
{
    u8 radiusMax = 12;
    u8 simRadius = 2;
    u32 budgetBytesPerTick = 4096;
    u32 maxInFlightBytes = 96 * 1024;
    double auditInterval = 1.0;
    bool streamFull = false; // send every chunk as data (worst-case bandwidth test)
};

struct StreamStats
{
    u64 generateTokens = 0, hashInfos = 0, chunkDatas = 0, unloads = 0, audits = 0, requests = 0;
    u64 bytes = 0;
};

class ChunkStreamer
{
public:
    using SendFn = std::function<void(u32 clientId, const net::Packet& packet)>;

    ChunkStreamer(ServerWorld& world, StreamConfig cfg) : m_world(world), m_cfg(cfg) {}

    void addClient(u32 clientId, u8 requestedRadius, double now);
    void removeClient(u32 clientId);
    void onChunkRequest(u32 clientId, const net::ChunkRequest& r);
    // Called once per tick. `inFlight(clientId)` = unacknowledged reliable bytes for the client.
    void update(const std::unordered_map<u32, glm::vec3>& clientPositions, double now, const SendFn& send,
        const std::function<u32(u32)>& inFlight);

    // A single voxel changed (after ServerWorld::setVoxel): send `blockUpdate` to every client that
    // already has the column and mark the new version as delivered, so the column isn't re-sent.
    // Clients that receive the column later get it as ChunkData (version > 0). Returns recipients.
    size_t notifyEdit(ColumnCoord col, const net::Packet& blockUpdate, const SendFn& send);

    u8 radiusFor(u32 clientId) const;
    // The client wants to see further or less far (Stage 17): columns come or go from the next update.
    void setRadius(u32 clientId, i32 radius);
    size_t sentColumns(u32 clientId) const;
    const StreamStats& stats() const { return m_stats; }

private:
    struct Client
    {
        u8 radius = 12;
        std::unordered_set<ColumnCoord, ColumnCoordHash> sent;      // announced (Generate or hashes)
        std::unordered_set<ColumnCoord, ColumnCoordHash> hashed;    // got real hashes
        std::unordered_map<ColumnCoord, u32, ColumnCoordHash> sentVersion;
        std::vector<ColumnCoord> order; // desired columns, nearest first
        ColumnCoord centre{INT32_MIN, INT32_MIN};
        std::deque<ChunkCoord> dataQueue; // chunks to send as ChunkData
        double nextAudit = 0.0;
        // Nothing left to look for until the client moves on or the world is edited: most ticks
        // skip the scans of `order`.
        bool announced = false;       // every column in `order` is sent
        bool allHashed = false;       // every column in the simulation radius has its hashes
        u64 editsSeen = 0;            // ServerWorld::edits() when no sent column was behind
    };

    void sendColumn(u32 id, Client& c, ColumnCoord col, u32& budget, const SendFn& send);
    bool sendHashes(u32 id, Client& c, ColumnCoord col, u32& budget, const SendFn& send);

    ServerWorld& m_world;
    StreamConfig m_cfg;
    std::unordered_map<u32, Client> m_clients;
    std::unordered_map<ColumnCoord, std::vector<u32>, ColumnCoordHash> m_auditWaiters;
    std::mt19937 m_rng{12345};
    StreamStats m_stats;
};

} // namespace bq::sim
