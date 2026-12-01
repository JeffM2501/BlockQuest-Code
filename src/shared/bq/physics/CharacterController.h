#pragma once
// Character movement against voxel collision. Pure function of (state, input, dt, world) so the
// Stage 2 server can run it authoritatively and the client can replay it for prediction.
//
// - Axis-separated movement in sub-steps of at most 0.1 m.
// - Auto-step: a rise of up to `stepHeight` (0.5 m: quarter/half partials, ramp surfaces) is
//   climbed without jumping when the character is on the ground. 0.75 m needs a jump.
// - Ground snap: walking down ramps/partials keeps the character glued to the ground.
// - Fly mode is a debug noclip.
#include "bq/physics/VoxelCollision.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace bq {

struct CharacterParams {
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
};

struct CharacterState {
    glm::vec3 position{0.0f}; // feet, centre of the footprint
    glm::vec3 velocity{0.0f};
    bool onGround = false;
    bool flying = false;
    // Stage 4 dodge (driven by applyCommand, counted in 1/60 s input steps).
    u8 dodgeSteps = 0;        // steps of dash left
    u8 dodgeCooldown = 0;     // steps until the next dodge may start
    glm::vec2 dodgeDir{0.0f}; // world x / z, unit length
};

struct CharacterInput {
    glm::vec2 move{0.0f}; // x = strafe right, y = forward; length <= 1
    float yaw = 0.0f;     // radians, 0 = facing north (-Z), positive turns right (toward +X)
    bool jump = false;
    bool sprint = false;
    bool flyUp = false;
    bool flyDown = false;
};

Aabb characterBox(const glm::vec3& feet, const CharacterParams& p);

void stepCharacter(CharacterState& state, const CharacterInput& input, float dt, const VoxelCollision& world,
                   const CharacterParams& params = {});

// Facing vectors for a yaw angle (horizontal, unit length).
glm::vec3 yawForward(float yaw);
glm::vec3 yawRight(float yaw);

} // namespace bq
