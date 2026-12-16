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

// Walking into a wall (any solid block: low walls need no climbable flag) whose top is more than a
// step and at most autoClimbHeight above the feet, with room to rise in place and to stand on top,
// starts an auto-climb.
void startAutoClimb(CharacterState& s, const glm::vec3& wish, const VoxelCollision& world, const CharacterParams& p)
{
    const float len = std::sqrt(wish.x * wish.x + wish.z * wish.z);
    if (len < 0.3f) return;
    const auto dir = world.climbDirection(characterBox(s.position, p), glm::vec3(wish.x / len, 0.0f, wish.z / len), true);
    if (!dir) return;
    const glm::vec3 dest = s.position + climbDirVector(*dir) * p.mantleReach;
    const Aabb db = characterBox(dest, p);
    const auto top = world.highestSurface(db.min.x, db.max.x, db.min.z, db.max.z, s.position.y + 0.01f, s.position.y + p.autoClimbHeight);
    if (!top || *top <= s.position.y + p.stepHeight || *top > s.position.y + p.autoClimbHeight + 1e-3f) return;
    if (world.overlapsSolid(characterBox({s.position.x, *top, s.position.z}, p)) || world.overlapsSolid(characterBox({dest.x, *top, dest.z}, p)))
        return;
    s.climbing = true;
    s.climbAuto = true;
    s.climbDir = *dir;
    s.climbMoving = false;
}

