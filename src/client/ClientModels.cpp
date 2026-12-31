// Stage 7: avatars, creatures and gear drawn as animated primitive models
// (docs/MODELS_AND_ANIMATION.md, "In the game").
#include "ClientApp.h"
#include "bq/core/FrameWatch.h"
#include "bq/core/Log.h"
#include "bq/model/ModelIcon.h"
#include "bq/render/AtlasPacker.h"
#include "bq/sim/GameServer.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace bq::client
{

namespace
{

constexpr float kTwoPi = 6.2831853f;

u32 scaleColor(u32 rgba, float k)
{
    auto ch = [&](int shift)
    { return static_cast<u32>(std::clamp(static_cast<float>((rgba >> shift) & 0xFFu) * k, 0.0f, 255.0f)) << shift; };
    return ch(24) | ch(16) | ch(8) | (rgba & 0xFFu);
}

glm::mat4 entityWorld(const glm::vec3& pos, float yaw, float scale = 1.0f)
{
    glm::mat4 m = glm::translate(glm::mat4(1.0f), pos) * glm::rotate(glm::mat4(1.0f), -yaw, glm::vec3(0.0f, 1.0f, 0.0f));
    if (scale != 1.0f) m = glm::scale(m, glm::vec3(scale));
    return m;
}

} // namespace

void ClientApp::initModels()
{
    m_useModels = !m_cli.has("box-avatars");
    m_models = std::make_unique<model::ModelLibrary>(m_assets.vfs);
    std::string err;
    const i32 atlasMax = std::clamp(m_renderer.maxTextureSize(), 1024, 4096);
    if (auto atlas = model::buildModelAtlas(m_assets.vfs, atlasMax, &err))
    {
        for (const auto& w : atlas->warnings) BQ_LOG_WARN("model", "model textures: {}", w);
        if (m_renderer.setModelAtlas(*atlas)) m_modelAtlas = std::move(*atlas);
    }
    else if (!err.empty()) BQ_LOG_WARN("model", "model textures: {}", err);
    std::vector<std::string> layerWarns;
    m_layerLib.load(m_assets.vfs, &layerWarns);
    for (const auto& w : layerWarns) BQ_LOG_WARN("model", "appearance layer: {}", w);
    if (!m_content.appearance.empty() && !m_localLook)
        m_localLook = m_content.appearance.randomLook("humanoid", model::hashAppearanceId(m_playerName));
#if !defined(BQ_SHIPPING)
    m_modelWatch = std::make_unique<vfs::FileWatcher>(m_assets.vfs);
    m_modelWatch->watchDirectory("assets:/models", ".bqmodel");
    m_modelWatch->watchDirectory("assets:/animations", ".bqanim");
    m_modelWatch->watchDirectory("assets:/textures/models", ".png");
    m_modelWatch->watchDirectory("assets:/textures/blocks", ".png");
    m_modelWatch->watchDirectory("assets:/textures/items", ".png");
    m_modelWatch->watchDirectory("assets:/data/appearance", ".json");
    m_modelWatch->startBackground();
#endif
}

void ClientApp::pollModels(double now)
{
    if (!m_modelWatch || now < m_nextModelPoll) return;
    m_nextModelPoll = now + 0.5;
    const auto changed = m_modelWatch->poll();
    if (changed.empty()) return;
    // Every model and clip pointer dies with the library's cache: the animators go first.
    m_entityAnims.clear();
    m_firstPersonMask.clear();
    m_partMats.clear();
    m_models->clear();
    m_modelIcons.clear();
    m_itemIcons.clear();
    std::string err;
    const i32 atlasMax = std::clamp(m_renderer.maxTextureSize(), 1024, 4096);
    if (auto atlas = model::buildModelAtlas(m_assets.vfs, atlasMax, &err))
    {
        if (m_renderer.setModelAtlas(*atlas)) m_modelAtlas = std::move(*atlas);
    }
    m_content.appearance.load(m_assets.vfs);
    m_layerLib.load(m_assets.vfs);
    m_compositeCache.clear();
    ++m_modelReloads;
    BQ_LOG_INFO("model", "hot reload: {} file(s) changed ({})", changed.size(), changed.front());
}

ClientApp::EntityAnim* ClientApp::entityAnim(u32 key, const std::string& modelId, const std::vector<std::string>& clips)
{
    if (!m_useModels || !m_models || modelId.empty()) return nullptr;
    EntityAnim& ea = m_entityAnims[key];
    if (ea.generation != m_models->generation() || ea.modelId != modelId)
    {
        const model::Model* m = m_models->model(modelId);
        ea.anim.setModel(m, m ? m_models->clips(modelId, clips) : nullptr);
        ea.generation = m_models->generation();
        ea.modelId = modelId;
        ea.lastTime = -1.0;
    }
    return ea.anim.model() ? &ea : nullptr;
}

const MountLook* ClientApp::mountLookOf(net::NetId id) const
{
    const auto it = m_game.appearances.find(id);
    if (it == m_game.appearances.end() || !it->second.mount) return nullptr;
    const StatusDef* s = m_content.combat.statusByHash(it->second.mount);
    return s && s->mount ? &*s->mount : nullptr;
}

void ClientApp::animate(EntityAnim& ea, net::NetId id, const glm::vec3& pos, u8 state, int onGround, float windup, double now, float distance,
    bool climbing, u8 climbDir, bool seated, bool looting)
{
    const float dt = ea.lastTime < 0.0 ? 0.0f : static_cast<float>(std::clamp(now - ea.lastTime, 0.0, 0.25));
    // Detect corner turns while climbing before updating climbSide so we still know the approach side.
    if (climbing)
    {
        const float targetYaw = climbDirYaw(climbDir);
        if (!ea.wasClimbing)
        {
            ea.climbYaw = targetYaw;
        }
        else
        {
            if (climbDir != ea.lastClimbDir)
            {
                const float dYaw = std::remainder(targetYaw - climbDirYaw(ea.lastClimbDir), kTwoPi);
                bool right = dYaw > 0.0f;
                bool outside = false;
                if (ea.climbSide > 0.1f)
                {
                    right = true;
                    outside = (climbDir == climbDirLeft(ea.lastClimbDir));
                }
                else if (ea.climbSide < -0.1f)
                {
                    right = false;
                    outside = (climbDir == climbDirRight(ea.lastClimbDir));
                }
                ea.anim.climbCorner(right, outside);
            }
            const float diff = std::remainder(targetYaw - ea.climbYaw, kTwoPi);
            ea.climbYaw = std::remainder(ea.climbYaw + diff * (1.0f - std::exp(-dt * 12.0f)), kTwoPi);
        }
    }
    ea.wasClimbing = climbing;
    ea.lastClimbDir = climbDir;

    if (dt > 0.0f)
    {
        // Speed from the interpolated position, smoothed so snapshot steps don't flicker the clip.
        const glm::vec2 step(pos.x - ea.lastPos.x, pos.z - ea.lastPos.z);
        const float k = 1.0f - std::exp(-dt * 12.0f);
        ea.speed += (glm::length(step) / dt - ea.speed) * k;
        ea.climb += ((pos.y - ea.lastPos.y) / dt - ea.climb) * k;
        if (climbing)
        {
            const glm::vec3 n = climbDirVector(climbDir);
            const float sideVel = (-n.z * step.x + n.x * step.y) / dt;
            ea.climbSide += (sideVel - ea.climbSide) * k;
        }
        else
            ea.climbSide = 0.0f;
    }
    else
    {
        ea.speed = 0.0f;
        ea.climb = 0.0f;
        ea.climbSide = 0.0f;
    }
    ea.lastPos = pos;
    ea.lastTime = now;
    ea.seen = now;

    if (auto flash = m_game.hitFlash.find(id); flash != m_game.hitFlash.end() && flash->second > ea.lastHit)
    {
        ea.lastHit = flash->second;
        ea.anim.hit();
    }
    model::AvatarInput in;
    in.speed = seated ? 0.0f : ea.speed;
    in.airborne = seated ? false : onGround >= 0 ? onGround == 0 :
                                                   std::abs(ea.climb) > 2.5f;
    in.state = state;
    in.windup = windup;
    in.climbing = climbing;
    in.climbSpeed = std::sqrt(ea.speed * ea.speed + ea.climb * ea.climb);
    in.climbSide = ea.climbSide;
    in.climbUp = ea.climb;
    in.looting = looting && !seated;
    m_animEvents.clear();
    ea.anim.update(dt, in, distance, m_audio || m_vfx ? &m_animEvents : nullptr);
    if (!m_animEvents.empty()) playAnimEvents(m_animEvents, pos);
}

void ClientApp::resolveCompositeOverrides(const model::CharacterLook& look, std::vector<model::FaceOverride>& out)
{
    out.clear();
    m_faceOverrideNamesScratch.clear();
    if (m_content.appearance.empty() || m_layerLib.count() == 0) return;
    const auto stacks = m_content.appearance.buildFaceStacks(look);
    m_faceOverrideNamesScratch.reserve(stacks.size());
    out.reserve(stacks.size());
    for (const auto& st : stacks)
    {
        BQ_FRAME_SECTION("painting faces");
        auto rect = m_compositeCache.resolve(st, m_layerLib, m_compositeFrame, &m_compositeBudget);
        if (!rect) continue;
        m_faceOverrideNamesScratch.push_back(st.nodeName);
        out.push_back({m_faceOverrideNamesScratch.back(), st.face, *rect, true, true});
    }
}

void ClientApp::applyLocalLook(const model::CharacterLook& look)
{
    const model::CharacterLook clean = m_content.appearance.empty() ? look : m_content.appearance.sanitize(look);
    m_localLook = clean;
    if (m_online && m_net.welcome())
    {
        const std::vector<i32> ints = {
            static_cast<i32>(clean.species),
            static_cast<i32>(clean.skinColor),
            static_cast<i32>(clean.hairColor),
            static_cast<i32>(clean.eyeColor),
            static_cast<i32>(clean.accentColor),
            static_cast<i32>(clean.baseSkin),
            static_cast<i32>(clean.complexion),
            static_cast<i32>(clean.marking),
            static_cast<i32>(clean.eyes),
            static_cast<i32>(clean.brows),
            static_cast<i32>(clean.mouth),
            static_cast<i32>(clean.facialHair),
            static_cast<i32>(clean.hair),
            static_cast<i32>(clean.accessory),
            static_cast<i32>(clean.accessory2),
            static_cast<i32>(clean.bodyType),
            static_cast<i32>(clean.primaryColor),
            static_cast<i32>(clean.secondaryColor),
            static_cast<i32>(clean.headgear),
            static_cast<i32>(clean.top),
            static_cast<i32>(clean.hands),
            static_cast<i32>(clean.waist),
            static_cast<i32>(clean.legs),
            static_cast<i32>(clean.feet),
            static_cast<i32>(clean.back),
            static_cast<i32>(clean.mainHand),
            static_cast<i32>(clean.offHand),
        };
        sendAction(net::ActionKind::SetLook, ints, {});
    }
}

bool ClientApp::appendModelAvatar(EntityAnim& ea, const glm::mat4& world, const std::array<u32, model::kMaterialSlotCount>& slots,
    const net::EntityAppearance* look, u32 tint, std::span<const u8> only, const model::CharacterLook* charLook)
{
    const model::Model& body = *ea.anim.model();
    if (m_modelDraw.draws.size() + body.nodes.size() + 128 > kMaxModelInstances) return false;
    const auto& mats = ea.anim.matrices();
    const model::ModelAtlas* atlas = m_modelAtlas ? &*m_modelAtlas : nullptr;
    std::span<const model::FaceOverride> overrides;
    if (charLook)
    {
        resolveCompositeOverrides(*charLook, m_faceOverridesScratch);
        overrides = m_faceOverridesScratch;
    }
    model::appendModel(m_modelDraw, body, mats, world, slots, atlas, tint, only, overrides);

    u32 equippedGearMask = 0;
    if (look)
        for (const auto& s : look->slots)
            if (s.slot < 32 && !s.parts.empty()) equippedGearMask |= (1u << s.slot);

    std::vector<glm::mat4> boundMats;
    std::vector<u8> boundOnly;
    auto drawAttachment = [&](const model::Model& pm, const std::string& socketName, const std::array<u32, model::kMaterialSlotCount>& colors)
    {
        if (m_modelDraw.draws.size() + pm.nodes.size() > kMaxModelInstances) return;
        if (model::evaluateBound(pm, body, mats, boundMats, only, only.empty() ? nullptr : &boundOnly))
        {
            model::appendModel(m_modelDraw, pm, boundMats, world, colors, atlas, tint,
                only.empty() ? std::span<const u8>{} : std::span<const u8>(boundOnly));
            return;
        }
        if (socketName.empty()) return;
        const model::Socket* socket = body.findSocket(socketName);
        if (!socket) return;
        if (!only.empty() && (socket->node < 0 || static_cast<size_t>(socket->node) >= only.size() || !only[static_cast<size_t>(socket->node)]))
            return;
        auto [pit, fresh] = m_partMats.try_emplace(&pm);
        if (fresh) model::evaluate(pm, nullptr, pit->second);
        model::appendModel(m_modelDraw, pm, pit->second, world * model::socketMatrix(*socket, mats), colors, atlas, tint);
    };

    if (charLook && !m_content.appearance.empty())
    {
        std::vector<model::ResolvedWearable> wearables;
        m_content.appearance.resolveWearables(*charLook, equippedGearMask, wearables);
        for (const auto& w : wearables)
        {
            const model::Model* wm = m_models->model(w.modelId);
            if (!wm) continue;
            auto colors = wm->slotColors;
            if (w.skinColor) colors[static_cast<size_t>(model::MaterialSlot::Skin)] = w.skinColor;
            if (w.primaryColor) colors[static_cast<size_t>(model::MaterialSlot::Primary)] = w.primaryColor;
            if (w.accentColor) colors[static_cast<size_t>(model::MaterialSlot::Accent)] = w.accentColor;
            if (w.materialColor) colors[static_cast<size_t>(model::MaterialSlot::Material)] = w.materialColor;
            drawAttachment(*wm, w.socket, colors);
        }
    }

    if (!look) return true;
    // Gear parts on the body's bones or sockets, in the crafted material's colour.
    const ItemDatabase& db = m_content.items;
    const model::SpeciesAppearanceDef* sp = charLook ? m_content.appearance.speciesByHash(charLook->species) : nullptr;
    const model::BodyTypeDef* bt = charLook ? m_content.appearance.resolveBodyType(*charLook) : nullptr;
    for (const auto& slot : look->slots)
    {
        const float glow = 1.0f + 0.05f * static_cast<float>(slot.upgrade);
        for (const auto& part : slot.parts)
        {
            const PartDef* pd = db.partByHash(part.part);
            const MaterialDef* mat = db.materialByHash(part.material);
            if (!pd || !mat) continue;
            const std::string& partModelId = bt ? pd->resolveModel(sp ? std::string_view(sp->id) : std::string_view{}, bt->id, bt->fit, bt->tags) : pd->model;
            if (partModelId.empty()) continue;
            const model::Model* pm = m_models->model(partModelId);
            if (!pm) continue;
            auto colors = pm->slotColors;
            colors[static_cast<size_t>(model::MaterialSlot::Skin)] = slots[static_cast<size_t>(model::MaterialSlot::Skin)];
            colors[static_cast<size_t>(model::MaterialSlot::Material)] = scaleColor(mat->color, glow);
            drawAttachment(*pm, pd->socket, colors);
        }
    }
    return true;
}

void ClientApp::appendFirstPerson(FrameView& view)
{
    auto it = m_entityAnims.find(0);
    if (it == m_entityAnims.end() || !it->second.anim.model()) return;
    EntityAnim& ea = it->second;
    const model::Model& body = *ea.anim.model();
    if (m_firstPersonMask.size() != body.nodes.size())
    {
        m_firstPersonMask.assign(body.nodes.size(), 0);
        if (const model::NodeSet* set = body.findSet("first_person"))
            for (u16 n : set->nodes)
                if (n < m_firstPersonMask.size()) m_firstPersonMask[n] = 1;
    }
    // Turned with the view, the body is tipped forward about the shoulders (just above and behind
    // the eye), so the forearms reach forward and the hands and what they hold sit in the lower
    // corners.
    constexpr float kShoulderHeight = 1.4f, kTip = 0.87f; // about 50 degrees
    const glm::vec3 eye = view.cameraPos;
    glm::mat4 w = glm::translate(glm::mat4(1.0f), eye);
    w = glm::rotate(w, -cameraYaw(), glm::vec3(0.0f, 1.0f, 0.0f));
    w = glm::rotate(w, m_pitch, glm::vec3(1.0f, 0.0f, 0.0f));
    w = glm::translate(w, glm::vec3(0.0f, 0.08f, 0.11f));
    w = glm::rotate(w, kTip, glm::vec3(1.0f, 0.0f, 0.0f));
    w = glm::translate(w, glm::vec3(0.0f, -kShoulderHeight, 0.0f));
    const net::EntityAppearance* look = nullptr;
    if (m_online && m_net.welcome())
        if (auto a = m_game.appearances.find(m_net.welcome()->entityId); a != m_game.appearances.end()) look = &a->second;
    const model::CharacterLook* selfLook = (look && look->look) ? &*look->look : (m_localLook ? &*m_localLook : nullptr);
    auto slots = body.slotColors;
    if (selfLook)
    {
        slots[static_cast<size_t>(model::MaterialSlot::Skin)] = selfLook->skinColor | 0xFFu;
        slots[static_cast<size_t>(model::MaterialSlot::Primary)] = selfLook->primaryColor | 0xFFu;
        slots[static_cast<size_t>(model::MaterialSlot::Accent)] = selfLook->secondaryColor | 0xFFu;
    }
    else
        slots[static_cast<size_t>(model::MaterialSlot::Primary)] = sim::playerColorFor(m_playerName);
    const net::NetId me = m_online && m_net.welcome() ? m_net.welcome()->entityId : 0;
    appendModelAvatar(ea, w, slots, look, me && isHiddenEntity(me) ? kHiddenTint : 0xFFFFFFFFu, m_firstPersonMask, selfLook);
}

void ClientApp::animateCast(const net::CastEvent& e, const AbilityDef* a)
{
    const net::NetId me = m_net.welcome() ? m_net.welcome()->entityId : 0;
    auto it = m_entityAnims.find(e.caster == me ? 0 : e.caster);
    if (it == m_entityAnims.end() || !it->second.anim.model() || !a) return;
    model::AvatarAnimator& anim = it->second.anim;
    const model::Clip* own = nullptr;
    if (!a->anim.empty())
        if (const model::ClipSet* set = m_models->clips(it->second.modelId)) own = set->find(a->anim);
    model::ClipRole role = model::ClipRole::Cast;
    if (a->kind == AbilityKind::MeleeArc || a->kind == AbilityKind::Dash) role = model::ClipRole::Attack;
    else if (a->kind == AbilityKind::Projectile && a->weapon == "bow") role = model::ClipRole::Shoot;
    if (e.phase == net::CastPhase::Start && e.duration > 0.0f)
        anim.action(role, e.duration, own); // a cast time or channel: the clip fills it
    else if (e.phase == net::CastPhase::Complete && a->castTime <= 0.0 && a->channel <= 0.0)
        anim.action(role, a->kind == AbilityKind::GroundAoe ? static_cast<float>(std::max(0.0, a->delay)) : 0.0f, own);
}

void ClientApp::animateCraft(std::string_view clipName)
{
    auto it = m_entityAnims.find(0);
    if (it == m_entityAnims.end() || !it->second.anim.model() || !m_models) return;
    const model::ClipSet* set = m_models->clips(it->second.modelId);
    if (!set) return;
    const model::Clip* clip = set->find(clipName);
    if (!clip) clip = set->find("interact");
    if (clip) it->second.anim.action(model::ClipRole::Cast, 0.0f, clip);
}

void ClientApp::seatRider(EntityAnim& ea, bool riding)
{
    const model::Clip* clip = nullptr;
    if (riding && m_models)
        if (const model::ClipSet* set = m_models->clips(ea.modelId))
        {
            clip = set->find("riding_loop");
            if (!clip) clip = set->find("sitting_idle_loop");
        }
    if (riding || ea.seated) ea.anim.setLoopAction(clip);
    ea.seated = riding;
}

void ClientApp::updateSelfGatherAnim(EntityAnim& ea)
{
    const model::Clip* clip = nullptr;
    if (m_game.gather && m_game.gather->state == net::GatherState::Active && m_world && m_models)
    {
        const Voxel v = m_world->voxelAt(m_game.gather->x, m_game.gather->y, m_game.gather->z);
        if (!v.isEmpty())
            if (const auto& g = m_content.blockRegistry.def(v.material()).gather)
                if (const model::ClipSet* set = m_models->clips(ea.modelId))
                {
                    clip = set->find(model::gatherClipForSkill(g->skill));
                    if (!clip) clip = set->find("interact");
                }
    }
    ea.anim.setLoopAction(clip);
}

std::string ClientApp::modelIcon(const std::string& key, std::span<const std::pair<const PartDef*, const MaterialDef*>> parts)
{
    if (!m_useModels) return {};
    if (!m_models) m_models = std::make_unique<model::ModelLibrary>(m_assets.vfs); // --ui-screenshot runs without initModels
    if (!m_modelAtlas) m_modelAtlas = model::buildModelAtlas(m_assets.vfs, 4096);
    if (auto it = m_modelIcons.find(key); it != m_modelIcons.end() && (it->second.empty() || m_ui.image(it->second))) return it->second;
    BQ_FRAME_SECTION("drawing gear icons");
    // Every part of one piece of gear is built at the same socket's origin, so they assemble
    // where they stand.
    std::vector<model::IconPart> icon;
    model::IconView view = model::IconView::Object;
    for (const auto& [pd, mat] : parts)
    {
        if (!pd || pd->model.empty()) continue;
        const model::Model* m = m_models->model(pd->model);
        if (!m) continue;
        model::IconPart ip;
        ip.model = m;
        ip.slotColors = m->slotColors;
        if (mat) ip.slotColors[static_cast<size_t>(model::MaterialSlot::Material)] = mat->color | 0xFFu;
        icon.push_back(ip);
        if (pd->socket == "hand_r") view = model::IconView::Weapon;
        else if (pd->socket == "hand_l") view = model::IconView::Offhand;
    }
    std::string name;
    if (!icon.empty())
    {
        constexpr i32 kIconSize = 64;
        const model::ModelAtlas* atlas = m_modelAtlas ? &*m_modelAtlas : nullptr;
        const auto pixels = model::renderModelIcon(icon, kIconSize, view, atlas);
        if (!pixels.empty() && m_ui.setImagePixels("model_icon:" + key, kIconSize, kIconSize, pixels.data())) name = "model_icon:" + key;
    }
    m_modelIcons[key] = name;
    return name;
}

std::string ClientApp::lookPortrait(const model::CharacterLook& look)
{
    if (!m_useModels || m_content.appearance.empty()) return {};
    if (!m_models) m_models = std::make_unique<model::ModelLibrary>(m_assets.vfs); // --ui-screenshot runs without initModels
    if (!m_modelAtlas) m_modelAtlas = model::buildModelAtlas(m_assets.vfs, 4096);
    BQ_FRAME_SECTION("drawing portraits");
    if (m_layerLib.count() == 0) m_layerLib.load(m_assets.vfs);
    const std::string bodyModelId = m_content.appearance.resolveBodyModel(look, m_content.config.playerModel);
    const model::Model* body = m_models->model(bodyModelId);
    if (!body) return {};
    std::vector<glm::mat4> bodyMats;
    model::evaluate(*body, nullptr, bodyMats);
    // The head and whatever hangs from it.
    std::vector<u8> only(body->nodes.size(), 0);
    for (size_t i = 0; i < body->nodes.size(); ++i)
    {
        const i32 parent = body->nodes[i].parent;
        only[i] = body->nodes[i].name == "head" || (parent >= 0 && static_cast<size_t>(parent) < i && only[static_cast<size_t>(parent)]);
    }
    // Each face the look paints, composited as the GPU atlas would hold it.
    const auto stacks = m_content.appearance.buildFaceStacks(look);
    std::vector<std::vector<u8>> pixels(stacks.size());
    std::vector<model::IconFaceImage> faces;
    faces.reserve(stacks.size());
    for (size_t i = 0; i < stacks.size(); ++i)
        if (model::compositeLayers(stacks[i].ops, m_layerLib, model::kCompositeTexSize, pixels[i]))
            faces.push_back({stacks[i].nodeName, stacks[i].face, pixels[i].data(), model::kCompositeTexSize});

    std::vector<model::ResolvedWearable> wearables;
    m_content.appearance.resolveWearables(look, 0u, wearables);
    std::vector<std::vector<glm::mat4>> wearMats(wearables.size());
    std::vector<std::vector<u8>> wearMasks(wearables.size());

    std::vector<model::IconPart> iconParts;
    iconParts.reserve(1 + wearables.size());
    model::IconPart basePart;
    basePart.model = body;
    basePart.slotColors = body->slotColors;
    basePart.slotColors[static_cast<size_t>(model::MaterialSlot::Skin)] = look.skinColor | 0xFFu;
    basePart.slotColors[static_cast<size_t>(model::MaterialSlot::Primary)] = look.primaryColor | 0xFFu;
    basePart.slotColors[static_cast<size_t>(model::MaterialSlot::Accent)] = look.secondaryColor | 0xFFu;
    basePart.faceImages = faces;
    basePart.only = only;
    basePart.matrices = bodyMats;
    iconParts.push_back(basePart);

    for (size_t i = 0; i < wearables.size(); ++i)
    {
        const auto& w = wearables[i];
        const model::Model* wm = m_models->model(w.modelId);
        if (!wm) continue;
        model::IconPart wp;
        wp.model = wm;
        wp.slotColors = wm->slotColors;
        if (w.skinColor) wp.slotColors[static_cast<size_t>(model::MaterialSlot::Skin)] = w.skinColor;
        if (w.primaryColor) wp.slotColors[static_cast<size_t>(model::MaterialSlot::Primary)] = w.primaryColor;
        if (w.accentColor) wp.slotColors[static_cast<size_t>(model::MaterialSlot::Accent)] = w.accentColor;
        if (w.materialColor) wp.slotColors[static_cast<size_t>(model::MaterialSlot::Material)] = w.materialColor;
        if (model::evaluateBound(*wm, *body, bodyMats, wearMats[i], only, &wearMasks[i]))
        {
            bool anyHead = false;
            for (size_t ni = 0; ni < wm->nodes.size() && ni < wearMasks[i].size(); ++ni)
                if (wearMasks[i][ni] && wm->nodes[ni].primitive != model::Primitive::None) anyHead = true;
            if (!anyHead) continue;
            wp.only = wearMasks[i];
            wp.matrices = wearMats[i];
            iconParts.push_back(wp);
        }
        else if (w.socket == "head")
        {
            if (const model::Socket* s = body->findSocket("head"))
            {
                wp.world = model::socketMatrix(*s, bodyMats);
                iconParts.push_back(wp);
            }
        }
    }

    constexpr i32 kPortraitSize = 128;
    const auto image = model::renderModelIcon(iconParts, kPortraitSize, model::IconView::Portrait,
        m_modelAtlas ? &*m_modelAtlas : nullptr);
    if (image.empty() || !m_ui.setImagePixels("char_portrait", kPortraitSize, kPortraitSize, image.data())) return {};
    return "char_portrait";
}

// Stage 16 milestone 4: the whole character for the select and create screens, standing in its
// look and the gear it wears. Redrawn only when the look or gear change.
std::string ClientApp::figurePortrait(const std::string& image, const model::CharacterLook& look, const net::EntityAppearance* gear)
{
    if (!m_useModels || m_content.appearance.empty()) return {};
    u64 key = 1469598103934665603ull;
    const auto mix = [&key](u32 v)
    {
        key = (key ^ v) * 1099511628211ull;
    };
    for (u32 v : {look.species, look.skinColor, look.hairColor, look.eyeColor, look.accentColor, look.baseSkin, look.complexion, look.marking,
             look.eyes, look.brows, look.mouth, look.facialHair, look.hair, look.accessory, look.accessory2, look.bodyType, look.primaryColor,
             look.secondaryColor, look.headgear, look.top, look.hands, look.waist, look.legs, look.feet, look.back, look.mainHand, look.offHand})
        mix(v);
    if (gear)
        for (const auto& s : gear->slots)
        {
            mix(s.slot);
            mix(s.gear);
            for (const auto& part : s.parts) mix(part.part), mix(part.material);
        }
    if (auto it = m_figureKeys.find(image); it != m_figureKeys.end() && it->second == key && m_ui.image(image)) return image;

    BQ_FRAME_SECTION("drawing portraits");
    if (!m_models) m_models = std::make_unique<model::ModelLibrary>(m_assets.vfs); // --ui-screenshot runs without initModels
    if (!m_modelAtlas) m_modelAtlas = model::buildModelAtlas(m_assets.vfs, 4096);
    if (m_layerLib.count() == 0) m_layerLib.load(m_assets.vfs);
    const model::Model* body = m_models->model(m_content.appearance.resolveBodyModel(look, m_content.config.playerModel));
    if (!body) return {};
    std::vector<glm::mat4> bodyMats;
    model::evaluate(*body, nullptr, bodyMats);

    const auto stacks = m_content.appearance.buildFaceStacks(look);
    std::vector<std::vector<u8>> pixels(stacks.size());
    std::vector<model::IconFaceImage> faces;
    faces.reserve(stacks.size());
    for (size_t i = 0; i < stacks.size(); ++i)
        if (model::compositeLayers(stacks[i].ops, m_layerLib, model::kCompositeTexSize, pixels[i]))
            faces.push_back({stacks[i].nodeName, stacks[i].face, pixels[i].data(), model::kCompositeTexSize});

    // What each part is drawn with: the body's bones (evaluateBound) or a socket.
    struct Placed
    {
        const model::Model* model;
        std::array<u32, model::kMaterialSlotCount> colors;
        std::string socket;
    };
    std::vector<Placed> placed;
    u32 equippedGearMask = 0;
    if (gear)
        for (const auto& s : gear->slots)
            if (s.slot < 32 && !s.parts.empty()) equippedGearMask |= (1u << s.slot);
    std::vector<model::ResolvedWearable> wearables;
    m_content.appearance.resolveWearables(look, equippedGearMask, wearables);
    for (const auto& w : wearables)
        if (const model::Model* wm = m_models->model(w.modelId))
        {
            auto colors = wm->slotColors;
            if (w.skinColor) colors[static_cast<size_t>(model::MaterialSlot::Skin)] = w.skinColor;
            if (w.primaryColor) colors[static_cast<size_t>(model::MaterialSlot::Primary)] = w.primaryColor;
            if (w.accentColor) colors[static_cast<size_t>(model::MaterialSlot::Accent)] = w.accentColor;
            if (w.materialColor) colors[static_cast<size_t>(model::MaterialSlot::Material)] = w.materialColor;
            placed.push_back({wm, colors, w.socket});
        }
    if (gear)
    {
        const ItemDatabase& db = m_content.items;
        const model::SpeciesAppearanceDef* sp = m_content.appearance.speciesByHash(look.species);
        const model::BodyTypeDef* bt = m_content.appearance.resolveBodyType(look);
        for (const auto& slot : gear->slots)
            for (const auto& part : slot.parts)
            {
                const PartDef* pd = db.partByHash(part.part);
                const MaterialDef* mat = db.materialByHash(part.material);
                if (!pd || !mat) continue;
                const std::string& id = bt ? pd->resolveModel(sp ? std::string_view(sp->id) : std::string_view{}, bt->id, bt->fit, bt->tags) : pd->model;
                const model::Model* pm = id.empty() ? nullptr : m_models->model(id);
                if (!pm) continue;
                auto colors = pm->slotColors;
                colors[static_cast<size_t>(model::MaterialSlot::Skin)] = look.skinColor | 0xFFu;
                colors[static_cast<size_t>(model::MaterialSlot::Material)] = scaleColor(mat->color, 1.0f + 0.05f * static_cast<float>(slot.upgrade));
                placed.push_back({pm, colors, pd->socket});
            }
    }

    std::vector<model::IconPart> parts;
    std::vector<std::vector<glm::mat4>> mats(placed.size());
    parts.reserve(1 + placed.size());
    model::IconPart base;
    base.model = body;
    base.slotColors = body->slotColors;
    base.slotColors[static_cast<size_t>(model::MaterialSlot::Skin)] = look.skinColor | 0xFFu;
    base.slotColors[static_cast<size_t>(model::MaterialSlot::Primary)] = look.primaryColor | 0xFFu;
    base.slotColors[static_cast<size_t>(model::MaterialSlot::Accent)] = look.secondaryColor | 0xFFu;
    base.faceImages = faces;
    base.matrices = bodyMats;
    parts.push_back(base);
    for (size_t i = 0; i < placed.size(); ++i)
    {
        model::IconPart ip;
        ip.model = placed[i].model;
        ip.slotColors = placed[i].colors;
        if (model::evaluateBound(*placed[i].model, *body, bodyMats, mats[i], {}, nullptr)) ip.matrices = mats[i];
        else if (const model::Socket* s = placed[i].socket.empty() ? nullptr : body->findSocket(placed[i].socket))
            ip.world = model::socketMatrix(*s, bodyMats);
        else
            continue;
        parts.push_back(ip);
    }

    constexpr i32 kFigureSize = 192;
    const auto pixelsOut = model::renderModelIcon(parts, kFigureSize, model::IconView::Portrait, m_modelAtlas ? &*m_modelAtlas : nullptr);
    if (pixelsOut.empty() || !m_ui.setImagePixels(image, kFigureSize, kFigureSize, pixelsOut.data())) return {};
    m_figureKeys[image] = key;
    return image;
}

std::string ClientApp::itemIcon(const std::string& id, u32 tint)
{
    if (id.empty()) return {};
    const std::string key = tint == 0xFFFFFFFFu ? id : std::format("{}:{:08x}", id, tint);
    if (auto it = m_itemIcons.find(key); it != m_itemIcons.end() && (it->second.empty() || m_ui.image(it->second))) return it->second;
    BQ_FRAME_SECTION("loading item icons");
    std::string name;
    if (auto bytes = m_assets.vfs.read("assets:/textures/items/" + id + ".png"))
    {
        if (auto img = decodePng(*bytes, id))
        {
            std::vector<u8> pixels = std::move(img->rgba);
            if (tint != 0xFFFFFFFFu)
            {
                const u32 tr = (tint >> 24) & 0xFFu, tg = (tint >> 16) & 0xFFu, tb = (tint >> 8) & 0xFFu;
                for (size_t i = 0; i + 3 < pixels.size(); i += 4)
                {
                    if (pixels[i + 3] == 0) continue;
                    if (pixels[i] <= 40 && pixels[i + 1] <= 40 && pixels[i + 2] <= 40) continue; // keep dark ink outline
                    pixels[i] = static_cast<u8>((pixels[i] * tr + 127u) / 255u);
                    pixels[i + 1] = static_cast<u8>((pixels[i + 1] * tg + 127u) / 255u);
                    pixels[i + 2] = static_cast<u8>((pixels[i + 2] * tb + 127u) / 255u);
                }
            }
            if (m_ui.setImagePixels("item_icon:" + key, img->width, img->height, pixels.data())) name = "item_icon:" + key;
        }
    }
    m_itemIcons[key] = name;
    return name;
}

} // namespace bq::client
