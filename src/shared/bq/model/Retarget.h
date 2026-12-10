#pragma once
// Turning glTF skeletal animations into clips for our primitive models (docs/MODELS_AND_ANIMATION.md,
// "Importing from glTF").
//
// Each model node maps to at most one source bone. A mapped node takes its bone's change of
// world-space rotation from a reference pose, so a model with fewer nodes than the skeleton still
// moves right: a spine of three bones mapped onto one `torso` gives the torso the top bone's
// world rotation, which already holds the others' bends. Unmapped nodes keep their rest pose
// relative to their parent. One node (the hips) can also take the bone's movement, scaled to the
// model's size.
#include "bq/model/Animation.h"
#include "bq/model/Gltf.h"

#include <functional>

namespace bq::model
{

enum class RetargetReference : u8
{
    Bind = 0,  // the skin's bind pose (falls back to Rest for bones without one)
    Rest,      // the nodes' own transforms
    Animation, // the first frame of `referenceAnimation` (a "T-pose" or "pose" clip)
};

struct RetargetSettings
{
    std::vector<i32> map;          // per model node: a source bone, or -1
    std::vector<glm::vec3> offset; // per model node: an extra local turn, XYZ euler degrees (may be empty)
    RetargetReference reference = RetargetReference::Bind;
    i32 referenceAnimation = -1;
    // The way the source model faces, as a turn about +Y: 0 = +Z (glTF's usual), 1 = -Z, 2 = +X, 3 = -X.
    u8 sourceFacing = 0;
    // Turn each mapped limb so it points where its bone points, which fixes a source in T-pose
    // playing on a model whose arms hang down.
    bool alignBones = true;
    bool rootMotion = true; // the root node takes its bone's movement
    bool inPlace = true;    // ... but not across the ground (X and Z), only up and down
    i32 rootNode = -1;      // the node that moves; -1 = the first mapped node
    float rootScale = 0.0f; // source metres to model metres; 0 = from the two heights
    float fps = 30.0f;
    float rotationTolerance = 0.5f;  // degrees: keys a straight blend predicts this well are dropped
    float positionTolerance = 0.002f; // metres
};

// Nodes the source and model have in common, by name: exact names first, then common rig names
// (Mixamo, Blender's .L/.R, "UpperArm", "thigh", "spine2" ...) for the standard humanoid nodes.
std::vector<i32> autoMapBones(const GltfAsset& src, const Model& model);
// The node a bone name stands for in our naming ("upper_arm_l", "torso"), or empty.
std::string standardNodeFor(std::string_view boneName);

// Called now and then with how far along a retarget is (0..1); return false to stop it.
using RetargetProgress = std::function<bool(float)>;

// The clip for `anim` on `model`. Notes on what was skipped go to `notes` when given. When
// `progress` returns false the work stops and the clip is empty (no tracks).
Clip retargetAnimation(const GltfAsset& src, const GltfAnimation& anim, const Model& model, const RetargetSettings& s,
    std::vector<std::string>* notes = nullptr, const RetargetProgress& progress = {});

// A clip name from an animation name ("Armature|Walk" -> "walk"), with a prefix every animation
// in the file shares removed ("Robot_Idle" -> "idle").
std::string clipNameFor(const GltfAsset& src, size_t anim);
// Bind pose, or the file's own "T-pose" / "bind pose" animation when it has one.
void chooseReference(const GltfAsset& src, RetargetSettings& s);
// Whether a clip should loop: its first and last poses match, or its name says so (idle, walk ...).
bool looksLooping(const Clip& c);

// Settings as JSON, with nodes and bones by name so they survive edits to either file.
std::string retargetSettingsJson(const RetargetSettings& s, const GltfAsset& src, const Model& model);
bool parseRetargetSettings(std::string_view json, const GltfAsset& src, const Model& model, RetargetSettings& out);

} // namespace bq::model
