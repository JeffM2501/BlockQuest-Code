// ClientApp: the online session (Stage 2). Server-authoritative movement with prediction,
// interpolated remote players, and the server-driven chunk stream. See docs/NETCODE.md.
#include "ClientApp.h"

#include "bq/core/Log.h"
#include "bq/sim/GameServer.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>

namespace bq::client
{

namespace
{

constexpr float kAvatarDrawDistance = 220.0f;

void putColor(float out[4], u32 rgba, float scale = 1.0f)
{
    out[0] = static_cast<float>((rgba >> 24) & 0xFF) / 255.0f * scale;
    out[1] = static_cast<float>((rgba >> 16) & 0xFF) / 255.0f * scale;
    out[2] = static_cast<float>((rgba >> 8) & 0xFF) / 255.0f * scale;
    out[3] = 1.0f;
}

ImU32 imColour(u32 rgba, u32 alpha) { return IM_COL32((rgba >> 24) & 0xFF, (rgba >> 16) & 0xFF, (rgba >> 8) & 0xFF, alpha); }

} // namespace

bool ClientApp::online() const { return m_online; }

void ClientApp::beginOnlineSession()
{
    const auto& w = *m_net.welcome();
    BQ_LOG_INFO("client", "online: entity {} at ({:.1f}, {:.1f}, {:.1f}), seed {}, stream radius {}, fly {}", w.entityId, w.spawnX,
        w.spawnY, w.spawnZ, w.worldSeed, w.streamRadius, w.allowFly ? "allowed" : "off");
    m_world->setNetworkMode(true);
    startWorld(w.worldSeed);
    m_player = {};
    m_player.position = {w.spawnX, w.spawnY, w.spawnZ};
    m_yaw = std::isfinite(w.spawnYaw) ? w.spawnYaw : 0.0f; // Stage 17: a new character faces the innkeeper
    m_camYawOffset = 0.0f;
    m_playerPrev = m_player;
    m_predictor.reset(m_player);
    m_remotes.clear();
    m_remotes.setTickRate(w.tickRate);
    m_wantFly = false;
    m_inputClock = -1.0;
    m_sinceSend = 0;
    m_spawned = true;
    m_online = true;
    m_flow = AppFlow::InGame;
    m_netRates = {};
    m_game.inv = Inventory{};
    m_game.haveInventory = false;
    m_game.quests = {};
    m_game.questsAt = 0.0; // until this character's log comes
    m_game.appearances.clear();
    m_game.gather.reset();
    m_game.pendingCraftAnim.clear();
    m_game.bar.reset();
    m_game.armedItem.clear();
    m_game.gate.reset();
    m_game.realm = 0;
    m_game.inDungeon = false;
    m_game.portal.reset();
    m_game.encounter.reset();
    m_params = m_baseParams;
    applyStartupChoices(); // Stage 16: a key-mode server's new character gets its class and look
    // --chat "LINE||LINE" (tests): typed for you, the first 5 s after joining, the rest 3 s apart.
    m_game.testChatAt = m_cli.has("chat") && !m_game.testChatAt ? m_frameTime + 5.0 : 0.0;
}

void ClientApp::sendTestChat(double t)
{
    if (!m_game.testChatAt || t < *m_game.testChatAt || *m_game.testChatAt <= 0.0) return;
    const std::string all = m_cli.getOr("chat", "");
    const size_t end = all.find("||", m_game.testChatPos);
    runChatLine(all.substr(m_game.testChatPos, end == std::string::npos ? end : end - m_game.testChatPos));
    m_game.testChatPos = end == std::string::npos ? 0 : end + 2;
    m_game.testChatAt = end == std::string::npos ? 0.0 : t + 3.0; // 0: all sent, and not again after a reconnect
}

// --press "SECONDS KEY;SECONDS #NODE" (tests): presses a key (by SDL's name for it) or left clicks a
// button of the game UI (by its id), as if you had, that long after the start.
void ClientApp::pressTestKeys(double t)
{
    const std::string all = m_cli.getOr("press", "");
    if (m_testPressPos < all.size()) // one a frame: the next may need what this one opens
    {
        const size_t end = std::min(all.find(';', m_testPressPos), all.size());
        const std::string step = all.substr(m_testPressPos, end - m_testPressPos);
        const size_t space = step.find(' ');
        if (t < std::atof(step.c_str())) return;
        m_testPressPos = end + 1;
        const std::string what = space == std::string::npos ? std::string() : step.substr(space + 1);
        SDL_Event ev{};
        if (!what.starts_with('#'))
        {
            const bool shift = what.starts_with("Shift+");
            ev.key.key = SDL_GetKeyFromName(what.c_str() + (shift ? 6 : 0));
            ev.key.scancode = SDL_GetScancodeFromKey(ev.key.key, nullptr);
            ev.key.mod = shift ? SDL_KMOD_LSHIFT : SDL_KMOD_NONE;
            if (ev.key.key == SDLK_UNKNOWN) BQ_LOG_WARN("client", "--press: no key '{}'", what);
            ev.key.windowID = SDL_GetWindowID(m_window);
            for (const auto type : {SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_UP})
            {
                ev.type = type;
                ev.key.down = type == SDL_EVENT_KEY_DOWN;
                SDL_PushEvent(&ev);
            }
            return;
        }
        const ui::Node* n = nullptr;
        for (const auto& name : m_ui.screenNames())
            if (ui::Node* r = !n && m_ui.visible(name) ? m_ui.screen(name) : nullptr) n = r->find(what.substr(1));
        if (!n || !n->visible)
        {
            BQ_LOG_WARN("client", "--press: '{}' isn't on the screen", what);
            return;
        }
        const float d = SDL_GetWindowPixelDensity(m_window);
        ev.button.x = (n->rect.x + n->rect.w * 0.5f) * m_ui.scale() / d;
        ev.button.y = (n->rect.y + n->rect.h * 0.5f) * m_ui.scale() / d;
        ev.button.button = SDL_BUTTON_LEFT;
        ev.button.windowID = SDL_GetWindowID(m_window);
        for (const auto type : {SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP})
        {
            ev.type = type;
            ev.button.down = type == SDL_EVENT_MOUSE_BUTTON_DOWN;
            SDL_PushEvent(&ev);
        }
    }
}

void ClientApp::endOnlineSession()
{
    BQ_LOG_INFO("client", "offline: back to local generation");
    m_online = false;
    m_showMenu = m_showHelp = false;
    m_remotes.clear();
    m_game.haveInventory = false;
    m_game.appearances.clear();
    m_params = m_baseParams;
    m_world->setNetworkMode(false);
    const glm::vec3 keep = m_player.position;
    startWorld(m_world->seed());
    spawnAt(keep.x, keep.z);
    if (m_startup.enabled)
    {
        const bool stopped = m_net.lastDisconnectReason() == net::DisconnectReason::ServerShutdown;
        if (const auto& rej = m_net.rejection())
        {
            m_startup.charStatus = std::format("Disconnected: {} ({})", rej->message, net::nameOf(rej->reason));
            m_startup.charError = true;
        }
        else
        {
            const bool byChoice = m_net.lastDisconnectReason() == net::DisconnectReason::ClientQuit;
            m_startup.charStatus = stopped ? "The server has shut down." : byChoice ? "" :
                                                                                      "Disconnected from server.";
            m_startup.charError = stopped;
        }
        m_flow = AppFlow::CharacterSelect;
        // Stage 16: left the world cleanly: back to the server's character lobby.
        if (m_startup.lobby && !m_net.rejection() && !stopped) connectLobby();
    }
    else
    {
        m_flow = AppFlow::OfflinePreview;
    }
}

void ClientApp::handleNetMessages(double now)
{
    VoxelCollision collision(*m_world, &m_content.blockRegistry);
    const bool allowFly = m_net.welcome() && m_net.welcome()->allowFly;
    for (const auto& msg : m_net.takeMessagesWithChannels())
    {
        const net::Packet& p = msg.data;
        auto type = net::peekType(p);
        if (!type) continue;
        std::optional<net::RealmChange> change;
        switch (m_game.gate.filter(msg.channel, *type, p, change))
        {
            case net::RealmGate::Verdict::Drop:
            case net::RealmGate::Verdict::Duplicate: continue;
            case net::RealmGate::Verdict::NewRealm:
                enterRealm(*change);
                continue;
            case net::RealmGate::Verdict::Process: break;
        }
        switch (*type)
        {
            case net::MessageType::Snapshot:
                if (auto s = net::decodeSnapshot(p); s && !m_game.gate.staleSnapshot(s->serverTick))
                {
                    ++m_netRates.snapshots;
                    m_lastSnapshotEntities = static_cast<u32>(s->entities.size());
                    m_game.self = s->self;
                    m_game.looting = !(s->selfFlags & net::kEntityClimbing) && (s->selfFlags & net::kEntityLooting);
                    m_game.haveSelf = true;
                    // Server-owned limits: dead / stunned / rooted can't move; dodging needs stamina.
                    m_predictor.limits.immobile = s->self.state & (net::kStateDead | net::kStateStunned);
                    m_predictor.limits.canDodge = s->self.stamina >= 25;
                    m_predictor.limits.canSprint = m_predictor.limits.canClimb = !(s->self.state & net::kStateExhausted);
                    if (m_net.welcome() && mountLookOf(m_net.welcome()->entityId)) m_predictor.limits.canClimb = false; // Stage 15: riders don't climb
                    if (m_world->columnReadyAt(s->selfPosition))
                    {
                        m_predictor.reconcile(s->selfPosition, s->selfVelocity, s->selfFlags, s->lastInputSeq, collision, m_params, allowFly, &s->self);
                    }
                    else
                    {
                        // No terrain here yet: take the server's word (nothing to replay against).
                        CharacterState st;
                        st.position = s->selfPosition;
                        st.velocity = s->selfVelocity;
                        st.onGround = s->selfFlags & net::kEntityOnGround;
                        st.flying = s->selfFlags & net::kEntityFlying;
                        m_predictor.reset(st);
                    }
                    m_remotes.applySnapshot(*s, now);
                }
                break;
            case net::MessageType::EntitySpawn:
                if (auto e = net::decodeEntitySpawn(p)) m_remotes.spawn(*e, now);
                break;
            case net::MessageType::EntityDespawn:
                if (auto e = net::decodeEntityDespawn(p))
                {
                    m_remotes.despawn(e->id);
                    m_game.statuses.erase(e->id); // a spawn sends them afresh (Stage 14)
                }
                break;
            case net::MessageType::ColumnInfo:
                if (auto c = net::decodeColumnInfo(p)) m_world->authorize(*c);
                break;
            case net::MessageType::ChunkData:
                if (auto c = net::decodeChunkData(p))
                {
                    if (auto chunk = Chunk::deserialize(c->blob)) m_world->applyChunkData(std::move(*chunk));
                    else BQ_LOG_WARN("client", "bad ChunkData ({} bytes)", c->blob.size());
                }
                break;
            case net::MessageType::ColumnUnload:
                if (auto u = net::decodeColumnUnload(p))
                    for (const auto& [x, z] : u->columns) m_world->revoke({x, z});
                break;
            case net::MessageType::ServerCorrection:
                if (auto c = net::decodeServerCorrection(p))
                {
                    BQ_LOG_INFO("client", "server correction to ({:.1f}, {:.1f}, {:.1f})", c->position.x, c->position.y, c->position.z);
                    m_predictor.correct(c->position, c->inputSeq);
                }
                break;
            default: handleGameplayMessage(*type, p); break;
        }
    }
}

void ClientApp::updateOnlinePlayer(float dt, double now)
{
    updateAutoCast(now);
    VoxelCollision collision(*m_world, &m_content.blockRegistry);
    const bool allowFly = m_net.welcome() && m_net.welcome()->allowFly;

    net::InputCommand cmd;
    const MoveKeys k = readMoveKeys(dt); // may turn the character (A/D), so read before the yaw
    cmd.yaw = net::quantizeYaw16(m_yaw);
    cmd.moveY = static_cast<i8>(k.fwd * 127.0f);
    cmd.moveX = static_cast<i8>(k.side * 127.0f);
    if (k.jump) cmd.buttons |= net::kButtonJump | net::kButtonFlyUp;
    if (k.flyDown) cmd.buttons |= net::kButtonFlyDown; // C opens crafting (Stage 3)
    if (k.sprint) cmd.buttons |= net::kButtonSprint;
    if (k.block) cmd.buttons |= net::kButtonBlock;
    if (m_wantFly && allowFly) cmd.buttons |= net::kButtonFly;

    // 60 Hz commands: predicted locally right away, sent in 20 Hz batches (at once when a key changes) with the previous few
    // repeated (an unreliable packet can be lost without losing input).
    if (m_inputClock < 0.0) m_inputClock = now;
    int produced = 0;
    while (now - m_inputClock >= sim::kInputStep && produced < 6)
    {
        m_inputClock += sim::kInputStep;
        ++produced;
        if (!m_world->columnReadyAt(m_predictor.state().position)) continue; // hold until our terrain exists
        m_playerPrev = m_player;
        const CharacterState before = m_predictor.state();
        net::InputCommand c = cmd;
        if (m_game.dodgeQueued)
        { // exactly one command carries the dodge
            c.buttons |= net::kButtonDodge;
            m_game.dodgeQueued = false;
        }
        m_predictor.addCommand(c, collision, m_params, allowFly);
        noteStep(before, m_predictor.state());
        const bool due = net::inputDue(++m_sinceSend, m_lastInput, c);
        m_lastInput = c;
        if (due)
        {
            m_net.send(net::Channel::State, net::encode(m_predictor.batch()), false);
            m_sinceSend = 0;
        }
    }
    if (now - m_inputClock > 0.5) m_inputClock = now;
    m_predictor.decay(dt);
    m_player = m_predictor.state();

    for (const auto& cc : m_world->takeChunkRequests()) m_net.send(net::Channel::Stream, net::encode(net::ChunkRequest{cc.x, cc.y, cc.z}));

    // Traffic rates, once per second.
    if (now - m_netRates.since >= 1.0)
    {
        const double span = now - m_netRates.since;
        const u64 in = m_net.wireBytesReceived() + 28 * m_net.datagramsReceived();
        const u64 out = m_net.wireBytesSent() + 28 * m_net.datagramsSent();
        if (m_netRates.since > 0.0)
        {
            m_netRates.inKBps = static_cast<float>(static_cast<double>(in - m_netRates.lastIn) / 1024.0 / span);
            m_netRates.outKBps = static_cast<float>(static_cast<double>(out - m_netRates.lastOut) / 1024.0 / span);
            m_netRates.snapshotRate = static_cast<float>(static_cast<double>(m_netRates.snapshots) / span);
        }
        m_netRates.lastIn = in;
        m_netRates.lastOut = out;
        m_netRates.snapshots = 0;
        m_netRates.since = now;
    }
}

void ClientApp::buildAvatars(FrameView& view, double now)
{
    m_modelDraw.clear();
    view.models = &m_modelDraw;
    m_playersDrawn = 0; // other players drawn this frame, as models or boxes (the observer bench reads it)
    static const std::vector<std::string> kDefaultClips;
    const std::string& playerModel = m_content.config.playerModel;
    auto world = [](const glm::vec3& pos, float yaw, float scale)
    {
        glm::mat4 m = glm::translate(glm::mat4(1.0f), pos) * glm::rotate(glm::mat4(1.0f), -yaw, glm::vec3(0.0f, 1.0f, 0.0f));
        return scale != 1.0f ? glm::scale(m, glm::vec3(scale)) : m;
    };
    // Stage 15: a rider's mount, drawn under their feet; returns how high they sit (0 = on foot).
    static const std::vector<std::string> kMountClips{"wolf"}; // the town horse's clips
    auto drawMount = [&](net::NetId id, const glm::vec3& feet, float yaw, float distance, u32 tint) -> float
    {
        const MountLook* m = mountLookOf(id);
        if (!m) return 0.0f;
        if (EntityAnim* ma = entityAnim(kMountAnimKey | id, m->model, kMountClips))
        {
            animate(*ma, id, feet, 0, 1, 0.4f, now, distance);
            auto slots = ma->anim.model()->slotColors;
            slots[static_cast<size_t>(model::MaterialSlot::Skin)] = m->color | 0xFFu;
            appendModelAvatar(*ma, world(feet, yaw, m->scale), slots, nullptr, tint, {}, nullptr);
        }
        return m->saddle * m->scale;
    };
    auto playerSlots = [](const model::Model& m, u32 color, const model::CharacterLook* look = nullptr)
    {
        auto slots = m.slotColors;
        if (look)
        {
            slots[static_cast<size_t>(model::MaterialSlot::Skin)] = look->skinColor | 0xFFu;
            slots[static_cast<size_t>(model::MaterialSlot::Primary)] = look->primaryColor | 0xFFu;
            slots[static_cast<size_t>(model::MaterialSlot::Accent)] = look->secondaryColor | 0xFFu;
        }
        else
            slots[static_cast<size_t>(model::MaterialSlot::Primary)] = color | 0xFFu;
        return slots;
    };
    // Where effects attach to an entity this frame (docs/VFX.md): feet, height and the hand sockets.
    auto anchorModel = [&](net::NetId id, EntityAnim& ea, const glm::mat4& m, const glm::vec3& feet, float yaw, float height)
    {
        const model::Model& body = *ea.anim.model();
        glm::vec3 hands[2];
        const glm::vec3* found[2] = {nullptr, nullptr};
        const char* names[2] = {"hand_r", "hand_l"};
        for (int i = 0; i < 2; ++i)
            if (const model::Socket* s = body.findSocket(names[i]))
            {
                hands[i] = glm::vec3((m * model::socketMatrix(*s, ea.anim.matrices()))[3]);
                found[i] = &hands[i];
            }
        noteVfxAnchor(id, feet, yaw, height, found[0], found[1]);
    };
    // One avatar: body, head, facing nub, then gear boxes. False when the instance budget is full.
    auto avatar = [&](const glm::vec3& pos, float yaw, u32 color, const net::EntityAppearance* look)
    {
        size_t gearBoxes = 0;
        if (look)
            for (const auto& slot : look->slots)
                for (const auto& part : slot.parts)
                    if (const PartDef* pd = m_content.items.partByHash(part.part)) gearBoxes += pd->visuals.size();
        if (view.avatars.size() + 3 + gearBoxes > kMaxAvatarInstances) return false;
        auto part = [&](glm::vec3 offset, glm::vec3 size, float shade)
        {
            AvatarInstance a{};
            a.posYaw[0] = pos.x;
            a.posYaw[1] = pos.y;
            a.posYaw[2] = pos.z;
            a.posYaw[3] = yaw;
            a.offset[0] = offset.x;
            a.offset[1] = offset.y;
            a.offset[2] = offset.z;
            a.size[0] = size.x;
            a.size[1] = size.y;
            a.size[2] = size.z;
            putColor(a.color, color, shade);
            view.avatars.push_back(a);
        };
        part({0.0f, 0.7f, 0.0f}, {0.6f, 1.4f, 0.42f}, 1.0f);    // body
        part({0.0f, 1.62f, 0.0f}, {0.44f, 0.44f, 0.44f}, 1.15f); // head
        part({0.0f, 1.58f, -0.27f}, {0.14f, 0.1f, 0.1f}, 0.35f); // facing nub (north = forward)
        if (look) appendGearBoxes(view.avatars, pos, yaw, *look);
        return true;
    };

    // Our own body, in third person only, at the smoothed position the camera follows. Hidden while
    // the camera is at the head (pressed in by a wall, or just leaving first person), where it
    // would fill the view from inside. First person draws nothing of the player unless
    // --first-person-arms brings back the Stage 7 arms.
    constexpr float kHideSelfWithin = 0.6f; // metres from the eye
    ++m_compositeFrame;
    m_compositeBudget = 16;
    const bool drawSelf = m_thirdPerson && m_camCurrent >= kHideSelfWithin;
    if (!m_cameraOverride && m_spawned && (drawSelf || (!m_thirdPerson && m_firstPersonArms)))
    {
        const net::NetId me = m_online && m_net.welcome() ? m_net.welcome()->entityId : 0;
        const net::EntityAppearance* look = nullptr;
        if (me)
            if (auto it = m_game.appearances.find(me); it != m_game.appearances.end()) look = &it->second;
        const model::CharacterLook* selfLook = (look && look->look) ? &*look->look : (m_localLook ? &*m_localLook : nullptr);
        const std::string selfModel = (selfLook && !m_content.appearance.empty()) ?
            m_content.appearance.resolveBodyModel(*selfLook, playerModel) :
            playerModel;
        const glm::vec3 feet = eyePosition() - glm::vec3(0.0f, m_params.eyeHeight, 0.0f);
        const u32 color = sim::playerColorFor(m_playerName);
        if (EntityAnim* ea = entityAnim(0, selfModel, kDefaultClips))
        {
            const bool riding = me && mountLookOf(me);
            updateSelfGatherAnim(*ea);
            seatRider(*ea, riding);
            animate(*ea, me, feet, m_online ? m_game.self.state : 0, m_player.onGround ? 1 : 0, 0.4f, now, 0.0f, m_player.climbing, m_player.climbDir,
                riding, m_online && m_game.looting);
            const float bodyYaw = m_player.climbing ? ea->climbYaw : m_yaw; // climbers face the wall (smoothly around corners)
            if (drawSelf)
            {
                const u32 tint = isHiddenEntity(me) ? kHiddenTint : 0xFFFFFFFFu;
                const glm::vec3 seat = feet + glm::vec3(0.0f, riding ? drawMount(me, feet, bodyYaw, 0.0f, tint) : 0.0f, 0.0f);
                appendModelAvatar(*ea, world(seat, bodyYaw, 1.0f), playerSlots(*ea->anim.model(), color, selfLook), look, tint, {}, selfLook);
                anchorModel(me, *ea, world(seat, bodyYaw, 1.0f), seat, bodyYaw, 1.8f);
                if (look) appendGearBoxes(view.avatars, seat, bodyYaw, *look, false);
            }
            else
                appendFirstPerson(view);
        }
        else if (drawSelf)
            avatar(feet, m_yaw, color, look);
    }

    if (m_online) addCombatAvatars(view, now);
    if (m_online) addFishingAvatars(view, now);
    if (!m_online && m_remotes.entities().empty()) return;
    m_remotes.update(now);
    for (const auto& [id, e] : m_remotes.entities())
    {
        const auto& s = e.current;
        const float distance = glm::length(s.position - view.cameraPos);
        if (distance > kAvatarDrawDistance) continue;
        const auto flash = m_game.hitFlash.find(id);
        const bool hitNow = !calm() && flash != m_game.hitFlash.end() && m_frameTime - flash->second < 0.15;
        if (e.kind == net::EntityKind::Creature)
        {
            // Creatures with a model: animated, red while winding up a swing (Stage 7).
            const CreatureDef* cdef = m_content.combat.creatureByHash(e.archetype);
            std::optional<model::CharacterLook> mobLook;
            if (cdef && !cdef->appearance.empty() && !m_content.appearance.empty())
                mobLook = m_content.appearance.resolveRule(cdef->appearance, e.appearanceSeed ? e.appearanceSeed : static_cast<u32>(id));
            const std::string mobModelId = !cdef ? std::string() :
                mobLook                          ? m_content.appearance.resolveBodyModel(*mobLook, cdef->model) :
                                                   cdef->model;
            if (EntityAnim* ea = cdef ? entityAnim(id, mobModelId, cdef->clips) : nullptr)
            {
                animate(*ea, id, s.position, e.state, -1, static_cast<float>(cdef->windup), now, distance);
                const u32 tint = hitNow ? 0xFF6050FFu : (e.state & net::kStateWindup) ? 0xFF9080FFu :
                                                                                        0xFFFFFFFFu;
                const size_t first = m_modelDraw.draws.size();
                auto mobSlots = ea->anim.model()->slotColors;
                if (mobLook)
                {
                    mobSlots[static_cast<size_t>(model::MaterialSlot::Skin)] = mobLook->skinColor | 0xFFu;
                    mobSlots[static_cast<size_t>(model::MaterialSlot::Primary)] = mobLook->primaryColor | 0xFFu;
                    mobSlots[static_cast<size_t>(model::MaterialSlot::Accent)] = mobLook->secondaryColor | 0xFFu;
                }
                if (!appendModelAvatar(*ea, world(s.position, s.yaw, static_cast<float>(cdef->scale)), mobSlots, nullptr, tint, {},
                        mobLook ? &*mobLook : nullptr))
                    break;
                anchorModel(id, *ea, world(s.position, s.yaw, static_cast<float>(cdef->scale)), s.position, s.yaw,
                    cdef->size.y * static_cast<float>(cdef->scale));
                if (id == m_game.hoverMob) // under the cursor: glows (docs/GAME_UI.md)
                    for (size_t k = first; k < m_modelDraw.draws.size(); ++k) m_modelDraw.draws[k].inst.texFlags |= model::kTexFlagHighlight;
                continue;
            }
            // Creatures: one box their size, a head and a facing nub. Red while winding up a swing,
            // dark and flattened when dead.
            const glm::vec3 sz = cdef ? cdef->size : glm::vec3(0.8f, 1.9f, 0.8f);
            if (view.avatars.size() + 3 > kMaxAvatarInstances) break;
            noteVfxAnchor(id, s.position, s.yaw, sz.y);
            const bool dead = e.state & net::kStateDead;
            const bool windup = e.state & net::kStateWindup;
            const u32 color = hitNow ? 0xFF6050FF : windup ? 0xD8402CFF :
                                                             e.color;
            auto box = [&](glm::vec3 offset, glm::vec3 size, float shade)
            {
                AvatarInstance a{};
                a.posYaw[0] = s.position.x;
                a.posYaw[1] = s.position.y;
                a.posYaw[2] = s.position.z;
                a.posYaw[3] = s.yaw;
                a.offset[0] = offset.x;
                a.offset[1] = offset.y;
                a.offset[2] = offset.z;
                a.size[0] = size.x;
                a.size[1] = size.y;
                a.size[2] = size.z;
                putColor(a.color, color, dead ? shade * 0.35f : shade);
                if (id == m_game.hoverMob) a.color[3] = 2.0f; // under the cursor: glows
                view.avatars.push_back(a);
            };
            if (dead)
            {
                box({0.0f, 0.2f, 0.0f}, {sz.x, 0.4f, sz.y * 0.8f}, 1.0f);
            }
            else
            {
                const float bodyH = sz.y * 0.78f, headH = sz.y - bodyH;
                box({0.0f, bodyH * 0.5f, 0.0f}, {sz.x, bodyH, sz.z * 0.8f}, 1.0f);
                box({0.0f, bodyH + headH * 0.5f, 0.0f}, {sz.x * 0.6f, headH, sz.z * 0.6f}, 1.15f);
                box({0.0f, bodyH + headH * 0.5f, -sz.z * 0.32f}, {0.16f, 0.1f, 0.1f}, 0.3f);
            }
            continue;
        }
        const auto look = m_game.appearances.find(id);
        const net::EntityAppearance* lookPtr = look != m_game.appearances.end() ? &look->second : nullptr;
        std::optional<model::CharacterLook> remoteLook;
        if (lookPtr && lookPtr->look) remoteLook = lookPtr->look;
        else if (!m_content.appearance.empty()) remoteLook = m_content.appearance.randomLook("humanoid", model::hashAppearanceId(e.name));
        const std::string remoteModel = (remoteLook && !m_content.appearance.empty()) ?
            m_content.appearance.resolveBodyModel(*remoteLook, playerModel) :
            playerModel;
        if (EntityAnim* ea = entityAnim(id, remoteModel, kDefaultClips))
        {
            const bool climbing = s.flags & net::kEntityClimbing;
            const u8 climbDir = static_cast<u8>((s.flags & net::kEntityClimbDirMask) >> net::kEntityClimbDirShift);
            const int onGround = (s.flags & (net::kEntityOnGround | net::kEntityFlying)) || climbing ? 1 : 0;
            const bool riding = mountLookOf(id) != nullptr; // Stage 15
            seatRider(*ea, riding);
            animate(*ea, id, s.position, e.state, onGround, 0.4f, now, distance, climbing, climbDir, riding,
                !climbing && (s.flags & net::kEntityLooting));
            // Climbers face their wall, smoothly turning around corners.
            const float bodyYaw = climbing ? ea->climbYaw : s.yaw;
            const u32 tint = (hitNow ? 0xFF6050FFu : 0xFFFFFFFFu) & (isHiddenEntity(id) ? kHiddenTint : 0xFFFFFFFFu);
            const glm::vec3 seat = s.position + glm::vec3(0.0f, riding ? drawMount(id, s.position, bodyYaw, distance, tint) : 0.0f, 0.0f);
            if (!appendModelAvatar(*ea, world(seat, bodyYaw, 1.0f), playerSlots(*ea->anim.model(), e.color, remoteLook ? &*remoteLook : nullptr),
                    lookPtr, tint, {}, remoteLook ? &*remoteLook : nullptr))
                break;
            anchorModel(id, *ea, world(seat, bodyYaw, 1.0f), seat, bodyYaw, 1.8f);
            if (lookPtr) appendGearBoxes(view.avatars, seat, bodyYaw, *lookPtr, false);
            ++m_playersDrawn;
            continue;
        }
        if (!avatar(s.position, s.yaw, hitNow ? 0xFF6050FF : e.color, lookPtr)) break;
        noteVfxAnchor(id, s.position, s.yaw, 1.8f);
        ++m_playersDrawn;
    }

    // Forget the animation of entities that left (our own body, key 0, stays).
    if (now - m_lastAnimTime > 2.0)
    {
        m_lastAnimTime = now;
        std::erase_if(m_entityAnims, [&](const auto& kv)
        { return kv.first != 0 && now - kv.second.seen > 3.0; });
    }
}

// Avatar attach points in entity space (feet at the origin, facing -Z, +X = right hand side).
// Part visual boxes (data/items/parts.json) are offset from these. Stage 7 replaces the boxes with
// models driven by the same appearance data.
static glm::vec3 attachPoint(const std::string& name)
{
    if (name == "head") return {0.0f, 1.62f, 0.0f};
    if (name == "neck") return {0.0f, 1.38f, -0.05f};
    if (name == "chest") return {0.0f, 1.05f, 0.0f};
    if (name == "legs") return {0.0f, 0.42f, 0.0f};
    if (name == "feet") return {0.0f, 0.08f, 0.0f};
    if (name == "hand_r") return {0.38f, 0.72f, -0.14f};
    if (name == "hand_l") return {-0.38f, 0.72f, -0.14f};
    if (name == "finger") return {0.4f, 0.64f, -0.14f};
    if (name == "back") return {0.0f, 1.0f, 0.26f};
    return {0.0f, 1.0f, 0.0f};
}

void ClientApp::appendGearBoxes(std::vector<AvatarInstance>& out, const glm::vec3& pos, float yaw, const net::EntityAppearance& look, bool modeledToo) const
{
    const ItemDatabase& db = m_content.items;
    for (const auto& slot : look.slots)
    {
        const float upgradeGlow = 1.0f + 0.05f * static_cast<float>(slot.upgrade);
        for (const auto& part : slot.parts)
        {
            const PartDef* pd = db.partByHash(part.part);
            const MaterialDef* m = db.materialByHash(part.material);
            if (!pd || !m) continue;
            if (!modeledToo && pd->hasAnyModel()) continue; // drawn on its socket instead
            for (const auto& box : pd->visuals)
            {
                if (out.size() >= kMaxAvatarInstances) return;
                const glm::vec3 o = attachPoint(box.attach) + box.offset;
                AvatarInstance a{};
                a.posYaw[0] = pos.x;
                a.posYaw[1] = pos.y;
                a.posYaw[2] = pos.z;
                a.posYaw[3] = yaw;
                a.offset[0] = o.x;
                a.offset[1] = o.y;
                a.offset[2] = o.z;
                a.size[0] = box.size.x;
                a.size[1] = box.size.y;
                a.size[2] = box.size.z;
                putColor(a.color, m->color, static_cast<float>(box.shade) * upgradeGlow);
                out.push_back(a);
            }
        }
    }
}

void ClientApp::addPlayerLights(std::vector<GpuPointLight>& lights, const glm::vec3& eye) const
{
    if (m_game.appearances.empty()) return;
    struct Cand { float d2; GpuPointLight light; };
    std::vector<Cand> cands;
    auto add = [&](const glm::vec3& feet, const net::EntityAppearance& a)
    {
        if (!a.light || a.lightRadius <= 0.0f) return;
        const glm::vec3 p = feet + glm::vec3(0.0f, 1.3f, 0.0f);
        const glm::vec3 d = p - eye;
        if (glm::dot(d, d) > 96.0f * 96.0f) return;
        GpuPointLight g{};
        g.posRadius[0] = p.x;
        g.posRadius[1] = p.y;
        g.posRadius[2] = p.z;
        g.posRadius[3] = std::min(a.lightRadius * 1.6f, 24.0f);
        g.colorIntensity[0] = static_cast<float>((a.light >> 24) & 0xFF) / 255.0f;
        g.colorIntensity[1] = static_cast<float>((a.light >> 16) & 0xFF) / 255.0f;
        g.colorIntensity[2] = static_cast<float>((a.light >> 8) & 0xFF) / 255.0f;
        g.colorIntensity[3] = 1.6f;
        cands.push_back({glm::dot(d, d), g});
    };
    for (const auto& [id, e] : m_remotes.entities())
        if (auto it = m_game.appearances.find(id); it != m_game.appearances.end()) add(e.current.position, it->second);
    if (m_online && m_net.welcome())
        if (auto it = m_game.appearances.find(m_net.welcome()->entityId); it != m_game.appearances.end()) add(m_player.position, it->second);
    if (cands.empty()) return;
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b)
    {
        return a.d2 < b.d2;
    });
    // Player glows go first (they move, so they matter more than distant torches); the farthest
    // block lights make room.
    std::vector<GpuPointLight> merged;
    for (const auto& c : cands) merged.push_back(c.light);
    for (const auto& l : lights) merged.push_back(l);
    if (merged.size() > kMaxPointLights) merged.resize(kMaxPointLights);
    lights = std::move(merged);
}

