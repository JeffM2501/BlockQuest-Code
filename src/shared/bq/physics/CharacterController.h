#pragma once
// Character movement against voxel collision. Pure function of (state, input, dt, world) so the
// Stage 2 server can run it authoritatively and the client can replay it for prediction.
//
// - Axis-separated movement in sub-steps of at most 0.1 m.
// - Auto-step: a rise of up to `stepHeight` (0.5 m: quarter/half partials, ramp surfaces) is
//   climbed without jumping when the character is on the ground. 0.75 m needs a jump.
// - Ground snap: walking down ramps/partials keeps the character glued to the ground.
// - Fly mode is a debug noclip.
// - Climbing (docs/CLIMBING.md): holding jump against a climbable wall grabs it (instead of
//   jumping); move up / down / sideways on it with no gravity, pull up over its top edge, and let
//   go by releasing jump, pressing the fly-down key, or when `canClimb` goes false (exhausted).
//   After a climb ends, jump must be released before it jumps or grabs again.
// - Auto-climb: walking into a wall (any solid block) of one or two blocks (top up to `autoClimbHeight`
//   above the feet, with room on top) climbs it and pulls up while the player keeps pushing into
//   it, without pressing jump.
// - Water (docs/WATER.md): more than half the body under water swims (no gravity, buoyant,
//   Space rises, the fly-down key dives, a bank up to 1 m can be climbed out of); less wades
//   (slower).
#include "bq/physics/VoxelCollision.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace bq
{

struct CharacterParams
{
    float halfWidth = 0.3f;   // 0.6 m wide
    float height = 1.8f;
    float eyeHeight = 1.62f;
    float walkSpeed = 4.5f;
    float sprintSpeed = 7.5f;
    float flySpeed = 24.0f;
    float jumpSpeed = 7.2f;   // ~1.1 m jump with gravity 24
    float gravity = 24.0f;
    float stepHeight = 0.51f; // just over 0.5 m so a half-height partial is a single step
    float slopeStepHeight = 1.01f; // onto a ramp/corner from its side (low edge toward us)
    float airControl = 0.15f; // fraction of ground acceleration in the air
    float swimSpeed = 2.5f;
    float swimSprintSpeed = 3.5f;
    float swimVertical = 2.6f;    // rising (jump held) and diving (fly-down held), m/s
    float swimStepHeight = 1.35f; // climbing out: a bank this far above the feet (a rim just above the surface)
    float wadeSlow = 0.6f;        // walking speed factor when half the body is in water
    float climbUpSpeed = 2.0f;    // m/s on a wall
    float climbDownSpeed = 2.5f;
    float climbSideSpeed = 1.5f;
    float mantleHeight = 1.1f;    // pull up over a wall top this far above the feet
    float mantleReach = 0.4f;     // and this far forward onto it
    float autoClimbHeight = 2.05f; // walking into a wall this high (or lower) climbs it
    float autoClimbSpeed = 3.5f;   // m/s up the wall
    float autoClimbMantle = 0.4f;  // pull up once the top is this close above the feet
};

inline constexpr u8 kClimbRegrabSteps = 10; // steps after letting go before a wall can be grabbed again

struct CharacterState
{
    glm::vec3 position{0.0f}; // feet, centre of the footprint
    glm::vec3 velocity{0.0f};
    bool onGround = false;
    bool flying = false;
    // Stage 4 dodge (driven by applyCommand, counted in 1/60 s input steps).
    u8 dodgeSteps = 0;        // steps of dash left
    u8 dodgeCooldown = 0;     // steps until the next dodge may start
    glm::vec2 dodgeDir{0.0f}; // world x / z, unit length
    // Fraction of the body under water at the end of the last step (0..1). Derived from the world
    // each step, so prediction never needs it from the server; animation and sound may read it.
    float submerged = 0.0f;
    bool swimming() const { return submerged >= 0.5f; }
    // Climbing (docs/CLIMBING.md): on a wall on the `climbDir` side (climbDirVector).
    bool climbing = false;
    u8 climbDir = 0;
    u8 climbCooldown = 0;     // steps until a wall may be grabbed again
    bool climbMoving = false; // moved on the wall last step (costs more stamina than hanging)
    bool jumpLock = false;    // a climb ended with jump held: no jumping or grabbing until it's released
    bool climbAuto = false;   // the climb was started by walking into a low wall (not by jump)
};

// Fraction (0..1) of a character standing at `feet` that is under water.
float submersion(const glm::vec3& feet, const VoxelCollision& world, const CharacterParams& params = {});

struct CharacterInput
{
    glm::vec2 move{0.0f}; // x = strafe right, y = forward; length <= 1
    float yaw = 0.0f;     // radians, 0 = facing north (-Z), positive turns right (toward +X)
    bool jump = false;
    bool sprint = false;
    bool flyUp = false;
    bool flyDown = false;
    bool canClimb = false; // players with stamina to climb (creatures never climb)
};

Aabb characterBox(const glm::vec3& feet, const CharacterParams& p);

void stepCharacter(CharacterState& state, const CharacterInput& input, float dt, const VoxelCollision& world,
    const CharacterParams& params = {});

// Facing vectors for a yaw angle (horizontal, unit length).
glm::vec3 yawForward(float yaw);
glm::vec3 yawRight(float yaw);

} // namespace bq
