#pragma once
// Core ECS (EnTT) components shared by Server and Client. Gameplay components arrive per stage.
#include "bq/core/Types.h"

#include <entt/entt.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

namespace bq
{

using Registry = entt::registry;
using Entity = entt::entity;

// Network-stable id the server assigns to every replicated entity (never an entt handle,
// which is process-local). 0 = invalid.
using NetId = u32;

struct Transform
{
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
};

struct NetReplicated
{
    NetId netId = 0;
};

struct PlayerTag
{
    u32 clientId = 0;
};

} // namespace bq
