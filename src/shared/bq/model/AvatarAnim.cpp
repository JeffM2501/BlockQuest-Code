#include "bq/model/AvatarAnim.h"

#include "bq/core/Clock.h"
#include "bq/core/FrameWatch.h"
#include "bq/core/JobSystem.h"
#include "bq/core/Log.h"
#include "bq/net/GameMessages.h"
#include "bq/vfs/Vfs.h"

#include <algorithm>

namespace bq::model
{

std::string_view clipRoleName(ClipRole r)
{
    switch (r)
    {
        case ClipRole::Idle: return "idle";
        case ClipRole::Walk: return "walk";
        case ClipRole::Run: return "run";
        case ClipRole::Jump: return "jump";
        case ClipRole::Attack: return "attack";
        case ClipRole::Shoot: return "shoot";
        case ClipRole::Cast: return "cast";
        case ClipRole::Block: return "block";
        case ClipRole::Dodge: return "dodge";
        case ClipRole::Hit: return "hit";
        case ClipRole::Death: return "death";
        case ClipRole::Climb: return "climb";
        case ClipRole::Loot: return "loot_loop";
        case ClipRole::Count: break;
    }
    return "";
}

std::string_view gatherClipForSkill(std::string_view skill)
{
    if (skill == "mining") return "gather_mine";
    if (skill == "woodcutting") return "gather_chop";
    if (skill == "foraging") return "gather_forage";
    return "interact";
}

std::string_view craftClipForSkill(std::string_view skill)
{
    if (skill == "smithing") return "craft_smith";
    if (skill == "carpentry") return "craft_carpentry";
    if (skill == "tailoring") return "craft_tailor";
    if (skill == "enchanting") return "craft_enchant";
    if (skill == "cooking") return "craft_cook";
    if (skill == "alchemy") return "craft_alchemy";
    return "interact";
}

const Clip* ClipSet::find(std::string_view name) const
{
    auto it = named.find(std::string(name));
    return it == named.end() ? nullptr : it->second;
}

void ClipSet::resolveRoles()
{
    for (size_t i = 0; i < kClipRoleCount; ++i) roles[i] = find(clipRoleName(static_cast<ClipRole>(i)));
}

// ---- library ------------------------------------------------------------------------------------

namespace
{

template <class T>
std::unique_ptr<T> takeAhead(std::mutex& mutex, std::unordered_map<std::string, std::unique_ptr<T>>& from, const std::string& path)
{
    std::lock_guard lock(mutex);
    const auto it = from.find(path);
    if (it == from.end()) return nullptr;
    auto out = std::move(it->second);
    from.erase(it);
    return out;
}

} // namespace

void ModelLibrary::preload(JobSystem& jobs)
{
    if (m_ahead) return;
    m_ahead = std::make_shared<Ahead>();
    jobs.submit([ahead = m_ahead, &vfs = m_vfs]
    {
        const auto t0 = Clock::now();
        size_t n = 0;
        for (const char* root : {"assets:/models", "assets:/animations"})
            for (const auto& path : vfs.list(root))
            {
                if (ahead->stop) return;
                const bool isModel = path.ends_with(".bqmodel");
                if (!isModel && !path.ends_with(".bqanim")) continue;
                const auto bytes = vfs.read(path);
                if (!bytes) continue; // whoever asks for it logs what's wrong
                if (isModel)
                {
                    auto r = readModel(*bytes);
                    if (!r.model) continue;
                    std::lock_guard lock(ahead->mutex);
                    ahead->models[path] = std::make_unique<Model>(std::move(*r.model));
                }
                else
                {
                    auto r = readClip(*bytes);
                    if (!r.clip) continue;
                    std::lock_guard lock(ahead->mutex);
                    ahead->clips[path] = std::make_unique<Clip>(std::move(*r.clip));
                }
                ++n;
            }
        BQ_LOG_INFO("model", "{} models and animations read ahead in {:.0f} ms", n, secondsSince(t0) * 1000.0);
    });
}

const Model* ModelLibrary::model(const std::string& id)
{
    if (auto it = m_models.find(id); it != m_models.end()) return it->second.get();
    BQ_FRAME_SECTION("loading models");
    const std::string path = "assets:/models/" + id + ".bqmodel";
    std::unique_ptr<Model> m = m_ahead ? takeAhead(m_ahead->mutex, m_ahead->models, path) : nullptr;
    if (m) return (m_models[id] = std::move(m)).get();
    if (auto bytes = m_vfs.read(path))
    {
        auto r = readModel(*bytes);
        if (r.model) m = std::make_unique<Model>(std::move(*r.model));
        else BQ_LOG_WARN("model", "{}: {}", path, r.error);
    }
    else
        BQ_LOG_WARN("model", "{} not found", path);
    return (m_models[id] = std::move(m)).get();
}

const ClipSet* ModelLibrary::clips(const std::string& modelId, const std::vector<std::string>& folders)
{
    std::vector<std::string> search = folders;
    if (search.empty()) search = {modelId, "humanoid"};
    std::string key;
    for (const auto& f : search) key += f + "|";
    if (auto it = m_sets.find(key); it != m_sets.end()) return it->second.get();

    BQ_FRAME_SECTION("loading animations");
    auto set = std::make_unique<ClipSet>();
    for (const auto& folder : search)
    {
        for (const auto& path : m_vfs.list("assets:/animations/" + folder, false))
        {
            if (!path.ends_with(".bqanim")) continue;
            auto it = m_clips.find(path);
            if (it == m_clips.end())
            {
                std::unique_ptr<Clip> c = m_ahead ? takeAhead(m_ahead->mutex, m_ahead->clips, path) : nullptr;
                if (c)
                {
                }
                else if (auto bytes = m_vfs.read(path))
                {
                    auto r = readClip(*bytes);
                    if (r.clip) c = std::make_unique<Clip>(std::move(*r.clip));
                    else BQ_LOG_WARN("model", "{}: {}", path, r.error);
                }
                it = m_clips.emplace(path, std::move(c)).first;
            }
            if (!it->second) continue;
            // The file's name is the clip's name in the set (the clip's own name may differ).
            const size_t slash = path.find_last_of('/');
            std::string name = path.substr(slash + 1, path.size() - slash - 1 - std::string_view(".bqanim").size());
            set->named.emplace(std::move(name), it->second.get()); // the first folder wins
        }
    }
    set->resolveRoles();
    return (m_sets[key] = std::move(set)).get();
}

void ModelLibrary::clear()
{
    if (m_ahead) m_ahead->stop = true;
    m_ahead.reset(); // read from the changed files
    m_sets.clear();
    m_clips.clear();
    m_models.clear();
    ++m_generation;
}

// ---- clip choice --------------------------------------------------------------------------------

BaseChoice chooseBase(const AvatarInput& in, const Locomotion& loco)
{
    if (in.state & net::kStateDead) return {ClipRole::Death, 1.0f};
    if (in.state & net::kStateDodging) return {ClipRole::Dodge, 1.0f};
    if (in.climbing) return {ClipRole::Climb, std::clamp(in.climbSpeed / 2.0f, 0.0f, 1.5f)};
    if (in.state & net::kStateBlocking) return {ClipRole::Block, 1.0f};
    if (in.state & net::kStateStunned) return {ClipRole::Idle, 0.3f};
    if (in.airborne) return {ClipRole::Jump, 1.0f};
    if (in.speed > loco.runAbove) return {ClipRole::Run, std::clamp(in.speed / loco.runSpeed, 0.7f, 1.6f)};
    if (in.speed > loco.walkAbove) return {ClipRole::Walk, std::clamp(in.speed / loco.walkSpeed, 0.6f, 1.7f)};
    if (in.looting) return {ClipRole::Loot, 1.0f};
    return {ClipRole::Idle, 1.0f};
}

float fitSpeed(const Clip& clip, float seconds, std::string_view event)
{
    if (seconds <= 0.0f) return 1.0f;
    float at = clip.length;
    for (const auto& e : clip.events)
        if (e.name == event && e.time > 0.0f)
        {
            at = e.time;
            break;
        }
    return std::clamp(at / seconds, 0.25f, 4.0f);
}

float sampleInterval(float distance)
{
    if (distance < 24.0f) return 0.0f;
    if (distance < 56.0f) return 1.0f / 20.0f;
    if (distance < 110.0f) return 1.0f / 10.0f;
    return 1.0f / 5.0f;
}

// ---- animator -----------------------------------------------------------------------------------

void AvatarAnimator::setModel(const Model* model, const ClipSet* clips, const Locomotion& loco)
{
    m_model = model;
    m_clips = clips;
    m_loco = loco;
    m_anim = Animator{};
    m_anim.setModel(model);
    m_base = ClipRole::Count;
    m_baseClip = nullptr;
    m_pending = 1e9f;
    m_actionLeft = 0.0f;
    m_loopAction = nullptr;
    m_climbCornerLeft = 0.0f;
    m_crouchLeft = 0.0f;
    m_climbCornerRight = false;
    m_climbCornerOut = false;
    m_lastState = 0;
    m_dirty = true;
}

const Clip* AvatarAnimator::clipFor(ClipRole r) const
{
    if (!m_clips) return nullptr;
    if (const Clip* c = m_clips->get(r)) return c;
    // Stand-ins for clips a model doesn't have.
    switch (r)
    {
        case ClipRole::Run: return clipFor(ClipRole::Walk);
        case ClipRole::Climb: return clipFor(ClipRole::Jump);
        case ClipRole::Walk:
        case ClipRole::Jump:
        case ClipRole::Block:
        case ClipRole::Dodge: return m_clips->get(ClipRole::Idle);
        case ClipRole::Loot:
        {
            const Clip* c = m_clips->find("crouch_idle_loop");
            return c ? c : m_clips->get(ClipRole::Idle);
        }
        case ClipRole::Shoot:
        case ClipRole::Cast: return m_clips->get(ClipRole::Attack);
        default: return nullptr;
    }
}

const Clip* AvatarAnimator::climbClipFor(const AvatarInput& in, float baseSpeed, float& outSpeed) const
{
    outSpeed = baseSpeed;
    if (!m_clips) return nullptr;
    if (m_climbCornerLeft > 0.0f)
    {
        const char* name = m_climbCornerOut ? (m_climbCornerRight ? "climb_corner_out_r" : "climb_corner_out_l") :
                                              (m_climbCornerRight ? "climb_corner_in_r" : "climb_corner_in_l");
        if (const Clip* c = m_clips->find(name))
        {
            outSpeed = 1.0f;
            return c;
        }
        if (const Clip* c = m_clips->find(m_climbCornerRight ? "climb_right_loop" : "climb_left_loop"))
        {
            outSpeed = 1.1f;
            return c;
        }
        return clipFor(ClipRole::Climb);
    }
    if (std::abs(in.climbSide) > std::abs(in.climbUp) && std::abs(in.climbSide) > 0.15f)
    {
        if (const Clip* c = m_clips->find(in.climbSide > 0.0f ? "climb_right_loop" : "climb_left_loop"))
        {
            outSpeed = std::clamp(std::abs(in.climbSide) / 1.5f, 0.5f, 1.5f);
            return c;
        }
    }
    else if (in.climbUp > 0.15f)
    {
        if (const Clip* c = m_clips->find("climb_up_loop"))
        {
            outSpeed = std::clamp(in.climbUp / 2.0f, 0.5f, 1.5f);
            return c;
        }
    }
    else if (in.climbUp < -0.15f)
    {
        if (const Clip* c = m_clips->find("climb_down_loop"))
        {
            outSpeed = std::clamp(-in.climbUp / 2.5f, 0.5f, 1.5f);
            return c;
        }
    }
    else if (in.climbSpeed <= 0.15f)
    {
        if (const Clip* c = m_clips->find("climb_idle_loop"))
        {
            outSpeed = 1.0f;
            return c;
        }
    }
    return clipFor(ClipRole::Climb);
}

void AvatarAnimator::climbCorner(bool right, bool outside)
{
    if (!m_model || m_base == ClipRole::Death) return;
    m_climbCornerRight = right;
    m_climbCornerOut = outside;
    const char* name = outside ? (right ? "climb_corner_out_r" : "climb_corner_out_l") :
                                 (right ? "climb_corner_in_r" : "climb_corner_in_l");
    const Clip* c = m_clips ? m_clips->find(name) : nullptr;
    m_climbCornerLeft = c ? c->length : 0.32f;
    m_baseClip = nullptr; // restart the transition clip cleanly on the next update
}

const Clip* AvatarAnimator::crouchClipFor(ClipRole role, float dt, float& outSpeed)
{
    constexpr float kSpeed = 1.6f; // the clips take 0.83 s each: too slow for a quick look
    m_crouchLeft = std::max(0.0f, m_crouchLeft - dt);
    const bool down = role == ClipRole::Loot;
    const Clip* move = m_clips ? m_clips->find(down ? "crouch_enter" : "crouch_exit") : nullptr;
    const bool turned = down ? m_base != ClipRole::Loot : m_base == ClipRole::Loot;
    if (turned) m_crouchLeft = move && m_base != ClipRole::Count ? move->length / kSpeed : 0.0f;
    if (!move || m_crouchLeft <= 0.0f) return clipFor(role);
    outSpeed = kSpeed;
    return move;
}

const NodeSet* AvatarAnimator::layerMask() const
{
    // Standing still the layer takes the whole body (the swing's lunge shows); moving, only the
    // upper body, so the legs keep walking.
    if (!m_model || m_base == ClipRole::Idle || m_base == ClipRole::Count) return nullptr;
    return m_model->findSet("upper_body");
}

void AvatarAnimator::action(ClipRole role, float seconds, const Clip* clip)
{
    if (!m_model || m_base == ClipRole::Death) return;
    if (!clip) clip = clipFor(role);
    if (!clip) return;
    const float speed = seconds > 0.0f ? fitSpeed(*clip, seconds, role == ClipRole::Cast ? "cast_release" : "hit") : 1.0f;
    m_loopAction = nullptr;
    m_anim.playLayer(clip, layerMask(), 0.08f, speed);
    m_actionLeft = clip->length / speed;
}

void AvatarAnimator::setLoopAction(const Clip* clip, float fade)
{
    if (!m_model || m_base == ClipRole::Death || m_base == ClipRole::Dodge)
    {
        m_loopAction = nullptr;
        return;
    }
    if (clip == m_loopAction) return;
    if (clip)
    {
        m_anim.playLayer(clip, layerMask(), fade, 1.0f);
        m_loopAction = clip;
        m_actionLeft = 0.0f;
    }
    else
    {
        if (m_anim.layerClip() == m_loopAction) m_anim.stopLayer(fade);
        m_loopAction = nullptr;
    }
}

void AvatarAnimator::hit()
{
    if (!m_model || m_base == ClipRole::Death || m_actionLeft > 0.0f || m_loopAction) return;
    if (const Clip* c = clipFor(ClipRole::Hit)) m_anim.playLayer(c, layerMask(), 0.05f, 1.0f);
}

bool AvatarAnimator::update(float dt, const AvatarInput& in, float distance, std::vector<Animator::Fired>* events)
{
    if (!m_model) return false;
    // A swing winding up (the windup bit's rising edge): the attack, fitted to the wind-up.
    if ((in.state & net::kStateWindup) && !(m_lastState & net::kStateWindup)) action(ClipRole::Attack, in.windup);
    m_lastState = in.state;
    m_actionLeft = std::max(0.0f, m_actionLeft - dt);
    m_climbCornerLeft = std::max(0.0f, m_climbCornerLeft - dt);

    AvatarInput now = in;
    // Hitting, shooting or casting beside an open corpse is done standing up.
    if (m_actionLeft > 0.0f || (in.state & net::kStateCasting)) now.looting = false;
    const BaseChoice b = chooseBase(now, m_loco);
    if (b.role != ClipRole::Climb) m_climbCornerLeft = 0.0f;
    float speed = b.speed;
    const Clip* c = b.role == ClipRole::Climb                ? climbClipFor(in, b.speed, speed) :
        b.role == ClipRole::Loot || b.role == ClipRole::Idle ? crouchClipFor(b.role, dt, speed) :
                                                               clipFor(b.role);
    if (b.role != ClipRole::Loot && b.role != ClipRole::Idle) m_crouchLeft = 0.0f;
    if (b.role != m_base || c != m_baseClip)
    {
        const bool once = c && !c->loop;
        const float fade = b.role == ClipRole::Death                 ? 0.1f :
            (b.role == ClipRole::Climb && m_base == ClipRole::Climb) ? 0.12f :
                                                                       0.2f;
        m_anim.play(c, fade, speed, once);
        if (b.role == ClipRole::Death || b.role == ClipRole::Dodge)
        {
            m_anim.stopLayer(0.1f);
            m_actionLeft = 0.0f;
            m_loopAction = nullptr;
        }
        m_base = b.role;
        m_baseClip = c;
    }
    else
        m_anim.setSpeed(speed);

    const bool first = m_pending >= 1e8f;
    m_pending = first ? 0.0f : m_pending + dt;
    if (!first && m_pending < sampleInterval(distance)) return false;
    // Seen for the first time already dead: lying down, not falling again.
    // (The first update fires nothing: an avatar seen mid-clip or already dead isn't a new sound.)
    m_anim.update(first && m_base == ClipRole::Death ? 30.0f : m_pending, first ? nullptr : events);
    m_pending = 0.0f;
    m_dirty = true;
    ++m_updates;
    return true;
}

const std::vector<glm::mat4>& AvatarAnimator::matrices()
{
    if (m_dirty && m_model)
    {
        evaluate(*m_model, &m_anim.pose(), m_mats);
        m_dirty = false;
    }
    return m_mats;
}

} // namespace bq::model