void ClientApp::drawNameTags(const FrameView& view)
{
    if (m_remotes.entities().empty()) return;
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    ImDrawList* marks = m_marks.list();
    // Quest marks over NPCs (docs/QUESTS.md): '!' has a quest for you, '?' take one back there.
    // World marks: a wall or hill in front of the NPC hides its mark (docs/GAME_UI.md).
    for (const auto& [id, e] : m_remotes.entities())
    {
        if (e.kind != net::EntityKind::Creature) continue;
        const CreatureDef* def = m_content.combat.creatureByHash(e.archetype);
        if (!def || !def->npc) continue;
        const char mark = questMark(def->id);
        if (!mark) continue;
        const glm::vec3 p = e.current.position + glm::vec3(0.0f, def->size.y + 0.95f, 0.0f);
        const float d = glm::length(p - view.cameraPos);
        if (d > 64.0f) continue;
        // Pulled half a metre towards the camera: a ceiling or awning just over the NPC's head
        // doesn't swallow the mark, anything really in front still hides it.
        const auto at0 = WorldMarks::project(view.viewProj, view.cameraPos, p, size, 0.5f);
        if (!at0) continue;
        const float x = at0->pos.x, y = at0->pos.y;
        const float px = std::clamp(34.0f - d * 0.3f, 18.0f, 34.0f);
        const char text[2] = {mark, 0};
        ImFont* font = ImGui::GetFont();
        const ImVec2 ts = font->CalcTextSizeA(px, FLT_MAX, 0.0f, text);
        const ImVec2 at{x - ts.x * 0.5f, y - ts.y};
        for (const ImVec2 o : {ImVec2(-2, 0), ImVec2(2, 0), ImVec2(0, -2), ImVec2(0, 2)})
            marks->AddText(font, px, {at.x + o.x, at.y + o.y}, IM_COL32(40, 25, 0, 220), text);
        marks->AddText(font, px, at, IM_COL32(255, 214, 60, 255), text);
        m_marks.fill(at0->depth);
    }
    struct Tag { float d; ImVec2 pos; const std::string* name; const sim::RemoteEntity* e; };
    std::vector<Tag> tags;
    for (const auto& [id, e] : m_remotes.entities())
    {
        float top = 2.15f;
        if (e.kind == net::EntityKind::Creature)
            if (const CreatureDef* def = m_content.combat.creatureByHash(e.archetype)) top = def->size.y + 0.35f;
        const glm::vec3 p = e.current.position + glm::vec3(0.0f, top, 0.0f);
        const float d = glm::length(p - view.cameraPos);
        if (d > 48.0f) continue;
        // Creatures and townsfolk at full health show no nameplate unless under the crosshair or targeted
        // (Stage 15: rares always do).
        const CreatureDef* cdef = e.kind == net::EntityKind::Creature ? m_content.combat.creatureByHash(e.archetype) : nullptr;
        if (e.kind == net::EntityKind::Creature && !(cdef && cdef->rare) && e.health >= 255 && !(e.state & net::kStateDead) && id != m_game.softTarget &&
            id != m_game.currentTarget)
            continue;
        const glm::vec4 clip = view.viewProj * glm::vec4(p, 1.0f);
        if (clip.w <= 0.1f) continue;
        const float x = (clip.x / clip.w * 0.5f + 0.5f) * size.x;
        const float y = (1.0f - (clip.y / clip.w * 0.5f + 0.5f)) * size.y;
        if (x < 0 || y < 0 || x > size.x || y > size.y) continue;
        tags.push_back({d, {x, y}, &e.name, &e});
    }
    // Nearest first (drawn last, on top) - except the current target, which always goes on top.
    const net::NetId focus = m_game.currentTarget;
    std::sort(tags.begin(), tags.end(), [focus](const Tag& a, const Tag& b)
    {
        const bool af = a.e->id == focus, bf = b.e->id == focus;
        return af != bf ? af : a.d < b.d;
    });
    if (tags.size() > 32) tags.resize(32);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    for (auto it = tags.rbegin(); it != tags.rend(); ++it)
    { // far first, near on top
        const sim::RemoteEntity& e = *it->e;
        const bool creature = e.kind == net::EntityKind::Creature;
        const CreatureDef* cdef = creature ? m_content.combat.creatureByHash(e.archetype) : nullptr;
        const bool rare = cdef && cdef->rare; // Stage 15: a gold name and "Rare"
        std::string label = creature ? *it->name + "  (" + std::to_string(e.level) + (rare ? ", Rare)" : ")") : *it->name;
        std::string title; // Stage 15: the title they wear, on a line under the name
        if (!creature) // Stage 12: a player's company tag before their name
            if (auto a = m_game.appearances.find(e.id); a != m_game.appearances.end())
            {
                if (!a->second.tag.empty()) label = "<" + a->second.tag + "> " + label;
                if (a->second.gm) label = "[GM] " + label; // Stage 16
                title = a->second.title;
            }
        const ImVec2 nameSize = ImGui::CalcTextSize(label.c_str());
        const ImVec2 titleSize = title.empty() ? ImVec2{0.0f, 0.0f} : ImGui::CalcTextSize(title.c_str());
        const ImVec2 ts{std::max(nameSize.x, titleSize.x), nameSize.y + titleSize.y};
        // Health bar under the name: always for creatures, for players once they're hurt.
        const bool bar = creature || e.health < 255;
        const float bw = std::max(ts.x, 70.0f), bh = 5.0f;
        const ImVec2 a{it->pos.x - ts.x * 0.5f - 4.0f, it->pos.y - ts.y - 2.0f - (bar ? bh + 3.0f : 0.0f)};
        dl->AddRectFilled(a, {a.x + ts.x + 8.0f, a.y + ts.y + 4.0f}, IM_COL32(0, 0, 0, 140), 3.0f);
        // The current target's nameplate is framed (red enemy, green ally); hover gets a thin yellow one.
        if (e.id == m_game.currentTarget)
            dl->AddRect({a.x - 2.0f, a.y - 2.0f}, {a.x + ts.x + 10.0f, a.y + ts.y + 6.0f + (bar ? bh + 5.0f : 0.0f)},
                imColour(creature ? teamColour(true, 0xFF4632FF) : teamColour(false, 0x50E66EFF), 240), 3.0f, 0, 2.0f);
        else if (e.id == m_game.softTarget)
            dl->AddRect({a.x - 1.0f, a.y - 1.0f}, {a.x + ts.x + 9.0f, a.y + ts.y + 5.0f + (bar ? bh + 5.0f : 0.0f)}, IM_COL32(255, 220, 90, 180), 3.0f);
        const ImU32 nameCol = e.state & net::kStateDead ? IM_COL32(150, 150, 150, 220) : rare ? IM_COL32(255, 205, 60, 255) :
            creature                                                                          ? IM_COL32(255, 190, 150, 240) :
                                                                                                IM_COL32(255, 255, 255, 230);
        dl->AddText({a.x + 4.0f + (ts.x - nameSize.x) * 0.5f, a.y + 2.0f}, nameCol, label.c_str());
        if (!title.empty()) dl->AddText({a.x + 4.0f + (ts.x - titleSize.x) * 0.5f, a.y + 2.0f + nameSize.y}, IM_COL32(225, 200, 120, 230), title.c_str());
        if (bar)
        {
            const ImVec2 b0{it->pos.x - bw * 0.5f, a.y + ts.y + 5.0f};
            const float frac = static_cast<float>(e.health) / 255.0f;
            dl->AddRectFilled(b0, {b0.x + bw, b0.y + bh}, IM_COL32(20, 20, 20, 200), 2.0f);
            dl->AddRectFilled(b0, {b0.x + bw * frac, b0.y + bh}, imColour(creature ? teamColour(true, 0xD23C32FF) : teamColour(false, 0x50C85AFF), 230), 2.0f);
        }
    }
}

