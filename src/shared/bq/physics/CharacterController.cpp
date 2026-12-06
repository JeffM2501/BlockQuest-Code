#include "bq/physics/CharacterController.h"

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace bq
{

glm::vec3 yawForward(float yaw) { return {std::sin(yaw), 0.0f, -std::cos(yaw)}; }
glm::vec3 yawRight(float yaw) { return {std::cos(yaw), 0.0f, std::sin(yaw)}; }

Aabb characterBox(const glm::vec3& feet, const CharacterParams& p)
{
    return {{feet.x - p.halfWidth, feet.y, feet.z - p.halfWidth}, {feet.x + p.halfWidth, feet.y + p.height, feet.z + p.halfWidth}};
}

namespace
{

// Move along one horizontal axis. Returns false if blocked (velocity on that axis is zeroed).
bool moveAxis(CharacterState& s, int axis, float delta, bool canStep, const VoxelCollision& world,
    const CharacterParams& p)
{
    glm::vec3 next = s.position;
    next[axis] += delta;
    Aabb box = characterBox(next, p);
    if (!world.overlapsSolid(box))
    {
        s.position = next;
        return true;
    }
    if (canStep)
    {
        const auto top = world.highestSurface(box.min.x, box.max.x, box.min.z, box.max.z, s.position.y, s.position.y + p.height);
        // Moving +X enters the next cells through their -X face, and so on.
        const Face entry = axis == 0 ? (delta > 0 ? Face::NegX : Face::PosX) : (delta > 0 ? Face::NegZ : Face::PosZ);
        const bool canClimb = top && (*top - s.position.y <= p.stepHeight || (*top - s.position.y <= p.slopeStepHeight && world.slopeEntryWalkable(box, s.position.y, p.stepHeight, entry)));
        if (canClimb)
        {
            glm::vec3 stepped = next;
            stepped.y = *top;
            if (!world.overlapsSolid(characterBox(stepped, p)))
            {
                s.position = stepped;
                return true;
            }
        }
    }
    s.velocity[axis] = 0.0f;
    return false;
}

} // namespace

float submersion(const glm::vec3& feet, const VoxelCollision& world, const CharacterParams& p)
{
    const auto surface = world.waterSurface(feet.x, feet.z, feet.y - 1.0f, feet.y + p.height);
    if (!surface) return 0.0f;
    return std::clamp((*surface - feet.y) / p.height, 0.0f, 1.0f);
}

void stepCharacter(CharacterState& s, const CharacterInput& in, float dt, const VoxelCollision& world,
    const CharacterParams& p)
{
    if (dt <= 0.0f) return;
    glm::vec2 move = in.move;
    if (glm::length(move) > 1.0f) move = glm::normalize(move);
    const glm::vec3 wish = yawRight(in.yaw) * move.x + yawForward(in.yaw) * move.y;

    if (s.flying)
    {
        const float speed = p.flySpeed * (in.sprint ? 3.0f : 1.0f);
        s.velocity = wish * speed;
        s.velocity.y = (in.flyUp ? speed : 0.0f) - (in.flyDown ? speed : 0.0f);
        s.position += s.velocity * dt;
        s.onGround = false;
        s.submerged = 0.0f;
        return;
    }

    const float sub = submersion(s.position, world, p);
    if (sub >= 0.5f)
    {
        // Swimming: water drag pulls velocity toward what's asked for; buoyancy keeps the head
        // just above the surface unless rising or diving.
        const float speed = in.sprint ? p.swimSprintSpeed : p.swimSpeed;
        const float k = std::min(1.0f, 6.0f * dt);
        s.velocity.x += (wish.x * speed - s.velocity.x) * k;
        s.velocity.z += (wish.z * speed - s.velocity.z) * k;
        const float vy = in.jump ? p.swimVertical : in.flyDown ? -p.swimVertical :
                                                                 (sub > 0.62f ? 1.2f : -0.4f);
        s.velocity.y += (vy - s.velocity.y) * std::min(1.0f, 8.0f * dt);

        // Climb out over a low bank (jump held, or near the surface).
        CharacterParams wp = p;
        wp.stepHeight = (in.jump || sub < 0.8f) ? p.swimStepHeight : p.stepHeight;
        const float dx = s.velocity.x * dt, dz = s.velocity.z * dt;
        const int steps = std::max(1, static_cast<int>(std::ceil(std::max(std::abs(dx), std::abs(dz)) / 0.1f)));
        bool blockedX = false, blockedZ = false;
        for (int i = 0; i < steps; ++i)
        {
            if (!blockedX && dx != 0.0f) blockedX = !moveAxis(s, 0, dx / static_cast<float>(steps), true, world, wp);
            if (!blockedZ && dz != 0.0f) blockedZ = !moveAxis(s, 2, dz / static_cast<float>(steps), true, world, wp);
        }
        glm::vec3 next = s.position;
        next.y += s.velocity.y * dt;
        s.onGround = false;
        if (!world.overlapsSolid(characterBox(next, p)))
        {
            s.position = next;
        }
        else
        {
            if (s.velocity.y < 0.0f)
            {
                const Aabb box = characterBox(next, p);
                if (const auto top = world.highestSurface(box.min.x, box.max.x, box.min.z, box.max.z, next.y, s.position.y + 0.01f))
                    s.position.y = std::max(*top, next.y);
                s.onGround = true;
            }
            s.velocity.y = 0.0f;
        }
        s.submerged = submersion(s.position, world, p);
        return;
    }

    // Horizontal velocity: instant on the ground, partial control in the air; wading is slower.
    const float wade = 1.0f - (1.0f - p.wadeSlow) * std::clamp(sub * 2.0f, 0.0f, 1.0f);
    const float speed = (in.sprint ? p.sprintSpeed : p.walkSpeed) * wade;
    const glm::vec2 target{wish.x * speed, wish.z * speed};
    if (s.onGround)
    {
        s.velocity.x = target.x;
        s.velocity.z = target.y;
    }
    else
    {
        const float k = std::min(1.0f, p.airControl * 60.0f * dt);
        s.velocity.x += (target.x - s.velocity.x) * k;
        s.velocity.z += (target.y - s.velocity.z) * k;
    }

    if (in.jump && s.onGround)
    {
        s.velocity.y = p.jumpSpeed;
        s.onGround = false;
    }
    s.velocity.y -= p.gravity * dt;
    s.velocity.y = std::max(s.velocity.y, -60.0f);

    const bool wasOnGround = s.onGround;

    // Horizontal, in sub-steps so we never tunnel or skip a step-up.
    const float dx = s.velocity.x * dt, dz = s.velocity.z * dt;
    const int steps = std::max(1, static_cast<int>(std::ceil(std::max(std::abs(dx), std::abs(dz)) / 0.1f)));
    bool blockedX = false, blockedZ = false;
    for (int i = 0; i < steps; ++i)
    {
        if (!blockedX && dx != 0.0f) blockedX = !moveAxis(s, 0, dx / static_cast<float>(steps), wasOnGround, world, p);
        if (!blockedZ && dz != 0.0f) blockedZ = !moveAxis(s, 2, dz / static_cast<float>(steps), wasOnGround, world, p);
    }

    // Vertical.
    const float dy = s.velocity.y * dt;
    glm::vec3 next = s.position;
    next.y += dy;
    const Aabb box = characterBox(next, p);
    s.onGround = false;
    if (!world.overlapsSolid(box))
    {
        s.position = next;
    }
    else if (dy < 0.0f)
    {
        const auto top = world.highestSurface(box.min.x, box.max.x, box.min.z, box.max.z, next.y, s.position.y + 0.01f);
        if (top) s.position.y = std::max(*top, next.y);
        s.velocity.y = 0.0f;
        s.onGround = true;
    }
    else
    {
        s.velocity.y = 0.0f; // head bump
    }

    // Ground snap when walking down ramps / partial steps.
    if (!s.onGround && wasOnGround && s.velocity.y <= 0.0f)
    {
        const Aabb b = characterBox(s.position, p);
        const auto top = world.highestSurface(b.min.x, b.max.x, b.min.z, b.max.z, s.position.y - p.stepHeight, s.position.y + 0.01f);
        if (top)
        {
            s.position.y = *top;
            s.velocity.y = 0.0f;
            s.onGround = true;
        }
    }
    s.submerged = submersion(s.position, world, p);
}

} // namespace bq
