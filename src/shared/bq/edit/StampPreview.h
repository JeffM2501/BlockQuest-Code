#pragma once
// What the Stamp Builder draws (Stage 7, docs/TOOLS_EDITOR.md): the stamp's own voxels at the
// origin with a layer cut-away, and a terrain preview that places the stamp on generated terrain
// with the game's own WorldGenerator and StampPlacer, so foundations, leveling and ramps look
// exactly as they will in game.
#include "bq/edit/StampDocument.h"
#include "bq/schema/Chunk.h"
#include "bq/worldgen/StampPlacer.h"
#include "bq/world/WorldCoords.h"

#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace bq
{
struct WorldGenData;
class WorldGenerator;
} // namespace bq

namespace bq::edit
{

// The stamp at the world origin (local voxel = world voxel). Only layers [minLayer, maxLayer]
// show; "keep terrain" reads as air.
class StampVoxelSampler final : public VoxelSampler
{
public:
    StampVoxelSampler(const StampState& s, i32 minLayer, i32 maxLayer) : m_s(s), m_min(minLayer), m_max(maxLayer) {}
    Voxel voxelAt(i32 x, i32 y, i32 z) const override;

private:
    const StampState& m_s;
    i32 m_min, m_max;
};

// The chunks a stamp of `size` covers at the origin.
std::vector<ChunkCoord> stampChunks(glm::ivec3 size);

struct TerrainPreviewOptions
{
    u64 seed = 1;
    int rotation = 0;        // clockwise quarter turns, 0..3
    std::string biome;       // empty = any
    i32 margin = 16;         // terrain shown around the footprint and its leveling band (metres)
    i32 searchRadius = 24;   // regions searched in each direction for a spot
};

class TerrainPreview
{
public:
    TerrainPreview();
    ~TerrainPreview();
    TerrainPreview(const TerrainPreview&) = delete;
    TerrainPreview& operator=(const TerrainPreview&) = delete;

    // Finds a spot where the game would place this stamp (with the asked rotation and biome) and
    // generates the terrain around it. Returns an error, empty on success. When no spot meets the
    // stamp's max_slope it retries ignoring the slope and says so in `note()`.
    std::string build(const StampState& stamp, const WorldGenData& worldgen, const BlockRegistry& blocks, const TerrainPreviewOptions& opts);
    void clear();

    bool ready() const { return m_placement.has_value(); }
    const PlacedStamp& placement() const { return *m_placement; }
    const std::string& note() const { return m_note; }
    // Generated voxels (air outside the generated area).
    const VoxelSampler& sampler() const;
    // Chunks worth meshing: the generated area between a little below the foundation and a little
    // above the stamp.
    const std::vector<ChunkCoord>& chunks() const { return m_chunks; }
    // World-space box around the stamp (for framing the camera).
    glm::vec3 boundsMin() const;
    glm::vec3 boundsMax() const;

private:
    struct Sampler;
    StampLibrary m_library;
    std::unique_ptr<WorldGenData> m_worldgen; // the content's, with towns off (their parts aren't in m_library)
    std::unique_ptr<WorldGenerator> m_generator;
    std::optional<PlacedStamp> m_placement;
    std::unordered_map<ChunkCoord, Chunk, ChunkCoordHash> m_generated;
    std::unique_ptr<Sampler> m_sampler;
    std::vector<ChunkCoord> m_chunks;
    std::string m_note;
};

} // namespace bq::edit
