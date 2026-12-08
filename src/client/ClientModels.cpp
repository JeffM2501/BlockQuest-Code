// Stage 7: avatars, creatures and gear drawn as animated primitive models
// (docs/MODELS_AND_ANIMATION.md, "In the game").
#include "ClientApp.h"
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
    if (auto atlas = model::buildModelAtlas(m_assets.vfs, 1024, &err))
    {
        if (m_renderer.setModelAtlas(*atlas)) m_modelAtlas = std::move(*atlas);
    }
    else if (!err.empty()) BQ_LOG_WARN("model", "model textures: {}", err);
#if !defined(BQ_SHIPPING)
    m_modelWatch = std::make_unique<vfs::FileWatcher>(m_assets.vfs);
    m_modelWatch->watchDirectory("assets:/models", ".bqmodel");
    m_modelWatch->watchDirectory("assets:/animations", ".bqanim");
    m_modelWatch->watchDirectory("assets:/textures/models", ".png");
    m_modelWatch->watchDirectory("assets:/textures/items", ".png");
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
    if (auto atlas = model::buildModelAtlas(m_assets.vfs, 1024, &err))
    {
        if (m_renderer.setModelAtlas(*atlas)) m_modelAtlas = std::move(*atlas);
    }
    ++m_modelReloads;
    BQ_LOG_INFO("model", "hot reload: {} file(s) changed ({})", changed.size(), changed.front());
}

ClientApp::EntityAnim* ClientApp::entityAnim(net::NetId id, const std::string& modelId, const std::vector<std::string>& clips)
{
    if (!m_useModels || !m_models || modelId.empty()) return nullptr;
    EntityAnim& ea = m_entityAnims[id];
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

void ClientApp::animate(EntityAnim& ea, net::NetId id, const glm::vec3& pos, u8 state, int onGround, float windup, double now, float distance,
    bool climbing)
{
    const float dt = ea.lastTime < 0.0 ? 0.0f : static_cast<float>(std::clamp(now - ea.lastTime, 0.0, 0.25));
    if (dt > 0.0f)
    {
        // Speed from the interpolated position, smoothed so snapshot steps don't flicker the clip.
        const glm::vec2 step(pos.x - ea.lastPos.x, pos.z - ea.lastPos.z);
        const float k = 1.0f - std::exp(-dt * 12.0f);
        ea.speed += (glm::length(step) / dt - ea.speed) * k;
        ea.climb += ((pos.y - ea.lastPos.y) / dt - ea.climb) * k;
    }
    else
    {
        ea.speed = 0.0f;
        ea.climb = 0.0f;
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
    in.speed = ea.speed;
    in.airborne = onGround >= 0 ? onGround == 0 : std::abs(ea.climb) > 2.5f;
    in.state = state;
    in.windup = windup;
    in.climbing = climbing;
    in.climbSpeed = std::sqrt(ea.speed * ea.speed + ea.climb * ea.climb);
    m_animEvents.clear();
    ea.anim.update(dt, in, distance, m_audio || m_vfx ? &m_animEvents : nullptr);
    if (!m_animEvents.empty()) playAnimEvents(m_animEvents, pos);
}

bool ClientApp::appendModelAvatar(EntityAnim& ea, const glm::mat4& world, const std::array<u32, model::kMaterialSlotCount>& slots,
    const net::EntityAppearance* look, u32 tint, std::span<const u8> only)
{
    const model::Model& body = *ea.anim.model();
    if (m_modelDraw.draws.size() + body.nodes.size() + 48 > kMaxModelInstances) return false;
    const auto& mats = ea.anim.matrices();
    const model::ModelAtlas* atlas = m_modelAtlas ? &*m_modelAtlas : nullptr;
    model::appendModel(m_modelDraw, body, mats, world, slots, atlas, tint, only);
    if (!look) return true;
    // Gear parts on the body's sockets, in the crafted material's colour.
    const ItemDatabase& db = m_content.items;
    for (const auto& slot : look->slots)
    {
        const float glow = 1.0f + 0.05f * static_cast<float>(slot.upgrade);
        for (const auto& part : slot.parts)
        {
            const PartDef* pd = db.partByHash(part.part);
            const MaterialDef* mat = db.materialByHash(part.material);
            if (!pd || !mat || pd->model.empty()) continue;
            const model::Model* pm = m_models->model(pd->model);
            const model::Socket* socket = pm ? body.findSocket(pd->socket) : nullptr;
            if (!socket) continue;
            if (!only.empty() && (socket->node >= only.size() || !only[socket->node])) continue;
            auto [pit, fresh] = m_partMats.try_emplace(pm);
            if (fresh) model::evaluate(*pm, nullptr, pit->second); // parts don't animate: their rest pose
            const std::vector<glm::mat4>& partMats = pit->second;
            auto colors = pm->slotColors;
            colors[static_cast<size_t>(model::MaterialSlot::Material)] = scaleColor(mat->color, glow);
            model::appendModel(m_modelDraw, *pm, partMats, world * model::socketMatrix(*socket, mats), colors, atlas, tint);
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
    auto slots = body.slotColors;
    slots[static_cast<size_t>(model::MaterialSlot::Primary)] = sim::playerColorFor(m_playerName);
    appendModelAvatar(ea, w, slots, look, 0xFFFFFFFFu, m_firstPersonMask);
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

std::string ClientApp::modelIcon(const std::string& key, std::span<const std::pair<const PartDef*, const MaterialDef*>> parts)
{
    if (!m_useModels) return {};
    if (!m_models) m_models = std::make_unique<model::ModelLibrary>(m_assets.vfs); // --ui-screenshot runs without initModels
    if (!m_modelAtlas) m_modelAtlas = model::buildModelAtlas(m_assets.vfs, 1024);
    if (auto it = m_modelIcons.find(key); it != m_modelIcons.end() && (it->second.empty() || m_ui.image(it->second))) return it->second;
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

std::string ClientApp::itemIcon(const std::string& id, u32 tint)
{
    if (id.empty()) return {};
    const std::string key = tint == 0xFFFFFFFFu ? id : std::format("{}:{:08x}", id, tint);
    if (auto it = m_itemIcons.find(key); it != m_itemIcons.end() && (it->second.empty() || m_ui.image(it->second))) return it->second;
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
