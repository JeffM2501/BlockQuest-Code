#pragma once
// Loads POI stamps from assets:/stamps/<id>/<id>.stamp.json and cooks their voxel bodies.
//
// Until the Stage 7 Stamp Builder exists, stamp bodies are authored as JSON text layers
// (see docs/STAMPS.md, ADR-0008):
//
//   "palette": { "#": "cobblestone", ".": "air", "^": {"block":"thatch","shape":"ramp","orient":"N"} },
//   "layers":  [ [ "#####", "#...#", ... ],   // layer 0 = bottom (y = 0); rows are z (north first);
//                ... ]                         // characters are x (west first)
//
// A space always means "keep terrain". If the stamp JSON names a "body_file" (a binary BQST
// .bqstamp next to it), that body is used instead of layers.
#include "bq/schema/Stamp.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bq::vfs { class Vfs; }

namespace bq {

class BlockRegistry;

struct CookedStamp {
    StampMeta meta;
    StampBody body;
    MaterialId foundationId = 0; // 0 = use the stamp's own bottom-layer block per column

    Voxel at(i32 x, i32 y, i32 z) const {
        return body.voxels[static_cast<size_t>(x + z * body.size.x + y * body.size.x * body.size.z)];
    }
};

struct StampCookResult {
    std::optional<StampBody> body;
    std::string error;
};

// Parse "palette" + "layers" from the stamp JSON into a body. Block names resolve via `blocks`.
StampCookResult cookStampLayers(std::string_view jsonText, const StampMeta& meta, const BlockRegistry& blocks);

// Full load: metadata + body (layers or body_file) + foundation block.
struct StampLoadResult {
    std::optional<CookedStamp> stamp;
    std::string error;
};
StampLoadResult loadStamp(std::string_view jsonText, const BlockRegistry& blocks, const vfs::Vfs* vfs = nullptr,
                          std::string_view jsonVirtualPath = {});

// Cooked stamp cache (Release packs, docs/VFS_AND_ASSETS.md): assets:/cooked/stamps/<id>.bqstamp
// holds the body cooked from the stamp JSON plus that JSON's hash. A stale entry (the JSON
// changed) is ignored and the layers are cooked as usual.
std::string cookedStampPath(std::string_view id);
std::vector<u8> encodeCookedStamp(std::string_view jsonText, const StampBody& body);
bool stampFromCookedCache(std::span<const u8> data, std::string_view jsonText, glm::ivec3 size, StampBody& out);

class StampLibrary {
public:
    // Loads every assets:/stamps/**/*.stamp.json. Returns false (with error) on the first bad stamp.
    bool load(const vfs::Vfs& vfs, const BlockRegistry& blocks, std::string* error);
    void add(CookedStamp stamp) { m_stamps.push_back(std::move(stamp)); }

    const std::vector<CookedStamp>& stamps() const { return m_stamps; }
    const CookedStamp* find(std::string_view id) const;
    // Largest horizontal half-extent + leveling radius over all stamps; the placer keeps this
    // margin from region borders so POIs never overlap.
    i32 maxReach() const;

private:
    std::vector<CookedStamp> m_stamps;
};

} // namespace bq
