#pragma once
// Drawing primitive models (Stage 7, docs/MODELS_AND_ANIMATION.md): the unit meshes of each
// primitive, the face-texture atlas, and the per-part instance data the renderer's model pipeline
// takes. GPU-free, so it is unit-tested; ClientCore uploads the results.
#include "bq/model/Model.h"
#include "bq/render/AtlasPacker.h"

#include <glm/vec2.hpp>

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

// ---- unit meshes --------------------------------------------------------------------------------

// One vertex of a unit primitive (centred, extent 1). `face` (0..5, +X -X +Y -Y +Z -Z) picks the
// colour and texture; `uv` is the position projected onto that face (0..1, v down).
struct PrimVertex
{
    glm::vec3 pos{0.0f};
    glm::vec3 normal{0.0f};
    glm::vec2 uv{0.0f};
    u32 face = 0;
};
static_assert(sizeof(PrimVertex) == 36);

struct PrimitiveMesh
{
    std::vector<PrimVertex> vertices;
    std::vector<u16> indices; // triangles, counter-clockwise seen from outside
};

// Box: six quads. Wedge: a ramp, full height at -Z, nothing at +Z (the slope counts as +Y).
// Cylinder: along y, `segments` sides. Sphere: `segments` around, segments / 2 rings. Plane: a
// 1 x 1 quad in xz, both sides (+Y front, -Y back) with matching UVs so alpha-cutout textures line
// up on both sides. TriPyramid: 3-sided pyramid (radius 0.5, height 1). Pyramid: 4-sided pyramid
// (1 x 1 x 1). HalfCylinder: half of a cylinder along y (-Z side, flat +Z cut), `segments` sides.
// Cone: along y, apex at +Y, base radius 0.5, `segments` sides. Ring4 / Ring6 / Ring8: hollow
// prism along y with a hole of inner radius ratio `segments`% (1..99) of outer radius.
// Curved surfaces use the face their normal points at most.
PrimitiveMesh buildPrimitiveMesh(Primitive p, u8 segments);
u32 dominantFace(const glm::vec3& n);
// The texture axes of a face seen from outside: u to the right, v down. Top: north is up.
void faceAxes(u32 face, glm::vec3& right, glm::vec3& down);
// Which meshes differ: round primitives by segment count, rings by inner ratio percent.
inline u16 meshKey(Primitive p, u8 segments)
{
    return static_cast<u16>((static_cast<u16>(p) << 8) | (isRound(p) || isRing(p) ? segments : 0));
}

// ---- face textures ------------------------------------------------------------------------------

inline constexpr i32 kModelTexMax = 64;    // texture size (16 x 16 and 32 x 32 textures are scaled up)
inline constexpr i32 kModelTexGutter = 2;  // extruded edge around each slot
inline constexpr i32 kModelTexSlot = kModelTexMax + 2 * kModelTexGutter;

// Every PNG under assets:/textures/models and assets:/textures/blocks (prefixed "blocks/") packed
// into one RGBA atlas (sRGB, no mips: pixel art).
struct ModelAtlas
{
    i32 size = 0;
    std::vector<u8> rgba;                              // size x size x 4
    std::unordered_map<std::string, glm::vec4> rects;  // id -> {u0, v0, du, dv} in atlas UV
    std::vector<std::string> warnings;
};

// Images must be 16 x 16, 32 x 32 or 64 x 64; others are skipped with a warning. Sorted by id.
std::optional<ModelAtlas> packModelTextures(std::vector<TileImage> images, i32 maxSize, std::string* error = nullptr);
std::optional<ModelAtlas> buildModelAtlas(const vfs::Vfs& vfs, i32 maxSize, std::string* error = nullptr);

// PNG (RGBA8, uncompressed deflate blocks) for the Editor's pixel painter.
std::vector<u8> encodePng(i32 width, i32 height, std::span<const u8> rgba);

// Ray against the unit box or unit XZ plane under `m`: ray parameter where it enters, or negative.
float rayUnitBox(const glm::mat4& m, glm::vec3 origin, glm::vec3 dir);
float rayUnitPlane(const glm::mat4& m, glm::vec3 origin, glm::vec3 dir);
// The node whose primitive (posed by `nodeMats`) the ray hits first, or -1. Editor picking.
i32 pickPrimitive(const Model& m, const std::vector<glm::mat4>& nodeMats, glm::vec3 origin, glm::vec3 dir);

// ---- instances ----------------------------------------------------------------------------------

// One primitive drawn by the model pipeline (shaders/model.*.hlsl): 80 bytes.
struct ModelInstance
{
    float rows[3][4];   // world matrix rows (unit primitive -> world)
    u32 faceColor[6];   // 0xRRGGBBAA per face
    u32 texBase;        // first of 6 face rects in the draw list's faceRects
    u32 texFlags;       // bits 0..5: face textured; bits 8 + 2 * face: quarter turns; bit 24: highlight; bits 25..30: composite atlas
};
inline constexpr u32 kTexFlagHighlight = 1u << 24; // hover glow (FrameView::highlightColor)
inline constexpr u32 kTexFlagCompositeBase = 25u;  // bits 25..30: per-face flag to sample the runtime composite atlas
static_assert(sizeof(ModelInstance) == 80);

// Optional per-face texture override (e.g. a runtime-composited head/hair/glasses tile).
struct FaceOverride
{
    std::string_view nodeName;
    u8 face = 5;            // 0..5 (+X -X +Y -Y +Z -Z)
    glm::vec4 uvRect{0.0f}; // {u0, v0, du, dv} in target atlas
    bool compositeAtlas = true;
    bool bakeColorWhite = true; // bypass node slot colour when base skin is baked into the texture
};

struct ModelDraw
{
    u16 mesh = 0; // meshKey(primitive, segments)
    ModelInstance inst{};
};

struct ModelDrawList
{
    std::vector<ModelDraw> draws;
    std::vector<glm::vec4> faceRects; // {u0, v0, du, dv} per textured face, 6 per textured part
    void clear()
    {
        draws.clear();
        faceRects.clear();
    }
};

// Appends every primitive of a model. `nodeMatrices` from evaluate(); `slotColors` replace the
// model's own slot colours (index = MaterialSlot); `atlas` may be null (no textures).
// `tint` multiplies every colour (0xRRGGBBAA, 0xFFFFFFFF = none).
void appendModel(ModelDrawList& out, const Model& m, const std::vector<glm::mat4>& nodeMatrices, const glm::mat4& world,
    const std::array<u32, kMaterialSlotCount>& slotColors, const ModelAtlas* atlas, u32 tint = 0xFFFFFFFFu,
    std::span<const u8> only = {}, // non-empty: only nodes whose entry is set (first-person arms)
    std::span<const FaceOverride> overrides = {});

struct OrderedModelGroup
{
    u16 mesh = 0;
    u32 first = 0;
    u32 count = 0;
};

struct OrderedModelDraws
{
    std::vector<u32> order; // indices into the input draws: opaque (by mesh), then translucent (back-to-front)
    std::vector<OrderedModelGroup> opaqueGroups;
    std::vector<OrderedModelGroup> translucentGroups;
};

// True when any face of the primitive has alpha < 255.
bool isTranslucentDraw(const ModelDraw& d);

// Splits draws (up to maxInstances) into opaque batches (sorted by mesh) followed by translucent
// draws sorted back-to-front from `cameraPos`, with contiguous same-mesh runs grouped.
OrderedModelDraws orderModelDraws(std::span<const ModelDraw> draws, size_t maxInstances, const glm::vec3& cameraPos);

} // namespace bq::model
