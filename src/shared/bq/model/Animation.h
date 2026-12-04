#pragma once
// Keyframe animation clips for primitive models (Stage 7, docs/MODELS_AND_ANIMATION.md).
// Rigid nodes only, no skinning. Binary "BQAN" files in assets/animations/<model>/<clip>.bqanim.
//
// Channel values are relative to the node's rest transform, so a clip retargets onto any model
// with the same node names and an empty clip is the rest pose:
//   position = rest.position + key      rotation = rest.rotation * key      scale = rest.scale * key
#include "bq/model/Model.h"

namespace bq::model
{

inline constexpr u16 kClipFormatVersion = 1;

enum class Channel : u8 { Position = 0, Rotation, Scale };
inline constexpr u8 kChannelCount = 3;

// How a key moves to the next one.
enum class Ease : u8 { Step = 0, Linear, EaseInOut, Cubic };
inline constexpr u8 kEaseCount = 4;

struct Key
{
    float time = 0.0f;
    glm::vec4 value{0.0f}; // position / scale in xyz; rotation as a quaternion (x, y, z, w)
    Ease ease = Ease::Linear;
    friend bool operator==(const Key&, const Key&) = default;
};

struct Track
{
    std::string node;
    Channel channel = Channel::Rotation;
    std::vector<Key> keys; // strictly increasing time
    friend bool operator==(const Track&, const Track&) = default;
};

// A moment in a clip the game reacts to: "hit", "footstep", "cast_release", "vfx", "sfx".
struct ClipEvent
{
    float time = 0.0f;
    std::string name;
    std::string tag;
    friend bool operator==(const ClipEvent&, const ClipEvent&) = default;
};

struct Clip
{
    std::string name;
    float length = 1.0f; // seconds, > 0
    bool loop = false;
    std::vector<Track> tracks;
    std::vector<ClipEvent> events; // sorted by time
    friend bool operator==(const Clip&, const Clip&) = default;
};

// Identity value for a channel (no change from rest).
glm::vec4 identityValue(Channel c);
// The value a channel needs so that `local` results from `rest` (inverse of applying a key).
glm::vec4 relativeValue(Channel c, const NodeTransform& rest, const NodeTransform& local);
// Local transform of a node after applying one channel value on top of `t`.
void applyChannel(Channel c, const glm::vec4& value, NodeTransform& t);

// A track's value at `time` (clamped to its keys).
glm::vec4 sampleTrack(const Track& t, float time);

// Tracks resolved against one model: node index per track, -1 when the model lacks the node.
struct ClipBinding
{
    std::vector<i32> trackNode;
    std::vector<std::string> missing; // node names the model doesn't have
};
ClipBinding bindClip(const Clip& clip, const Model& model);

// Wraps (looping) or clamps `time` into the clip.
float clipTime(const Clip& clip, float time);
// Writes the clip's pose at `time` over the rest pose of `model` into `out`.
void samplePose(const Clip& clip, const ClipBinding& binding, const Model& model, float time, Pose& out);

// Blends b over a: lerp positions and scales, slerp rotations. `mask` (per node, may be empty =
// all nodes) limits which nodes take b.
void blendPoses(Pose& a, const Pose& b, float weight, std::span<const u8> mask = {});

// Events the playhead crossed going from `from` to `to` (clip time), having passed the clip's end
// `wraps` times on the way (looping clips). With no wrap that is (from, to]; with wraps it is
// (from, end], then every event once per extra loop, then [start, to]. A `from` below 0 includes
// events at time 0 (a clip that just started).
void collectEvents(const Clip& clip, float from, float to, u32 wraps, std::vector<const ClipEvent*>& out);

std::string validate(const Clip& c);
std::vector<u8> writeClip(const Clip& c);
struct ClipReadResult
{
    std::optional<Clip> clip;
    std::string error;
};
ClipReadResult readClip(std::span<const u8> data);

std::string_view channelName(Channel c);
std::string_view easeName(Ease e);
std::string dumpClipJson(const Clip& c);
std::optional<Channel> channelFromName(std::string_view s);
std::optional<Ease> easeFromName(std::string_view s);
// The inverse of dumpClipJson, for `Editor --import`: keys are {"t", "v" | "e", "ease"}; "e" gives a
// rotation as XYZ euler degrees; ease defaults to linear. Error text on failure.
struct ClipParseResult
{
    std::optional<Clip> clip;
    std::string error;
};
ClipParseResult parseClipJson(std::string_view text);

// Any .bqmodel / .bqanim as readable JSON (Editor --dump); an error message otherwise.
std::string dumpAssetJson(std::span<const u8> data, bool* ok = nullptr);

// Plays clips on one model: a base clip and one masked layer, each cross-fading from the
// previous clip. Events are reported once per pass.
class Animator
{
public:
    struct Fired
    {
        const ClipEvent* event = nullptr;
        const Clip* clip = nullptr;
        bool layer = false;
    };

    void setModel(const Model* model);
    const Model* model() const { return m_model; }

    // Starts `clip` on the base, fading from what was playing over `fade` seconds. Playing the
    // clip that is already on restarts it only when `restart`.
    void play(const Clip* clip, float fade = 0.2f, float speed = 1.0f, bool restart = false);
    // Starts `clip` on the layer, only on the nodes in `mask` (a NodeSet). A clip that doesn't
    // loop fades the layer out by itself when it ends.
    void playLayer(const Clip* clip, const NodeSet* mask, float fade = 0.1f, float speed = 1.0f);
    void stopLayer(float fade = 0.15f);
    void setSpeed(float speed) { m_base.speed = speed; }

    void update(float dt, std::vector<Fired>* events = nullptr);
    const Pose& pose() const { return m_pose; }

    const Clip* baseClip() const { return m_base.clip; }
    float baseTime() const { return m_base.time; }
    const Clip* layerClip() const { return m_layerActive ? m_layer.clip : nullptr; }
    float layerWeight() const { return m_layerWeight; }

private:
    struct Slot
    {
        const Clip* clip = nullptr;
        ClipBinding binding;
        float time = 0.0f;
        float speed = 1.0f;
        bool fresh = true; // events at time 0 still to fire
    };
    void bind(Slot& s, const Clip* clip);
    void advance(Slot& s, float dt, bool layer, std::vector<Fired>* events);

    const Model* m_model = nullptr;
    Slot m_base, m_prev; // m_prev fades out while m_base fades in
    float m_fade = 0.0f, m_fadeLen = 0.0f;
    Slot m_layer;
    std::vector<u8> m_mask;
    bool m_layerActive = false;
    float m_layerWeight = 0.0f, m_layerTarget = 0.0f, m_layerRate = 0.0f;
    Pose m_pose, m_scratch;
};

} // namespace bq::model