void ClientApp::drawNetworkPanel()
{
    if (!m_online) return;
    ImGui::SeparatorText("Network (server-authoritative)");
    const auto& ps = m_predictor.stats();
    const auto& vs = m_world->verifyStats();
    ImGui::Text("RTT %u ms | snapshots %.0f/s | down %.1f KB/s, up %.1f KB/s", m_net.roundTripMs(), m_netRates.snapshotRate,
        m_netRates.inKBps, m_netRates.outKBps);
    ImGui::Text("Entities in view: %zu (last snapshot updated %u) | players drawn %u", m_remotes.entities().size(),
        m_lastSnapshotEntities, m_playersDrawn);
    ImGui::Text("Prediction: %zu unacked inputs, %llu corrections, %llu snaps, last error %.3f m (max %.2f)", m_predictor.pending(),
        static_cast<unsigned long long>(ps.corrections), static_cast<unsigned long long>(ps.snaps), ps.lastError, ps.maxError);
    ImGui::Text("Chunk stream: %llu columns announced, %llu verified by hash, %llu mismatched, %llu chunks downloaded",
        static_cast<unsigned long long>(vs.announced), static_cast<unsigned long long>(vs.verified),
        static_cast<unsigned long long>(vs.mismatched), static_cast<unsigned long long>(vs.downloaded));
}

} // namespace bq::client
