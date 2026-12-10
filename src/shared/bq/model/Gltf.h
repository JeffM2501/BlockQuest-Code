#pragma once
// Reading skeletons and animations from glTF 2.0 files (.glb, or .gltf with its buffers) for the
// Editor's animation import (docs/MODELS_AND_ANIMATION.md, "Importing from glTF"). Only what
// retargeting needs: the node tree with its rest transforms, the skin's bind pose and the
// animation channels. Meshes and materials are ignored.
#include "bq/model/Model.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace bq::model
{

struct GltfBone
{
    std::string name;            // the node's name (or "node<N>" when it has none)
    i32 parent = -1;             // an earlier bone (bones are parent-first), or -1
    NodeTransform rest;          // local, as the file's node stores it
    bool joint = false;          // one of a skin's joints
    bool mesh = false;           // carries a mesh (a part, not a bone)
    bool animated = false;       // some animation moves it
    bool bone = true;            // part of the skeleton: see GltfAsset::isBone
    bool hasBind = false;        // the skin gives its bind pose (inverse bind matrix)
    glm::mat4 bindGlobal{1.0f};  // world matrix at bind (valid when hasBind)
};

enum class GltfPath : u8 { Translation, Rotation, Scale };
enum class GltfInterp : u8 { Linear, Step, CubicSpline };

struct GltfChannel
{
    i32 bone = 0;
    GltfPath path = GltfPath::Rotation;
    GltfInterp interp = GltfInterp::Linear;
    std::vector<float> times;
    // One value per key (vec3 in xyz, quaternion as x, y, z, w); cubic splines store three per
    // key: in-tangent, value, out-tangent.
    std::vector<glm::vec4> values;
};

struct GltfAnimation
{
    std::string name;
    float start = 0.0f, length = 0.0f; // first key time and the span to the last key, seconds
    std::vector<GltfChannel> channels;
};

struct GltfAsset
{
    std::vector<GltfBone> bones;
    std::vector<GltfAnimation> animations;

    i32 findBone(std::string_view name) const;
    // Local transforms of every bone at `time` (seconds from the animation's start); bones the
    // animation doesn't move keep their rest transform.
    void sample(const GltfAnimation& a, float time, std::vector<NodeTransform>& local) const;
    // World matrices from local transforms (parents first).
    void globals(const std::vector<NodeTransform>& local, std::vector<glm::mat4>& out) const;
    std::vector<NodeTransform> restLocals() const;
    // The skeleton: joints, animated nodes and the nodes above them, but not mesh holders. Every
    // node without a mesh when the file has no joints or animation.
    bool isBone(size_t b) const { return bones[b].bone; }
};

struct GltfReadResult
{
    std::optional<GltfAsset> asset;
    std::string error;
};
// `bytes` is a .glb, or a .gltf whose buffers are data: URIs or files in `dir`.
GltfReadResult readGltf(std::span<const u8> bytes, const std::filesystem::path& dir = {});
GltfReadResult readGltfFile(const std::filesystem::path& file);

} // namespace bq::model
