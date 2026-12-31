#pragma once
// Stage 7: the clips an avatar or creature plays, picked from what clients already know: movement
// speed, leaving the ground, the replicated state bits, hits, and the attack / ability messages.
// No protocol change. The server's timing stays authoritative: an attack clip is only sped up or
// slowed so its `hit` event lines up with the real wind-up (docs/MODELS_AND_ANIMATION.md).
#include "bq/model/Animation.h"

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace bq
{
class JobSystem;
}

namespace bq::vfs
{
class Vfs;
}

namespace bq::model
{

// Clip roles by their standard file names (animations/<folder>/<name>.bqanim). Loot is the crouch over a
// corpse: `crouch_idle_loop`, with `crouch_enter` before and `crouch_exit` after it.
enum class ClipRole : u8 { Idle, Walk, Run, Jump, Attack, Shoot, Cast, Block, Dodge, Hit, Death, Climb, Loot, Count };
inline constexpr size_t kClipRoleCount = static_cast<size_t>(ClipRole::Count);
std::string_view clipRoleName(ClipRole r);
// Standard clip names for gathering and crafting skills (assets/data/skills/skills.json).
std::string_view gatherClipForSkill(std::string_view skill);
std::string_view craftClipForSkill(std::string_view skill);

// The clips one model plays: by name (the first folder that has a name wins) and by role.
struct ClipSet
{
    std::array<const Clip*, kClipRoleCount> roles{};
    std::unordered_map<std::string, const Clip*> named;
    const Clip* get(ClipRole r) const { return roles[static_cast<size_t>(r)]; }
    const Clip* find(std::string_view name) const;
    // Fills `roles` from `named`.
    void resolveRoles();
};

// Loads models and clips from the VFS once and keeps them. clear() forgets everything (hot
// reload): every pointer it handed out dies, so callers drop theirs when generation() changes.
class ModelLibrary
{
public:
    explicit ModelLibrary(const vfs::Vfs& vfs) : m_vfs(vfs) {}
    // assets:/models/<id>.bqmodel; null when missing or bad (logged once).
    const Model* model(const std::string& id);
    // The clips for a model: `folders` under assets:/animations in order, or (when empty) the
    // model's own folder, then humanoid.
    const ClipSet* clips(const std::string& modelId, const std::vector<std::string>& folders = {});
    // Reads every model and clip on a worker (Stage 17): from a cold disk they take seconds, which
    // the first frame with other players in it would spend waiting. What isn't there yet when it is
    // asked for is read then, as before.
    void preload(JobSystem& jobs);
    void clear();
    u32 generation() const { return m_generation; }

private:
    const vfs::Vfs& m_vfs;
    std::unordered_map<std::string, std::unique_ptr<Model>> m_models; // null = failed
    std::unordered_map<std::string, std::unique_ptr<Clip>> m_clips;   // by path; null = failed
    std::unordered_map<std::string, std::unique_ptr<ClipSet>> m_sets;
    u32 m_generation = 1;

