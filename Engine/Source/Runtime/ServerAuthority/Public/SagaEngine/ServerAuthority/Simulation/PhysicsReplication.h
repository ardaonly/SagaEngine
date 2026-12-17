// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Physics/CollisionEvent.h"
#include "SagaEngine/ECS/Component.h"
#include "SagaEngine/ECS/Entity.h"
#include "SagaEngine/Physics/PhysicsJoint.h"

namespace SagaEngine::ServerAuthority::Simulation
{
// Optional engine components. The ECS entity version identifies the actor.
// A new binding generation means a new body, even on the same live actor.
// TransformComponent supplies the pose. Shape data changes independently of motion.
struct ReplicatedBody
{
    static constexpr ECS::ComponentTypeId kTypeId = 6;
    std::uint64_t generation{};
    Physics::CollisionShape shape{};
    Physics::CollisionFilter filter{};
    Physics::BodyType type{};
    bool trigger{};
};

struct ReplicatedMotion
{
    static constexpr ECS::ComponentTypeId kTypeId = 7;
    Math::Vec3 linear{}, angular{};
    std::uint32_t teleportSerial{}; // Persistent across skipped updates.
    bool asleep{};
    bool operator==(const ReplicatedMotion&) const = default;
};

/// Optional incoming link on the child. Persistent broken state survives
/// skipped snapshots. Neither solver handles nor process-local world IDs travel.
struct ReplicatedJoint
{
    static constexpr ECS::ComponentTypeId kTypeId = 8;
    ECS::EntityId parent{ECS::INVALID_ENTITY_ID};
    ECS::EntityVersion parentVersion{};
    std::uint64_t parentGeneration{}, childGeneration{};
    Physics::JointKind kind{};
    bool broken{};
    float value{}, minimum{}, maximum{};
    Physics::HingeMotor motor{};
    bool operator==(const ReplicatedJoint&) const = default;
};

/// Register on both endpoints before constructing worlds. Does not publish
/// any entity or change the global client authority policy.
void RegisterPhysicsReplication();
} // namespace SagaEngine::ServerAuthority::Simulation
