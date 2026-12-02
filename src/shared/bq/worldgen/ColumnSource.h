#pragma once
// Something that deterministically produces the voxels of a world column: the overworld's
// WorldGenerator, or a dungeon instance's DungeonGenerator (Stage 5, ADR-0019 / ADR-0021).
// generateColumn() must be pure and thread-safe: the same coordinate always gives the same
// chunks, so clients can build columns locally and the streamer can verify them by hash.
#include "bq/schema/Chunk.h"
#include "bq/world/WorldCoords.h"

#include <vector>

namespace bq {

class ColumnSource {
public:
    virtual ~ColumnSource() = default;
    // All kChunkRows chunks of a column, bottom (kMinChunkY) first.
    virtual std::vector<Chunk> generateColumn(ColumnCoord column) const = 0;
    // Where to stand at (x, z): the top of the ground (overworld) or the floor (dungeons), metres.
    virtual float surfaceHeight(i32 x, i32 z) const = 0;
    virtual u64 seed() const = 0;
};

} // namespace bq
