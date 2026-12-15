// SPDX-License-Identifier: MPL-2.0
/// @file CharacterMotor.h
/// @brief Moves a character's shape through a physics world: it slides along
///        walls, walks up slopes it can stand on and stops at the rest.
///
/// Layer  : SagaEngine / Gameplay
/// Purpose: A player or an enemy moves by what its script asks, not by
///          forces: "go this far this frame". The motor turns that wish into
///          a position that does not pass through anything solid, and says
///          whether the character stands on ground, so a script can jump and
///          fall without writing collision code.
///
/// Design rules:
///   - The motor reads the world and never changes it. The caller writes the
///     new position back, so it works for kinematic, static and bare shapes.
///   - Triggers and the character's own body are never in the way.
///   - A surface whose normal is within maxSlopeDegrees of straight up is
///     ground; a steeper one is a wall, which the character slides along but
///     cannot climb.
///   - Deterministic: the same world and move give the same result.
#pragma once

#include "SagaEngine/Math/Quat.h"
#include "SagaEngine/Math/Vec3.h"
#include "SagaEngine/Physics/PhysicsTypes.h"

#include <cstdint>

namespace SagaEngine::Physics
{
class PhysicsWorld;
class RigidBodyWorld;
} // namespace SagaEngine::Physics

namespace SagaEngine::Gameplay
{

/// Snapshot returned for a kinematic support. Pass it to the next move for
/// this actor and world. A changed character position detaches the rider.
struct CharacterSupport
{
    Physics::BodyId body = Physics::BodyId::kInvalid;
    Math::Vec3 characterPosition{};
    Math::Vec3 platformPosition{};
    Math::Quat platformRotation = Math::Quat::Identity();
    /// Unfinished carry into a blocker while pinned. Cleared on release.
    Math::Vec3 blockedTravel{};
};

struct CharacterMoveSettings
{
    /// Steepest surface, in degrees from flat, the character stands on.
    float maxSlopeDegrees = 50.0F;
    /// Gap kept between the shape and what it touches, in meters.
    float skin = 0.01F;
    /// How far below the feet still counts as standing, in meters.
    float groundProbe = 0.05F;
    /// Collide-and-slide passes for one move.
    int maxIterations = 4;
    /// The character's own body, never in its way.
    Physics::BodyId self = Physics::BodyId::kInvalid;
    /// Collision layers that block the character.
    std::uint32_t mask = ~0U;
    /// Opt-in height for upright capsule steps up and down, in metres.
    float maxStepHeight = 0.0F;
    /// Leave empty to disable platform carry. Use the previous result otherwise.
    CharacterSupport support{};
};

struct CharacterMoveResult
{
    Math::Vec3 position{0.0F, 0.0F, 0.0F};
    bool grounded = false;
    Math::Vec3 groundNormal{0.0F, 1.0F, 0.0F};
    bool hitCeiling = false;
    bool hitWall = false;
    bool steppedUp = false;
    Physics::BodyId groundBody = Physics::BodyId::kInvalid;
    CharacterSupport support{};
    Math::Vec3 supportTravel{}; ///< Actual swept carry before applying input.
    /// A solid blocked recovery from an overlap. The world may still squeeze
    /// the actor. Stop the mover or handle damage in game code, then retry.
    bool crushed = false;
};

/// Moves `shape` (any collision shape, usually a capsule) from `position`
/// by `displacement` through `world`, upright. To ride a kinematic body,
/// feed the returned support into the next move, including idle ticks.
/// Rotation carries the position along a swept chord, keeping the actor upright.
[[nodiscard]] CharacterMoveResult MoveCharacter(const Physics::PhysicsWorld& world,
                                                const Physics::CollisionShape& shape,
                                                const Math::Vec3& position,
                                                const Math::Vec3& displacement,
                                                const CharacterMoveSettings& settings = {});

/// Same movement rules over the Jolt query world. Link SagaRigidBody.
[[nodiscard]] CharacterMoveResult MoveCharacter(const Physics::RigidBodyWorld& world,
                                                const Physics::CollisionShape& shape,
                                                const Math::Vec3& position,
                                                const Math::Vec3& displacement,
                                                const CharacterMoveSettings& settings = {});

} // namespace SagaEngine::Gameplay
