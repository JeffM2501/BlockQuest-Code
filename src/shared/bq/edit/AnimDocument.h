#pragma once
// The Animation Editor's document (Stage 7): one clip with key, event and settings editing and
// undo. Tracks stay sorted and free of duplicate times, so a save is always a valid .bqanim.
#include "bq/edit/EditDocument.h"
#include "bq/model/Animation.h"

namespace bq::edit
{

inline constexpr float kKeyTimeEpsilon = 1e-4f; // keys closer than this share a time

struct KeyRef
{
    size_t track = 0;
    size_t key = 0;
    friend bool operator==(const KeyRef&, const KeyRef&) = default;
};

// Copied keys, with times relative to the earliest one.
struct KeyClipboard
{
    struct Entry
    {
        std::string node;
        model::Channel channel = model::Channel::Rotation;
        model::Key key;
    };
    std::vector<Entry> keys;
    bool empty() const { return keys.empty(); }
};

class AnimDocument : public EditDocument<model::Clip>
{
public:
    void newClip(std::string name, float length = 1.0f, bool loop = false);
    std::string open(std::span<const u8> bytes); // error, empty on success
    std::vector<u8> save() const { return model::writeClip(state()); }

    // Track index for (node, channel), or -1.
    i32 findTrack(std::string_view node, model::Channel c) const;

    // Sets the key at `time` (replacing one within kKeyTimeEpsilon), creating the track if needed.
    bool setKey(std::string_view node, model::Channel c, float time, const glm::vec4& value, model::Ease ease = model::Ease::Linear, u64 mergeKey = 0);
    // Keys position, rotation and scale of `nodes` from `pose` (relative to `model`'s rest pose).
    bool keyPose(const model::Model& model, const model::Pose& pose, std::span<const i32> nodes, float time, model::Ease ease = model::Ease::Linear);
    bool deleteKeys(std::span<const KeyRef> keys);
    // Moves keys by `dt` (clamped to the clip). A moved key landing on another key replaces it.
    bool moveKeys(std::span<const KeyRef> keys, float dt, u64 mergeKey = 0);
    bool setEase(std::span<const KeyRef> keys, model::Ease ease);
    KeyClipboard copyKeys(std::span<const KeyRef> keys) const;
    bool pasteKeys(const KeyClipboard& c, float atTime);
    bool removeTrack(size_t index);

    // A shorter clip drops keys and events past the end; `scaleKeys` stretches them instead.
    bool setLength(float length, bool scaleKeys = false);
    bool setLoop(bool loop);
    bool rename(std::string_view name);
    // The whole clip at once (an import), as one undo step; `mergeKey` folds repeated replaces
    // into it. Refuses a clip that wouldn't save.
    bool replace(model::Clip c, u64 mergeKey = 0);

    bool addEvent(const model::ClipEvent& e);
    bool removeEvent(size_t index);
    bool setEvent(size_t index, const model::ClipEvent& e, u64 mergeKey = 0);

private:
    static void sortTrack(model::Track& t);
    static void sortEvents(model::Clip& c);
    bool validRefs(std::span<const KeyRef> keys) const;
};

} // namespace bq::edit
