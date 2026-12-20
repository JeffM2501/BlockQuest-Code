#pragma once
// The Stamp Builder's document (Stage 7): a POI stamp's metadata and voxel body with brushes,
// region tools and undo. Saves the runtime format directly: JSON text layers, or a .bqstamp body
// file once the stamp is larger than kStampTextLayerLimit voxels (docs/STAMPS.md).
#include "bq/edit/EditDocument.h"
#include "bq/schema/Stamp.h"

#include <glm/vec3.hpp>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bq
{
class BlockRegistry;
namespace vfs
{
class Vfs;
}
} // namespace bq

namespace bq::edit
{

inline constexpr size_t kStampTextLayerLimit = 32768; // voxels; larger stamps save a binary body
inline constexpr i32 kMaxStampEdge = 256;

struct StampState
{
    StampMeta meta; // meta.size always equals body.size
    StampBody body;
    std::string extraJson = "{}"; // top-level keys the editor doesn't know, kept on save
};

// A copied region: voxels (x + z*sx + y*sx*sz, like a body) and the markers inside it, in
// region-local coordinates.
struct StampClipboard
{
    glm::ivec3 size{0};
    std::vector<Voxel> voxels;
    std::vector<StampMarker> markers;
    std::vector<StampZone> zones;
    std::vector<StampDecoration> decorations;
    std::vector<StampVfx> vfx;
    bool empty() const { return voxels.empty(); }
};

// Property changes for the block cells of a region (the Selected block panel). Unset fields stay
// as they are. Height applies to partial blocks; a partial block given a height of Full becomes a
// full block, and a full block given a lower height becomes partial.
struct BlockChange
{
    std::optional<MaterialId> material;
    std::optional<VoxelShape> shape; // Full, Partial, Ramp, InnerCorner or OuterCorner
    std::optional<HeightLevel> height;
    std::optional<Orientation> orient;
};

// What the block cells of a region have in common (unset where they differ).
struct BlockSummary
{
    size_t blocks = 0; // block cells (not air or "keep terrain")
    std::optional<MaterialId> material;
    std::optional<VoxelShape> shape;
    std::optional<HeightLevel> height; // HeightLevel::Full for full blocks
    std::optional<Orientation> orient;
};

// The voxel `v` becomes under `c`, or nullopt when its block doesn't allow the resulting shape.
std::optional<Voxel> changeBlock(Voxel v, const BlockChange& c, const BlockRegistry& blocks);

struct StampIssue
{
    std::string message;
    std::optional<glm::ivec3> pos; // the voxel or marker it concerns, when there is one
};

struct StampSaveResult
{
    std::string json;
    std::vector<u8> body;   // non-empty when the stamp saves a .bqstamp body
    std::string bodyFile;   // "<id>.bqstamp", next to the JSON
    std::string error;
    bool binary() const { return !body.empty(); }
};

// Voxel orientation changes for region rotation (clockwise seen from above: N -> E) and
// mirroring (across x: east <-> west; across z: north <-> south). Only ramps and corners turn.
Voxel rotateVoxel(Voxel v, int quarterTurnsCW);
Voxel mirrorVoxel(Voxel v, bool acrossX);
StampClipboard rotateClipboard(const StampClipboard& c, int quarterTurnsCW);
StampClipboard mirrorClipboard(const StampClipboard& c, bool acrossX);

// What the cursor points at (the Stamp Builder's brushes). Cells are local stamp voxels.
struct StampPick
{
    bool hit = false;
    bool voxel = false;         // true: `cell` is a block; false: the floor plane under `cell`
    glm::ivec3 cell{0};
    glm::ivec3 normal{0, 1, 0}; // the face the ray entered through
    // Where a placed block goes: next to the block that was hit, or on the floor cell.
    glm::ivec3 place() const { return voxel ? cell + normal : cell; }
};

// Casts a ray (stamp-local metres, 1 voxel = 1 m) against the stamp's blocks on layers
// [minLayer, maxLayer], then against the floor plane y = minLayer inside the footprint. "Keep
// terrain" and air cells don't stop the ray.
StampPick pickStamp(const StampState& s, glm::vec3 origin, glm::vec3 dir, i32 minLayer, i32 maxLayer);

// Writes a stamp in the runtime format. `forceBinary` always writes a body file.
StampSaveResult encodeStamp(const StampState& s, const BlockRegistry& blocks, bool forceBinary = false);
std::string_view markerTypeName(StampMarkerType t);

class StampDocument : public EditDocument<StampState>
{
public:
    explicit StampDocument(const BlockRegistry& blocks) : m_blocks(&blocks) {}

