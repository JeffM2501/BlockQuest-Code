#pragma once
// Primitive models (Stage 7, docs/MODELS_AND_ANIMATION.md): a parent-first hierarchy of rigid
// nodes, each optionally carrying one primitive shape. Players, creatures, gear parts and props
// are built from these in the Editor and drawn by the client. Binary "BQMD" files in
// assets/models (Git LFS); `dumpModelJson` prints one as text for review.
#include "bq/core/Types.h"

#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bq::model
{

inline constexpr u16 kModelFormatVersion = 1;
inline constexpr size_t kMaxModelNodes = 1024;

enum class Primitive : u8 { None = 0, Box, Wedge, Cylinder, Sphere, Plane, TriPyramid, Pyramid, HalfCylinder, Cone, Ring4, Ring6, Ring8 };
inline constexpr u8 kPrimitiveCount = 13;

inline bool isRing(Primitive p) { return p == Primitive::Ring4 || p == Primitive::Ring6 || p == Primitive::Ring8; }
inline bool isRound(Primitive p)
{
    return p == Primitive::Cylinder || p == Primitive::Sphere || p == Primitive::HalfCylinder || p == Primitive::Cone;
}

// Where a node's colour comes from. Fixed uses the node's face colours; the slots take their
// colour from the model's slot defaults or, in game, from the wearer / crafted material.
enum class MaterialSlot : u8 { Fixed = 0, Skin, Primary, Accent, Material };
inline constexpr u8 kMaterialSlotCount = 5;

// Face order for colours and textures: +X, -X, +Y, -Y, +Z, -Z.
inline constexpr size_t kFaceCount = 6;

struct FaceTexture
{
    i16 texture = -1;           // index into Model::textures; -1 = plain colour
    u8 rotation = 0;            // quarter turns, 0..3
    glm::vec4 uv{0, 0, 1, 1};   // offset.xy, scale.xy within the texture (0..1)
    friend bool operator==(const FaceTexture&, const FaceTexture&) = default;
};

struct ModelNode
{
    std::string name;
    i32 parent = -1; // index of an earlier node, or -1 for a root

    // Rest transform relative to the parent: the pivot sits at `position`; rotation and scale
    // apply around the pivot.
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};

    Primitive primitive = Primitive::None;
    glm::vec3 size{1.0f};   // primitive extent (metres) before the node's scale
    glm::vec3 offset{0.0f}; // primitive centre relative to the pivot
    u8 segments = 12;       // cylinder / sphere / cone sides (3..64), or ring inner ratio percent (1..99)

    MaterialSlot slot = MaterialSlot::Fixed;
    std::array<u32, kFaceCount> faceColor{0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu}; // 0xRRGGBBAA
    std::array<FaceTexture, kFaceCount> faceTexture{};

    friend bool operator==(const ModelNode&, const ModelNode&) = default;
};

// A named attachment point: gear models are drawn at `node`'s transform times this offset.
struct Socket
{
    std::string name;
    i32 node = 0;
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    friend bool operator==(const Socket&, const Socket&) = default;
};

// A named group of nodes: animation layer masks (upper_body), first-person arms, and so on.
struct NodeSet
{
    std::string name;
    std::vector<u16> nodes;
    friend bool operator==(const NodeSet&, const NodeSet&) = default;
};

struct Model
{
    std::vector<std::string> textures; // ids under textures/models (no extension)
    std::vector<ModelNode> nodes;
    std::vector<Socket> sockets;
    std::vector<NodeSet> sets;
    // Preview / default colours for the slots (index = MaterialSlot); Fixed is unused.
    std::array<u32, kMaterialSlotCount> slotColors{0xFFFFFFFFu, 0xE0B48CFFu, 0x5A78B4FFu, 0xC8A050FFu, 0xA0A4AAFFu};
    glm::vec3 boundsMin{0.0f}, boundsMax{0.0f}; // rest pose, model space; see computeBounds

    i32 findNode(std::string_view name) const;
    const Socket* findSocket(std::string_view name) const;
    const NodeSet* findSet(std::string_view name) const;
    friend bool operator==(const Model&, const Model&) = default;
};

// A local transform per node (position, rotation, scale), the input to evaluation.
struct NodeTransform
{
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};
};
using Pose = std::vector<NodeTransform>;

Pose restPose(const Model& m);
glm::mat4 toMatrix(const NodeTransform& t);
// The inverse of toMatrix for matrices without shear (a negative determinant flips scale.x).
NodeTransform decompose(const glm::mat4& m);
// Model-space matrix of every node for `pose` (rest pose when null). One pass: parents first.
void evaluate(const Model& m, const Pose* pose, std::vector<glm::mat4>& out);
// Multi-bone wearable evaluation: empty nodes (`Primitive::None`, except `"root"`) whose name
// matches a node in `body` snap directly to `bodyMats[bodyIdx]`, and their children evaluate
// relative to that bone. Returns true when `part` has at least one bound skeleton anchor (so it is
// drawn in `body`'s model space rather than at a single socket). When `bodyOnly` and `outOnly` are
// given, propagates the body's node visibility mask (first-person arms, head portraits) to `part`.
bool evaluateBound(const Model& part, const Model& body, std::span<const glm::mat4> bodyMats, std::vector<glm::mat4>& out,
    std::span<const u8> bodyOnly = {}, std::vector<u8>* outOnly = nullptr);
// The unit primitive (centred, extent 1) to model space for node `i`.
glm::mat4 primitiveMatrix(const ModelNode& n, const glm::mat4& nodeMatrix);
glm::mat4 socketMatrix(const Socket& s, const std::vector<glm::mat4>& nodeMatrices);
// Rest-pose bounds of every primitive's box (cylinders and spheres use their box).
void computeBounds(Model& m);

// Empty when valid, otherwise the first problem (parent order, names, ranges, indices).
std::string validate(const Model& m);

std::vector<u8> writeModel(const Model& m);
struct ModelReadResult
{
    std::optional<Model> model;
    std::string error;
};
ModelReadResult readModel(std::span<const u8> data);

std::string_view primitiveName(Primitive p);
std::optional<Primitive> primitiveFromName(std::string_view s);
std::string_view slotName(MaterialSlot s);
std::optional<MaterialSlot> slotFromName(std::string_view s);

// Readable JSON of a model (for review and diffs). `parseModelJson` reads it back.
std::string dumpModelJson(const Model& m);
// The inverse of dumpModelJson, for `Editor --import`: parents are named and must come first;
// missing fields take their defaults; "euler" (degrees, XYZ) may stand in for "rotation";
// colours are "#RRGGBB" or "#RRGGBBAA". Bounds are recomputed. Error text on failure.
struct ModelParseResult
{
    std::optional<Model> model;
    std::string error;
};
ModelParseResult parseModelJson(std::string_view text);

} // namespace bq::model
