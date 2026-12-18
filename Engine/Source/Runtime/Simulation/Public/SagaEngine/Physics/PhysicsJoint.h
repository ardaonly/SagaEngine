// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Physics/PhysicsTypes.h"

namespace SagaEngine::Physics
{
enum class JointId : std::uint64_t { Invalid = 0 };
enum class JointKind : std::uint8_t { Distance, Hinge, SwingTwist };
enum class MotorMode : std::uint8_t { Off, Velocity, Position };

struct HingeMotor
{
    MotorMode mode{};
    float target{}; // rad/s or radians relative to the pose at creation.
    float maxTorque{}; // N m, positive when enabled.
    bool operator==(const HingeMotor&) const = default;
};

/// Anchors and axes are in world space at creation. Equal bounds give a rod.
/// Zero minimum gives a slack tether. Zero break thresholds mean unbreakable.
struct DistanceJoint
{
    Math::Vec3 pointA{}, pointB{};
    float minimum{}, maximum{1};
    float breakForce{}; // N
};

struct HingeJoint
{
    Math::Vec3 pivot{}, axis{0, 1, 0};
    float minimum{-3.14159265f}, maximum{3.14159265f}; // radians, must include zero.
    HingeMotor motor{};
    float breakForce{}, breakTorque{}; // N and N m
};

/// Circular swing cone and symmetric twist around the world-space rest axis.
struct SwingTwistJoint
{
    Math::Vec3 pivot{}, axis{0, 1, 0};
    float swing{.7f}, twist{.4f};
};

struct JointState
{
    BodyId a{}, b{};
    JointKind kind{};
    Math::Vec3 pointA{}, pointB{};
    float value{}, minimum{}, maximum{}; // metres or radians
    HingeMotor motor{};
};

struct JointBreak
{
    JointId id{};
    std::uint64_t step{};
    JointState state;
    float force{}, torque{}; // Magnitudes of solver impulses divided by fixed dt.
};
} // namespace SagaEngine::Physics
