#pragma once
// Client-side voxel world: streams chunk columns in around the player, meshes them on worker
// threads and hands finished meshes to the renderer.
//
// Stage 1 source of truth is the local deterministic generator (same Shared code the server runs).
// Stage 2 swaps generation for server-streamed chunks behind the same column interface.
//
// Columns (all kChunkRows chunks of one x/z) are immutable once generated and shared with worker
// jobs through shared_ptr, so meshing never races with unloading.
#include "bq/core/JobSystem.h"
#include "bq/game/GameContent.h"
#include "bq/mesh/ChunkMesher.h"
#include "bq/net/GameMessages.h"
#include "bq/world/WorldCoords.h"
#include "bq/worldgen/Dungeon.h"
#include "bq/worldgen/WorldGenerator.h"

#include <glm/vec3.hpp>

#include <array>
#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace bq::client
{

struct ColumnData
{
    ColumnCoord coord;
    std::vector<Chunk> chunks;                       // kChunkRows, bottom first
    std::array<i32, kChunkSize * kChunkSize> top{};  // world y of the highest cube block, per x/z
    std::array<u64, kChunkRows> hashes{};             // Chunk::contentHash per row (network verification)
};

struct StreamVerifyStats
{
    u64 announced = 0;   // columns the server told us about
    u64 verified = 0;    // columns whose hashes matched our generation
    u64 mismatched = 0;  // chunks whose hash differed (we asked for data)
    u64 downloaded = 0;  // chunks received as data
    u64 revoked = 0;
};

struct ReadyMesh
{
    ChunkCoord coord;
    ChunkMesh mesh;
};

struct WorldStats
{
    u32 columnsLoaded = 0;
    u32 columnsPending = 0;  // generation jobs in flight
    u32 meshesPending = 0;   // meshing jobs in flight
    u32 meshesQueued = 0;    // finished meshes waiting for GPU upload
    u32 chunksMeshed = 0;
    u32 lights = 0;
    size_t voxelBytes = 0;
    double lastGenMs = 0.0, lastMeshMs = 0.0;
};

class ClientWorld : public VoxelSampler
{
public:
    ClientWorld(const GameContent& content, JobSystem& jobs);
    ~ClientWorld() override;

    // (Re)start the world with a seed. Drops everything loaded so far.
    void reset(u64 seed);
    // Stage 5: a dungeon instance instead (built locally from the seed the server sent, exactly
    // like terrain). False if the layout can't be assembled. reset() goes back to the overworld.
    bool resetDungeon(const DungeonDef& def, u64 seed, const std::vector<std::string>& themeTags = {});
    u64 seed() const { return m_seed; }
    // The overworld generator (biomes, POIs), also while in a dungeon.
    const WorldGenerator& generator() const { return *m_generator; }
    // The same, for work on other threads: it stays alive until the last job using it is done.
    std::shared_ptr<const WorldGenerator> sharedGenerator() const { return m_generator; }
    // Counts reset(): placements taken from generator() (town parts point into its caches) are
    // stale once it changes.
    u64 resets() const { return m_resets; }
    const DungeonGenerator* dungeon() const { return m_dungeon.get(); }

    // Per frame: request/unload columns around `focus`, collect job results, schedule meshing.
    void update(const glm::vec3& focus, const glm::vec3& viewDir);

    // Finished meshes for the renderer (at most `budget` per call). Columns unloaded since the
    // mesh was built are skipped automatically.
    std::vector<ReadyMesh> takeMeshes(size_t budget);
    // Columns unloaded since the last call (the renderer frees their GPU meshes).
    std::vector<ColumnCoord> takeUnloaded();

    Voxel voxelAt(i32 wx, i32 wy, i32 wz) const override;
    const ExtraColliderSource* extraColliders() const override { return m_colliders.empty() ? nullptr : &m_colliders; }
    bool columnLoaded(ColumnCoord c) const { return m_columns.contains(c); }
    // The loaded column (immutable: an edit replaces the pointer), or null.
    std::shared_ptr<const ColumnData> column(ColumnCoord c) const
    {
        const auto it = m_columns.find(c);
        return it == m_columns.end() ? nullptr : it->second;
    }
    bool columnReadyAt(const glm::vec3& p) const;
    const std::unordered_map<ChunkCoord, std::vector<MeshLight>, ChunkCoordHash>& lights() const { return m_lights; }
    const std::unordered_map<ChunkCoord, std::vector<MeshParticle>, ChunkCoordHash>& particles() const { return m_particles; }
    // Gather nodes with a model, per meshed chunk (ClientNodes.cpp draws them).
    const std::unordered_map<ChunkCoord, std::vector<MeshNode>, ChunkCoordHash>& nodes() const { return m_nodes; }

    // ---- Network mode (Stage 2): the server decides which columns exist ----------------------
    // Columns are generated only when announced (ColumnInfo), checked against server hashes when
    // given, replaced by ChunkData when the server sends it, and dropped on ColumnUnload.
    void setNetworkMode(bool on) { m_network = on; }
    bool networkMode() const { return m_network; }
    void authorize(const net::ColumnInfo& info);
    void revoke(ColumnCoord c);
    void applyChunkData(Chunk chunk);
    // Single-voxel edit from the server (BlockUpdate). If the column isn't generated yet, the
    // chunk is requested from the server instead (it will arrive as ChunkData).
    bool applyBlockUpdate(i32 wx, i32 wy, i32 wz, Voxel v);
    std::vector<ChunkCoord> takeChunkRequests();
    const StreamVerifyStats& verifyStats() const { return m_verify; }

    void setViewRadius(i32 columns) { m_viewRadius = columns; }
    i32 viewRadius() const { return m_viewRadius; }
    WorldStats stats() const;
    // True once every column within the view radius is loaded and meshed (bench warm-up).
    bool settled() const;

private:
    struct GenResult { u64 epoch; std::shared_ptr<const ColumnData> column; std::vector<WorldCollider> colliders; double ms; };
    struct MeshResult { u64 epoch; ChunkCoord coord; ChunkMesh mesh; double ms; };

    void scheduleGeneration(ColumnCoord center, const glm::vec3& viewDir);
    void scheduleMeshing(ColumnCoord center);
    void unloadFar(ColumnCoord center);
    void insertColumn(std::shared_ptr<const ColumnData> col);
    void verifyPending();
    void markRemesh(ChunkCoord c);
    void dropColumn(ColumnCoord c);

    const GameContent& m_content;
    JobSystem& m_jobs;
    // Shared with the jobs that use them, so a new world needn't wait for the old one's jobs
    // (Stage 17): those give up when they see the epoch has changed.
    std::shared_ptr<const WorldGenerator> m_generator;
    std::shared_ptr<const DungeonGenerator> m_dungeon;
    std::shared_ptr<const ColumnSource> m_source; // what columns are generated from: m_generator or m_dungeon
    void clearColumns();
    u64 m_seed = 0;
    std::atomic<u64> m_epoch{0}; // counts worlds; jobs of an older one are stale
    u64 m_resets = 0;
    i32 m_viewRadius = 12;

    std::unordered_map<ColumnCoord, std::shared_ptr<const ColumnData>, ColumnCoordHash> m_columns;
    ColumnColliderIndex m_colliders;
    std::unordered_set<ColumnCoord, ColumnCoordHash> m_genInFlight;
    // Per column, which rows have been meshed (or queued).
    std::unordered_map<ColumnCoord, u32, ColumnCoordHash> m_meshedRows;
    std::unordered_map<ChunkCoord, std::vector<MeshLight>, ChunkCoordHash> m_lights;
    std::unordered_map<ChunkCoord, std::vector<MeshParticle>, ChunkCoordHash> m_particles;
    std::unordered_map<ChunkCoord, std::vector<MeshNode>, ChunkCoordHash> m_nodes;
    std::deque<ReadyMesh> m_ready;
    std::vector<ColumnCoord> m_unloaded;
    u32 m_meshInFlight = 0;
    u32 m_chunksMeshed = 0;
    ColumnCoord m_lastCenter{INT32_MIN, INT32_MIN};

    std::mutex m_resultMutex;
    std::vector<GenResult> m_genResults;
    std::vector<MeshResult> m_meshResults;
    double m_lastGenMs = 0.0, m_lastMeshMs = 0.0;

    // Network mode.
    bool m_network = false;
    std::unordered_set<ColumnCoord, ColumnCoordHash> m_authorized;
    struct Expected
    {
        std::array<u64, kChunkRows> hashes{};
        int waitFrames = 0; // edited columns: give the pushed ChunkData a moment to arrive first
    };
    std::unordered_map<ColumnCoord, Expected, ColumnCoordHash> m_expected;
    std::unordered_map<ChunkCoord, Chunk, ChunkCoordHash> m_overrides; // server data, kept while authorized
    std::vector<ChunkCoord> m_requests;
    StreamVerifyStats m_verify;
};

} // namespace bq::client
