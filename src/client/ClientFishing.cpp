// Stage 15 milestone 10: fishing on the client (docs/SKILLS.md#fishing). E with a rod held casts at
// the water under the crosshair; E again hooks a bite; while a fish is on, holding E reels and
// letting go eases the line. The server decides everything; this draws the bobber and the line and
// shows the line's state on the gather bar (HudUi.cpp).
#include "ClientApp.h"

#include "bq/items/Crafting.h"
#include "bq/physics/VoxelCollision.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace bq::client
{

bool ClientApp::holdingRod() const
{
    return m_online && equippedTool(m_game.inv, m_content.items) == "rod";
}

// The first water cell along the view, in front of anything solid and within `range` of the eye.
// Raycasts pass through water, so this steps along the ray itself.
std::optional<glm::ivec3> ClientApp::waterUnderAim(float range) const
{
    if (!m_world) return std::nullopt;
    VoxelCollision collision(*m_world, &m_content.blockRegistry);
    const glm::vec3 cam = cameraPosition(), head = eyePosition();
    const glm::vec3 dir = aimDirection();
    const float reach = range + glm::length(cam - head);
    float limit = reach;
    if (const auto hit = collision.raycast(cam, dir, reach)) limit = hit->distance;
    for (float t = 0.0f; t <= limit; t += 0.1f)
    {
        const glm::vec3 p = cam + dir * t;
        const glm::ivec3 cell{static_cast<i32>(std::floor(p.x)), static_cast<i32>(std::floor(p.y)), static_cast<i32>(std::floor(p.z))};
        if (!m_content.blockRegistry.liquid(m_world->voxelAt(cell.x, cell.y, cell.z))) continue;
        if (glm::length(glm::vec3(cell) + 0.5f - head) > range + 0.87f) return std::nullopt;
        return cell;
    }
    return std::nullopt;
}

bool ClientApp::fishingKey(bool down)
{
    switch (m_game.fishing.phase)
    {
        case net::FishPhase::None: return false;
        case net::FishPhase::Waiting:
        case net::FishPhase::Bite:
            if (down) sendAction(net::ActionKind::FishHook);
            return true;
        case net::FishPhase::Reeling:
            sendAction(net::ActionKind::FishReel, {down ? 1 : 0});
            m_game.fishing.pulling = down; // shown at once; the server's next update agrees
            return true;
    }
    return false;
}

void ClientApp::addFishingAvatars(FrameView& view, double now)
{
    const net::FishingState& f = m_game.fishing;
    if (f.phase == net::FishPhase::None) return;
    // The bobber rides the surface; a bite pulls it under in jerks, a fish on the line drags it.
    glm::vec3 bob = f.bobber;
    const float t = static_cast<float>(now - m_game.fishingAt);
    if (f.phase == net::FishPhase::Waiting) bob.y += 0.03f * std::sin(t * 2.4f);
    else if (f.phase == net::FishPhase::Bite) bob.y -= 0.12f + 0.06f * std::sin(t * 18.0f);
    else bob.y -= 0.08f;
    // The rod's tip: up and out in front of the right shoulder.
    const glm::vec3 fwd{std::sin(m_yaw), 0.0f, -std::cos(m_yaw)};
    const glm::vec3 right{std::cos(m_yaw), 0.0f, std::sin(m_yaw)};
    const glm::vec3 tip = eyePosition() + fwd * 1.3f + right * 0.3f + glm::vec3(0.0f, 0.5f, 0.0f);

    auto box = [&](const glm::vec3& pos, float size, u32 rgb)
    {
        if (view.avatars.size() + 1 > kMaxAvatarInstances) return;
        AvatarInstance inst{};
        inst.posYaw[0] = pos.x;
        inst.posYaw[1] = pos.y - size * 0.5f;
        inst.posYaw[2] = pos.z;
        inst.offset[1] = size * 0.5f;
        inst.size[0] = inst.size[1] = inst.size[2] = size;
        inst.color[0] = static_cast<float>((rgb >> 16) & 0xFF) / 255.0f;
        inst.color[1] = static_cast<float>((rgb >> 8) & 0xFF) / 255.0f;
        inst.color[2] = static_cast<float>(rgb & 0xFF) / 255.0f;
        inst.color[3] = 1.0f;
        view.avatars.push_back(inst);
    };
    box(bob + glm::vec3(0.0f, 0.06f, 0.0f), 0.1f, 0xE03C30); // red over white
    box(bob - glm::vec3(0.0f, 0.02f, 0.0f), 0.1f, 0xF0F0F0);
    // The line: beads along a sag (taut while reeling).
    const float sag = f.phase == net::FishPhase::Reeling ? 0.1f * (1.0f - f.tension) : 0.6f;
    const float len = glm::length(bob - tip);
    const int beads = std::clamp(static_cast<int>(len / 0.18f), 4, 80);
    const u32 lineColor = f.phase == net::FishPhase::Reeling && f.tension > 0.75f ? 0xE06040 : 0xD8D8D0;
    for (int i = 1; i < beads; ++i)
    {
        const float k = static_cast<float>(i) / static_cast<float>(beads);
        glm::vec3 p = tip + (bob - tip) * k;
        p.y -= sag * 4.0f * k * (1.0f - k);
        box(p, 0.02f, lineColor);
    }
}

} // namespace bq::client
