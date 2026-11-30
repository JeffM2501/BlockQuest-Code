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
#include "bq/world/WorldCoords.h"
#include "bq/worldgen/WorldGenerator.h"

#include <glm/vec3.hpp>

#include <array>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace bq::client {

struct ColumnData {
    ColumnCoord coord;
    std::vector<Chunk> chunks;                       // kChunkRows, bottom first
    std::array<i32, kChunkSize * kChunkSize> top{};  // world y of the highest cube block, per x/z
};

struct ReadyMesh {
    ChunkCoord coord;
    ChunkMesh mesh;
};

struct WorldStats {
    u32 columnsLoaded = 0;
    u32 columnsPending = 0;  // generation jobs in flight
    u32 meshesPending = 0;   // meshing jobs in flight
    u32 meshesQueued = 0;    // finished meshes waiting for GPU upload
    u32 chunksMeshed = 0;
    u32 lights = 0;
    size_t voxelBytes = 0;
    double lastGenMs = 0.0, lastMeshMs = 0.0;
};

class ClientWorld : public VoxelSampler {
public:
    ClientWorld(const GameContent& content, JobSystem& jobs);
    ~ClientWorld() override;

    // (Re)start the world with a seed. Drops everything loaded so far.
    void reset(u64 seed);
    u64 seed() const { return m_seed; }
    const WorldGenerator& generator() const { return *m_generator; }

    // Per frame: request/unload columns around `focus`, collect job results, schedule meshing.
    void update(const glm::vec3& focus, const glm::vec3& viewDir);

    // Finished meshes for the renderer (at most `budget` per call). Columns unloaded since the
    // mesh was built are skipped automatically.
    std::vector<ReadyMesh> takeMeshes(size_t budget);
    // Columns unloaded since the last call (the renderer frees their GPU meshes).
    std::vector<ColumnCoord> takeUnloaded();

    Voxel voxelAt(i32 wx, i32 wy, i32 wz) const override;
    bool columnLoaded(ColumnCoord c) const { return m_columns.contains(c); }
    bool columnReadyAt(const glm::vec3& p) const;
    const std::unordered_map<ChunkCoord, std::vector<MeshLight>, ChunkCoordHash>& lights() const { return m_lights; }

    void setViewRadius(i32 columns) { m_viewRadius = columns; }
    i32 viewRadius() const { return m_viewRadius; }
    WorldStats stats() const;
    // True once every column within the view radius is loaded and meshed (bench warm-up).
    bool settled() const;

private:
    struct GenResult { u64 epoch; std::shared_ptr<const ColumnData> column; double ms; };
    struct MeshResult { u64 epoch; ChunkCoord coord; ChunkMesh mesh; double ms; };

    void scheduleGeneration(ColumnCoord center, const glm::vec3& viewDir);
    void scheduleMeshing(ColumnCoord center);
    void unloadFar(ColumnCoord center);

    const GameContent& m_content;
    JobSystem& m_jobs;
    std::unique_ptr<WorldGenerator> m_generator;
    u64 m_seed = 0;
    u64 m_epoch = 0;
    i32 m_viewRadius = 12;

    std::unordered_map<ColumnCoord, std::shared_ptr<const ColumnData>, ColumnCoordHash> m_columns;
    std::unordered_set<ColumnCoord, ColumnCoordHash> m_genInFlight;
    // Per column, which rows have been meshed (or queued).
    std::unordered_map<ColumnCoord, u32, ColumnCoordHash> m_meshedRows;
    std::unordered_map<ChunkCoord, std::vector<MeshLight>, ChunkCoordHash> m_lights;
    std::deque<ReadyMesh> m_ready;
    std::vector<ColumnCoord> m_unloaded;
    u32 m_meshInFlight = 0;
    u32 m_chunksMeshed = 0;
    ColumnCoord m_lastCenter{INT32_MIN, INT32_MIN};

    std::mutex m_resultMutex;
    std::vector<GenResult> m_genResults;
    std::vector<MeshResult> m_meshResults;
    double m_lastGenMs = 0.0, m_lastMeshMs = 0.0;
};

} // namespace bq::client
