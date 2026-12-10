#pragma once
// CPU linear-space texture compositor & LRU dynamic composite atlas cache (layered_textures_plan.md).
// GPU-free so it is unit-tested in Shared; ClientCore uploads only the dirty sub-rects each frame.
#include "bq/model/AppearanceCatalog.h"
#include "bq/render/AtlasPacker.h"

#include <glm/vec4.hpp>

#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace bq::vfs
{
class Vfs;
}

namespace bq::model
{

inline constexpr i32 kCompositeTexSize = 32;
inline constexpr i32 kCompositeTexGutter = 2;
inline constexpr i32 kCompositeTexSlot = kCompositeTexSize + 2 * kCompositeTexGutter; // 36
inline constexpr i32 kCompositeAtlasSize = 1024; // 28 x 28 = 784 slots (~4 MB GPU RGBA8)

// Holds decoded source layer PNGs under assets:/textures/models/layers/ on CPU.
class LayerLibrary
{
public:
    bool load(const vfs::Vfs& vfs, std::vector<std::string>* warnings = nullptr);
    void clear() { m_images.clear(); }
    void add(TileImage img); // for unit tests & programmatic layers
    const TileImage* find(const std::string& id) const;
    size_t count() const { return m_images.size(); }

private:
    std::unordered_map<std::string, TileImage> m_images;
};

// Composite an ordered stack of LayerOps into a `size x size` RGBA8 sRGB buffer (linear-light blending).
// Returns false if no layer texture in `ops` could be found.
bool compositeLayers(std::span<const LayerOp> ops, const LayerLibrary& lib, i32 size, std::vector<u8>& outRgba);

// One dirty 36 x 36 (tile + extruded gutter) sub-rect ready for SDL_UploadToGPUTexture.
struct DirtyCompositeSlot
{
    i32 x = 0, y = 0;
    i32 w = kCompositeTexSlot, h = kCompositeTexSlot;
    std::vector<u8> rgba; // w * h * 4
};

struct CompositeCacheStats
{
    i32 usedSlots = 0;
    i32 capacity = 0;
    u64 hits = 0;
    u64 misses = 0;
    u64 evictions = 0;
    u64 uploads = 0;
};

// Fixed-size LRU slot cache mapping per-face u64 stack hashes -> UV rects in the composite GPU atlas.
class CompositeAtlasCache
{
public:
    explicit CompositeAtlasCache(i32 atlasSize = kCompositeAtlasSize);

    void clear();
    i32 atlasSize() const { return m_atlasSize; }
    i32 capacity() const { return static_cast<i32>(m_slots.size()); }

    // Look up or lazily composite `stack` for `frame`.
    // If `budgetRemaining` is non-null and <= 0 on a cache miss, returns nullopt (graceful 1-frame fallback).
    std::optional<glm::vec4> resolve(const FaceLayerStack& stack, const LayerLibrary& lib, u64 frame,
        i32* budgetRemaining = nullptr);

    // Drain newly composited slots to upload via Renderer::uploadCompositeSlots().
    std::vector<DirtyCompositeSlot> takeDirtyUploads();
    bool hasDirtyUploads() const { return !m_dirty.empty(); }

    // CPU pixel lookup for ModelIcon / UI portraits (returns kCompositeTexSize x kCompositeTexSize RGBA).
    const std::vector<u8>* pixelsForHash(u64 hash) const;

    CompositeCacheStats stats() const { return m_stats; }

private:
    struct Slot
    {
        u64 hash = 0;
        u64 lastFrame = 0;
        bool occupied = false;
        glm::vec4 uvRect{0.0f};
        std::vector<u8> pixels; // kCompositeTexSize x kCompositeTexSize x 4 (no gutter)
    };

    i32 m_atlasSize = kCompositeAtlasSize;
    i32 m_perRow = 1;
    std::vector<Slot> m_slots;
    std::unordered_map<u64, i32> m_byHash;
    std::vector<DirtyCompositeSlot> m_dirty;
    CompositeCacheStats m_stats{};
};

} // namespace bq::model