// One step on a wall. Returns false when the character lets go (the caller then falls).
bool stepClimb(CharacterState& s, const CharacterInput& in, float dt, const VoxelCollision& world, const CharacterParams& p)
{
    if (in.jump) s.climbAuto = false; // jump takes over an auto-climb: an ordinary climb from here
    glm::vec2 move = in.move;
    if (glm::length(move) > 1.0f) move = glm::normalize(move);
    const glm::vec3 n = climbDirVector(s.climbDir); // toward the wall
    const glm::vec3 right{-n.z, 0.0f, n.x};         // to the right when facing the wall
    const glm::vec3 wish = yawRight(in.yaw) * move.x + yawForward(in.yaw) * move.y;
    const bool pushing = wish.x * n.x + wish.z * n.z > 0.3f; // an auto-climb goes on while this holds
    const bool holding = s.climbAuto ? pushing : in.jump;
    if (!holding || in.flyDown || !in.canClimb || !world.climbableWall(characterBox(s.position, p), s.climbDir, s.climbAuto)) return false;

    // Pull up over the top: the wall ends within mantleHeight (autoClimbMantle on an auto-climb,
    // so it rises first) and there's room to stand on it.
    const float reach = s.climbAuto ? p.autoClimbMantle : p.mantleHeight;
    if (s.climbAuto ? pushing : move.y > 0.1f)
    {
        const glm::vec3 dest = s.position + n * p.mantleReach;
        const Aabb db = characterBox(dest, p);
        const auto top = world.highestSurface(db.min.x, db.max.x, db.min.z, db.max.z, s.position.y - 0.01f, s.position.y + p.mantleHeight);
        if (top && *top <= s.position.y + reach + 1e-3f && !world.overlapsSolid(characterBox({s.position.x, *top, s.position.z}, p)) &&
            !world.overlapsSolid(characterBox({dest.x, *top, dest.z}, p)))
        {
            s.position = {dest.x, *top, dest.z};
            s.velocity = glm::vec3(0.0f);
            s.onGround = true;
            s.climbing = false;
            s.climbAuto = false;
            s.climbMoving = false;
            return true;
        }
    }

    const float vy = s.climbAuto ? p.autoClimbSpeed : move.y > 0.0f ? move.y * p.climbUpSpeed :
                                                                      move.y * p.climbDownSpeed;
    const float side = s.climbAuto ? 0.0f : move.x * p.climbSideSpeed;
    s.velocity = right * side + glm::vec3(0.0f, vy, 0.0f);
    s.climbMoving = std::abs(vy) > 0.05f || std::abs(side) > 0.05f;
    s.onGround = false;

    // Along the face (no stepping), then a small push into it keeps the body against the wall.
    const int sideAxis = s.climbDir < 2 ? 2 : 0;
    const int normAxis = s.climbDir < 2 ? 0 : 2;
    const glm::vec3 sideDelta = right * side * dt;
    const glm::vec3 normDelta = n * (0.5f * dt);
    const float maxDelta = std::max(std::abs(sideDelta[sideAxis]), std::abs(normDelta[normAxis]));
    const int steps = std::max(1, static_cast<int>(std::ceil(maxDelta / 0.1f)));
    bool sideBlocked = false;
    for (int i = 0; i < steps; ++i)
    {
        if (sideDelta[sideAxis] != 0.0f && !moveAxis(s, sideAxis, sideDelta[sideAxis] / static_cast<float>(steps), false, world, p))
            sideBlocked = true;
        if (normDelta[normAxis] != 0.0f) moveAxis(s, normAxis, normDelta[normAxis] / static_cast<float>(steps), false, world, p);
    }
    s.velocity = right * side + glm::vec3(0.0f, vy, 0.0f); // moveAxis zeroes the pressed axis

    // Sidestepping around corners (docs/CLIMBING.md):
    // - Inside corner: blocked sideways by an adjacent climbable wall -> turn onto it.
    // - Outside corner: moved past the edge of the current wall -> wrap forward onto the side face.
    if (!s.climbAuto && std::abs(side) > 0.05f)
    {
        if (sideBlocked)
        {
            const u8 inDir = side > 0.0f ? climbDirRight(s.climbDir) : climbDirLeft(s.climbDir);
            if (world.climbableWall(characterBox(s.position, p), inDir, false)) s.climbDir = inDir;
        }
        else if (!world.climbableWall(characterBox(s.position, p), s.climbDir, false))
        {
            const u8 outDir = side > 0.0f ? climbDirLeft(s.climbDir) : climbDirRight(s.climbDir);
            constexpr float kWrapStep = 0.02f;
            constexpr float kWrapMax = kClimbReach + 0.05f;
            for (float d = 0.0f; d <= kWrapMax + 1e-4f; d += kWrapStep)
            {
                const glm::vec3 cand = s.position + n * d;
                if (d > 0.0f && world.overlapsSolid(characterBox(cand, p))) break;
                if (world.climbableWall(characterBox(cand, p), outDir, false))
                {
                    s.position = cand;
                    s.climbDir = outDir;
                    break;
                }
            }
        }
    }

    glm::vec3 next = s.position;
    next.y += vy * dt;
    const Aabb box = characterBox(next, p);
    if (!world.overlapsSolid(box))
    {
        s.position = next;
    }
    else if (vy < 0.0f)
    { // climbed down to the ground: stand on it
        if (const auto top = world.highestSurface(box.min.x, box.max.x, box.min.z, box.max.z, next.y, s.position.y + 0.01f))
            s.position.y = std::max(*top, next.y);
        s.velocity = glm::vec3(0.0f);
        s.onGround = true;
        s.climbing = false;
        s.climbMoving = false;
        s.climbCooldown = kClimbRegrabSteps;
    }
    else
    {
        if (s.climbAuto) return false; // something above: an auto-climb lets go
        s.velocity.y = 0.0f;           // head bump
    }
    return true;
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
        s.climbing = false;
        s.climbAuto = false;
        return;
    }

    const float sub = submersion(s.position, world, p);

    // Climbing: grab a climbable wall in front while jump is held (instead of jumping).
    if (s.climbCooldown > 0) --s.climbCooldown;
    if (!in.jump) s.jumpLock = false;
    if (!s.climbing && in.jump && !s.jumpLock && in.canClimb && s.climbCooldown == 0 && sub < 0.5f)
    {
        if (const auto dir = world.climbDirection(characterBox(s.position, p), yawForward(in.yaw)))
        {
            s.climbing = true;
            s.climbDir = *dir;
        }
    }
    if (s.climbing)
    {
        if (sub < 0.5f && stepClimb(s, in, dt, world, p))
        {
            if (!s.climbing) s.jumpLock = in.jump; // pulled up or climbed down this step
            s.submerged = submersion(s.position, world, p);
            return;
        }
        s.jumpLock = in.jump;
        s.climbing = false;
        s.climbAuto = false;
        s.climbMoving = false;
        s.climbCooldown = kClimbRegrabSteps;
        s.velocity = glm::vec3(0.0f, std::min(s.velocity.y, 0.0f), 0.0f);
    }
    s.climbMoving = false;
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

    if (in.jump && s.onGround && !s.jumpLock)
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

    // Auto-climb: still on the ground, pushing into a low climbable wall (jump climbs as before).
    if (wasOnGround && (blockedX || blockedZ) && !in.jump && in.canClimb && s.climbCooldown == 0 && sub < 0.5f)
        startAutoClimb(s, wish, world, p);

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
