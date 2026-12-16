#pragma once
// Something that deterministically produces the voxels of a world column: the overworld's
// WorldGenerator, or a dungeon instance's DungeonGenerator (Stage 5, ADR-0019 / ADR-0021).
// generateColumn() must be pure and thread-safe: the same coordinate always gives the same
// chunks, so clients can build columns locally and the streamer can verify them by hash.
#include "bq/physics/DecorationCollision.h"
#include "bq/schema/Chunk.h"
#include "bq/world/WorldCoords.h"

#include <glm/vec2.hpp>

#include <cmath>
#include <vector>

namespace bq
{

class ColumnSource
{
public:
    virtual ~ColumnSource() = default;
    // All kChunkRows chunks of a column, bottom (kMinChunkY) first.
    virtual std::vector<Chunk> generateColumn(ColumnCoord column) const = 0;
    // Decoration collision volumes overlapping this column (pure and thread-safe).
    virtual std::vector<WorldCollider> columnColliders(ColumnCoord) const { return {}; }
    // Where to stand at (x, z): the top of the ground (overworld) or the floor (dungeons), metres.
    virtual float surfaceHeight(i32 x, i32 z) const = 0;
    // True where the generator puts water over the ground (lakes, streams): nothing spawns there.
    virtual bool wetAt(i32, i32) const { return false; }
    // The nearest dry (x, z) to the given point within `radius` metres (the point itself if dry,
    // or if nothing dry is found).
    glm::vec2 dryNear(float x, float z, float radius = 48.0f) const
    {
        auto dry = [&](float px, float pz)
        { return !wetAt(static_cast<i32>(std::floor(px)), static_cast<i32>(std::floor(pz))); };
        if (dry(x, z)) return {x, z};
        // Rings 2 m apart, a sample every ~2 m around each: the first dry one wins.
        for (float r = 2.0f; r <= radius; r += 2.0f)
        {
            const int n = static_cast<int>(std::ceil(r * 3.14159265f));
            for (int i = 0; i < n; ++i)
            {
                const float a = static_cast<float>(i) * 6.28318531f / static_cast<float>(n);
                const float px = x + r * std::cos(a), pz = z + r * std::sin(a);
                if (dry(px, pz)) return {px, pz};
            }
        }
        return {x, z};
    }
    virtual u64 seed() const = 0;
};

} // namespace bq