    // A new stamp of "keep terrain" cells.
    void newStamp(std::string id, glm::ivec3 size);
    // Loads a .stamp.json (and its body_file through `vfs`). Returns an error, empty on success.
    std::string open(std::string_view jsonText, const vfs::Vfs* vfs = nullptr, std::string_view virtualPath = {});

    const BlockRegistry& blocks() const { return *m_blocks; }
    glm::ivec3 size() const { return state().body.size; }
    bool inside(glm::ivec3 p) const;
    Voxel at(glm::ivec3 p) const; // keep outside the bounds

    // Brushes. Corners are inclusive and may come in any order; cells outside the bounds are
    // skipped. Return false when nothing changed (no undo point is recorded then).
    bool setVoxel(glm::ivec3 p, Voxel v, u64 mergeKey = 0); // a merge key makes a drag stroke one step
    bool fillBox(glm::ivec3 a, glm::ivec3 b, Voxel v, bool hollow = false);
    bool line(glm::ivec3 a, glm::ivec3 b, Voxel v);
    bool floodFillLayer(glm::ivec3 start, Voxel v); // 4-connected cells equal to the start, on its layer
    // Changes the block of every block cell in the box, keeping shapes and orientations (blocks
    // that don't allow a cell's shape keep their old material there).
    bool paint(glm::ivec3 a, glm::ivec3 b, MaterialId material, u64 mergeKey = 0);
    // Changes the properties of every block cell in the box (air and "keep terrain" are left
    // alone). Cells whose block doesn't allow the new shape stay as they were; `skipped` counts them.
    bool changeBlocks(glm::ivec3 a, glm::ivec3 b, const BlockChange& c, size_t* skipped = nullptr);
    // Replaces every block cell with material `from` across the entire stamp with `to`, keeping
    // shapes and orientations. Cells whose shape `to` doesn't allow stay as they were.
    bool replaceMaterial(MaterialId from, MaterialId to, size_t* replaced = nullptr, size_t* skipped = nullptr);
    BlockSummary summarize(glm::ivec3 a, glm::ivec3 b) const;

    // Regions.
    StampClipboard copy(glm::ivec3 a, glm::ivec3 b) const;
    bool cut(glm::ivec3 a, glm::ivec3 b, StampClipboard& out); // leaves "keep terrain"
    // Pastes with the clipboard's minimum corner at `at`. `skipKeep`: keep cells don't overwrite.
    bool paste(const StampClipboard& c, glm::ivec3 at, bool skipKeep = true);
    // Turns (clockwise from above) or mirrors a region in place, as one undo step. The result
    // keeps the region's minimum corner; cells that end up outside the stamp are dropped and the
    // cells it leaves become "keep terrain". `mirror`: 0 none, 1 across x (east <-> west),
    // 2 across z (north <-> south); applied after the turn.
    bool transformRegion(glm::ivec3 a, glm::ivec3 b, int quarterTurnsCW, int mirror = 0);

    // Settings. `shift` moves the old contents (voxels, markers, anchor, doors) inside the new
    // bounds; anything that falls outside is dropped.
    bool resize(glm::ivec3 newSize, glm::ivec3 shift = glm::ivec3(0));
    // Replaces the metadata (size stays the body's). Use a merge key for typing / dragging.
    bool setMeta(const StampMeta& meta, u64 mergeKey = 0);
    bool addMarker(const StampMarker& m);
    bool removeMarker(size_t index);
    bool setMarker(size_t index, const StampMarker& m, u64 mergeKey = 0);
    bool addZone(const StampZone& z);
    bool removeZone(size_t index);
    bool setZone(size_t index, const StampZone& z, u64 mergeKey = 0);
    bool addDecoration(const StampDecoration& d);
    bool removeDecoration(size_t index);
    bool setDecoration(size_t index, const StampDecoration& d, u64 mergeKey = 0);
    // Changes `index`'s parent (-1 = stamp root), refusing cycles and preserving its stamp-local transform.
    bool reparentDecoration(size_t index, i32 newParent);
    // Duplicates `index` and all of its descendant decorations & child VFX; returns the new root index or -1.
    int duplicateDecoration(size_t index);
    bool addVfx(const StampVfx& v);
    bool removeVfx(size_t index);
    bool setVfx(size_t index, const StampVfx& v, u64 mergeKey = 0);
    // Changes `index`'s parent decoration (-1 = stamp root), preserving its stamp-local position.
    bool reparentVfx(size_t index, i32 newParent);

    // Everything the game would refuse, plus voxels a block doesn't allow, with positions.
    std::vector<StampIssue> validate() const;
    StampSaveResult save(bool forceBinary = false) const { return encodeStamp(state(), *m_blocks, forceBinary); }

private:
    static Voxel normalized(Voxel v);
    size_t index(glm::ivec3 p) const;
    const BlockRegistry* m_blocks;
};

} // namespace bq::edit