    struct Ahead // shared with the job
    {
        std::mutex mutex;
        std::unordered_map<std::string, std::unique_ptr<Model>> models; // by path
        std::unordered_map<std::string, std::unique_ptr<Clip>> clips;
        std::atomic<bool> stop{false};
    };
    std::shared_ptr<Ahead> m_ahead;
};

// What drives an avatar this frame.
struct AvatarInput
{
    float speed = 0.0f;       // horizontal, m/s
    bool airborne = false;
    u8 state = 0;             // net::EntityState bits
    float windup = 0.6f;      // seconds a swing winds up for (creatures: CreatureDef::windup)
    bool climbing = false;    // on a wall (docs/CLIMBING.md)
    float climbSpeed = 0.0f;  // m/s moved on the wall (0 = hanging still: the clip holds its pose)
    float climbSide = 0.0f;   // m/s along the wall's right (+ = right, - = left)
    float climbUp = 0.0f;     // m/s vertically (+ = up, - = down)
    bool looting = false;     // checking a corpse: crouched while standing still
};

// Movement speeds: above `walkAbove` walks, above `runAbove` runs. The clips play at speed 1 at
// `walkSpeed` / `runSpeed` and are scaled with the real speed (within limits).
struct Locomotion
{
    float walkAbove = 0.3f, runAbove = 4.0f;
    float walkSpeed = 2.2f, runSpeed = 5.0f;
};

struct BaseChoice
{
    ClipRole role = ClipRole::Idle;
    float speed = 1.0f;
};
// The full-body clip for this frame. Dead > dodging > climbing > blocking > stunned > airborne > moving > looting.
BaseChoice chooseBase(const AvatarInput& in, const Locomotion& loco = {});

// The playback speed that makes the clip's first `event` (or, without one, its end) land after
// `seconds`. Clamped to 0.25 .. 4.
float fitSpeed(const Clip& clip, float seconds, std::string_view event = "hit");

// Seconds between pose updates at a distance (0 = every frame): far avatars animate at a lower rate.
float sampleInterval(float distance);

// One avatar's animation: a base clip from chooseBase, and a layer for hits and actions (the
// upper body while moving, the whole body when standing).
class AvatarAnimator
{
public:
    void setModel(const Model* model, const ClipSet* clips, const Locomotion& loco = {});
    const Model* model() const { return m_model; }

    // Attack, shoot or cast: `seconds` > 0 fits the clip to that time (wind-up, cast time);
    // `clip` overrides the role's clip (an ability's own `anim`).
    void action(ClipRole role, float seconds = 0.0f, const Clip* clip = nullptr);
    // Looping action on the layer (e.g. gathering): keeps playing while set, fades out when null.
    void setLoopAction(const Clip* clip, float fade = 0.12f);
    // Took a hit: the hit clip on the layer, unless an action is playing there.
    void hit();
    // Climber sidestepped around a 90-degree corner: plays the corner transition clip briefly.
    void climbCorner(bool right, bool outside);

    // Advances by `dt`. The clip choice runs every call; the pose is only re-sampled every
    // sampleInterval(distance). True when the pose changed. `events` (optional) collects the clip
    // events passed (footsteps, sfx: tags), appended; none on the very first update.
    bool update(float dt, const AvatarInput& in, float distance = 0.0f, std::vector<Animator::Fired>* events = nullptr);

    // Node matrices of the current pose (model space), evaluated when the pose changed.
    const std::vector<glm::mat4>& matrices();
    const Pose& pose() const { return m_anim.pose(); }
    ClipRole baseRole() const { return m_base; }
    const Animator& animator() const { return m_anim; }
    u32 poseUpdates() const { return m_updates; }

private:
    const Clip* clipFor(ClipRole r) const;
    const Clip* climbClipFor(const AvatarInput& in, float baseSpeed, float& outSpeed) const;
    // Going down, down there and getting up again; `role` is what chooseBase wants.
    const Clip* crouchClipFor(ClipRole role, float dt, float& outSpeed);
    const NodeSet* layerMask() const;

    Animator m_anim;
    const Model* m_model = nullptr;
    const ClipSet* m_clips = nullptr;
    Locomotion m_loco;
    ClipRole m_base = ClipRole::Count;
    const Clip* m_baseClip = nullptr;
    float m_pending = 1e9f; // time not yet applied to the pose (the first update samples at once)
    float m_actionLeft = 0.0f;
    const Clip* m_loopAction = nullptr;
    float m_climbCornerLeft = 0.0f;
    float m_crouchLeft = 0.0f; // seconds left of crouch_enter (base Loot) or crouch_exit (base Idle)
    bool m_climbCornerRight = false;
    bool m_climbCornerOut = false;
    u8 m_lastState = 0;
    bool m_dirty = true;
    u32 m_updates = 0;
    std::vector<glm::mat4> m_mats;
};

} // namespace bq::model
