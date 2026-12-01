// ClientApp: the online session (Stage 2). Server-authoritative movement with prediction,
// interpolated remote players, and the server-driven chunk stream. See docs/NETCODE.md.
#include "ClientApp.h"

#include "bq/core/Log.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <glm/geometric.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>

namespace bq::client {

namespace {

constexpr float kAvatarDrawDistance = 220.0f;

void putColor(float out[4], u32 rgba, float scale = 1.0f) {
    out[0] = static_cast<float>((rgba >> 24) & 0xFF) / 255.0f * scale;
    out[1] = static_cast<float>((rgba >> 16) & 0xFF) / 255.0f * scale;
    out[2] = static_cast<float>((rgba >> 8) & 0xFF) / 255.0f * scale;
    out[3] = 1.0f;
}

} // namespace

bool ClientApp::online() const { return m_online; }

void ClientApp::beginOnlineSession() {
    const auto& w = *m_net.welcome();
    BQ_LOG_INFO("client", "online: entity {} at ({:.1f}, {:.1f}, {:.1f}), seed {}, stream radius {}, fly {}", w.entityId, w.spawnX,
                w.spawnY, w.spawnZ, w.worldSeed, w.streamRadius, w.allowFly ? "allowed" : "off");
    m_world->setNetworkMode(true);
    startWorld(w.worldSeed);
    m_player = {};
    m_player.position = {w.spawnX, w.spawnY, w.spawnZ};
    m_playerPrev = m_player;
    m_predictor.reset(m_player);
    m_remotes.clear();
    m_remotes.setTickRate(w.tickRate);
    m_wantFly = false;
    m_inputClock = -1.0;
    m_sinceSend = 0;
    m_spawned = true;
    m_online = true;
    m_netRates = {};
}

void ClientApp::endOnlineSession() {
    BQ_LOG_INFO("client", "offline: back to local generation");
    m_online = false;
    m_remotes.clear();
    m_world->setNetworkMode(false);
    const glm::vec3 keep = m_player.position;
    startWorld(m_world->seed());
    spawnAt(keep.x, keep.z);
}

void ClientApp::handleNetMessages(double now) {
    VoxelCollision collision(*m_world, &m_content.blockRegistry);
    const bool allowFly = m_net.welcome() && m_net.welcome()->allowFly;
    for (const auto& p : m_net.takeMessages()) {
        auto type = net::peekType(p);
        if (!type) continue;
        switch (*type) {
            case net::MessageType::Snapshot:
                if (auto s = net::decodeSnapshot(p)) {
                    ++m_netRates.snapshots;
                    m_lastSnapshotEntities = static_cast<u32>(s->entities.size());
                    if (m_world->columnReadyAt(s->selfPosition)) {
                        m_predictor.reconcile(s->selfPosition, s->selfVelocity, s->selfFlags, s->lastInputSeq, collision, m_params, allowFly);
                    } else {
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
                if (auto e = net::decodeEntityDespawn(p)) m_remotes.despawn(e->id);
                break;
            case net::MessageType::ColumnInfo:
                if (auto c = net::decodeColumnInfo(p)) m_world->authorize(*c);
                break;
            case net::MessageType::ChunkData:
                if (auto c = net::decodeChunkData(p)) {
                    if (auto chunk = Chunk::deserialize(c->blob)) m_world->applyChunkData(std::move(*chunk));
                    else BQ_LOG_WARN("client", "bad ChunkData ({} bytes)", c->blob.size());
                }
                break;
            case net::MessageType::ColumnUnload:
                if (auto u = net::decodeColumnUnload(p))
                    for (const auto& [x, z] : u->columns) m_world->revoke({x, z});
                break;
            case net::MessageType::ServerCorrection:
                if (auto c = net::decodeServerCorrection(p)) {
                    BQ_LOG_INFO("client", "server correction to ({:.1f}, {:.1f}, {:.1f})", c->position.x, c->position.y, c->position.z);
                    m_predictor.correct(c->position, c->inputSeq);
                }
                break;
            default: break;
        }
    }
}

void ClientApp::updateOnlinePlayer(float dt, double now) {
    VoxelCollision collision(*m_world, &m_content.blockRegistry);
    const bool allowFly = m_net.welcome() && m_net.welcome()->allowFly;

    net::InputCommand cmd;
    cmd.yaw = net::quantizeYaw16(m_yaw);
    const bool* keys = SDL_GetKeyboardState(nullptr);
    if (m_mouseCaptured && !m_bench.active) {
        const int fwd = (keys[SDL_SCANCODE_W] ? 1 : 0) - (keys[SDL_SCANCODE_S] ? 1 : 0);
        const int side = (keys[SDL_SCANCODE_D] ? 1 : 0) - (keys[SDL_SCANCODE_A] ? 1 : 0);
        cmd.moveY = static_cast<i8>(fwd * 127);
        cmd.moveX = static_cast<i8>(side * 127);
        if (keys[SDL_SCANCODE_SPACE]) cmd.buttons |= net::kButtonJump | net::kButtonFlyUp;
        if (keys[SDL_SCANCODE_LCTRL] || keys[SDL_SCANCODE_C]) cmd.buttons |= net::kButtonFlyDown;
        if (keys[SDL_SCANCODE_LSHIFT]) cmd.buttons |= net::kButtonSprint;
    }
    if (m_wantFly && allowFly) cmd.buttons |= net::kButtonFly;

    // 60 Hz commands: predicted locally right away, sent in 30 Hz batches with the previous few
    // repeated (an unreliable packet can be lost without losing input).
    if (m_inputClock < 0.0) m_inputClock = now;
    int produced = 0;
    while (now - m_inputClock >= sim::kInputStep && produced < 6) {
        m_inputClock += sim::kInputStep;
        ++produced;
        if (!m_world->columnReadyAt(m_predictor.state().position)) continue; // hold until our terrain exists
        m_playerPrev = m_player;
        m_predictor.addCommand(cmd, collision, m_params, allowFly);
        if (++m_sinceSend >= 2) {
            m_net.send(net::Channel::State, net::encode(m_predictor.batch(6)), false);
            m_sinceSend = 0;
        }
    }
    if (now - m_inputClock > 0.5) m_inputClock = now;
    m_predictor.decay(dt);
    m_player = m_predictor.state();

    for (const auto& cc : m_world->takeChunkRequests()) m_net.send(net::Channel::Stream, net::encode(net::ChunkRequest{cc.x, cc.y, cc.z}));

    // Traffic rates, once per second.
    if (now - m_netRates.since >= 1.0) {
        const double span = now - m_netRates.since;
        const u64 in = m_net.wireBytesReceived() + 28 * m_net.datagramsReceived();
        const u64 out = m_net.wireBytesSent() + 28 * m_net.datagramsSent();
        if (m_netRates.since > 0.0) {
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

void ClientApp::buildAvatars(FrameView& view, double now) {
    if (!m_online && m_remotes.entities().empty()) return;
    m_remotes.update(now);
    for (const auto& [id, e] : m_remotes.entities()) {
        const auto& s = e.current;
        if (glm::length(s.position - view.cameraPos) > kAvatarDrawDistance) continue;
        if (view.avatars.size() + 3 > kMaxAvatarInstances) break;
        auto part = [&](glm::vec3 offset, glm::vec3 size, float shade) {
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
            putColor(a.color, e.color, shade);
            view.avatars.push_back(a);
        };
        part({0.0f, 0.7f, 0.0f}, {0.6f, 1.4f, 0.42f}, 1.0f);    // body
        part({0.0f, 1.62f, 0.0f}, {0.44f, 0.44f, 0.44f}, 1.15f); // head
        part({0.0f, 1.58f, -0.27f}, {0.14f, 0.1f, 0.1f}, 0.35f); // facing nub (north = forward)
    }
}

void ClientApp::drawNameTags(const FrameView& view) {
    if (m_remotes.entities().empty()) return;
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    struct Tag { float d; ImVec2 pos; const std::string* name; };
    std::vector<Tag> tags;
    for (const auto& [id, e] : m_remotes.entities()) {
        const glm::vec3 p = e.current.position + glm::vec3(0.0f, 2.15f, 0.0f);
        const float d = glm::length(p - view.cameraPos);
        if (d > 48.0f) continue;
        const glm::vec4 clip = view.viewProj * glm::vec4(p, 1.0f);
        if (clip.w <= 0.1f) continue;
        const float x = (clip.x / clip.w * 0.5f + 0.5f) * size.x;
        const float y = (1.0f - (clip.y / clip.w * 0.5f + 0.5f)) * size.y;
        if (x < 0 || y < 0 || x > size.x || y > size.y) continue;
        tags.push_back({d, {x, y}, &e.name});
    }
    std::sort(tags.begin(), tags.end(), [](const Tag& a, const Tag& b) { return a.d < b.d; });
    if (tags.size() > 32) tags.resize(32);
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    for (auto it = tags.rbegin(); it != tags.rend(); ++it) { // far first, near on top
        const ImVec2 ts = ImGui::CalcTextSize(it->name->c_str());
        const ImVec2 a{it->pos.x - ts.x * 0.5f - 4.0f, it->pos.y - ts.y - 2.0f};
        dl->AddRectFilled(a, {a.x + ts.x + 8.0f, a.y + ts.y + 4.0f}, IM_COL32(0, 0, 0, 140), 3.0f);
        dl->AddText({a.x + 4.0f, a.y + 2.0f}, IM_COL32(255, 255, 255, 230), it->name->c_str());
    }
}

void ClientApp::drawNetworkPanel() {
    if (!m_online) return;
    ImGui::SeparatorText("Network (server-authoritative)");
    const auto& ps = m_predictor.stats();
    const auto& vs = m_world->verifyStats();
    ImGui::Text("RTT %u ms | snapshots %.0f/s | down %.1f KB/s, up %.1f KB/s", m_net.roundTripMs(), m_netRates.snapshotRate,
                m_netRates.inKBps, m_netRates.outKBps);
    ImGui::Text("Players in view: %zu (last snapshot updated %u) | avatars drawn %u", m_remotes.entities().size(),
                m_lastSnapshotEntities, m_renderer.stats().avatars);
    ImGui::Text("Prediction: %zu unacked inputs, %llu corrections, %llu snaps, last error %.3f m (max %.2f)", m_predictor.pending(),
                static_cast<unsigned long long>(ps.corrections), static_cast<unsigned long long>(ps.snaps), ps.lastError, ps.maxError);
    ImGui::Text("Chunk stream: %llu columns announced, %llu verified by hash, %llu mismatched, %llu chunks downloaded",
                static_cast<unsigned long long>(vs.announced), static_cast<unsigned long long>(vs.verified),
                static_cast<unsigned long long>(vs.mismatched), static_cast<unsigned long long>(vs.downloaded));
}

} // namespace bq::client
