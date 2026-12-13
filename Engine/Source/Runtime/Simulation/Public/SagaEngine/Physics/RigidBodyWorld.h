// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Physics/CollisionEvent.h"
#include <functional>
#include <memory>
#include <optional>
#include <span>

namespace SagaEngine::Physics
{
struct RigidBodyWorldConfig
{
    std::uint32_t capacity = 4096; // 1..65536, including static bodies.
    int workers = 0; // 0..32 extra threads in addition to the calling thread.
    float gravity = kDefaultGravity;
    bool collectContactEvents = true;
    std::uint32_t tickRateHz = 60; // Constant for the lifetime of this world.
};

/// A snapshot, never a pointer into the solver. Positions refer to the body
/// origin. Linear velocity and forces use the centre of mass.
struct BodyState
{
    BodyType type;
    Math::Vec3 position;
    Math::Quat rotation;
    Math::Vec3 velocity;
    Math::Vec3 angularVelocity;
    bool asleep;
    std::uint32_t userData;
    CollisionFilter filter{};
    bool isTrigger{};
};

/// Single-owner rigid body simulation. Link SagaRigidBody with SAGA_ENABLE_JOLT.
/// Use one fixed Step per simulation tick OR call Advance once per host frame.
class RigidBodyWorld
{
public:
    static constexpr double FixedSeconds = 1.0 / 60.0;
    [[nodiscard]] double StepSeconds() const noexcept;
    explicit RigidBodyWorld(RigidBodyWorldConfig config = {});
    ~RigidBodyWorld();
    RigidBodyWorld(const RigidBodyWorld&) = delete;
    RigidBodyWorld& operator=(const RigidBodyWorld&) = delete;

    /// Returns kInvalid for invalid input or exhausted capacity.
    /// Handles never alias a replacement, even across worlds.
    [[nodiscard]] BodyId AddBody(const RigidBodyDesc& desc);
    bool RemoveBody(BodyId id);
    [[nodiscard]] std::optional<BodyState> GetBody(BodyId id) const;
    [[nodiscard]] std::uint32_t BodyCount() const;
    void OptimizeBroadPhase();

    /// Mutations take effect on the next fixed step. Sensors are sampled at
    /// discrete steps, including on bodies with continuous solid collision.
    bool SetCollisionFilter(BodyId id, CollisionFilter filter);
    bool SetTrigger(BodyId id, bool enabled);

    /// Events from the last Step or all fixed ticks of the last Advance.
    /// The view remains valid until the next Step or Advance.
    [[nodiscard]] std::span<const CollisionEvent> GetContactEvents() const noexcept;
    using ContactListener = std::function<void(const CollisionEvent&)>;
    /// Invoked after the solver on the caller thread. Body edits are safe.
    /// Listener changes take effect next tick. Pass {} to detach.
    /// Returns false if event collection was disabled at construction.
    bool SetContactListener(ContactListener listener);

    /// Teleport, preserving velocity except for a pending kinematic move.
    bool SetTransform(BodyId id, Math::Vec3 position, Math::Quat rotation);
    bool SetShape(BodyId id, const CollisionShape& shape);
    bool SetLinearVelocity(BodyId id, Math::Vec3 velocity);
    bool SetAngularVelocity(BodyId id, Math::Vec3 velocity);
    /// Drive a kinematic body for the next fixed step only, then stop it.
    bool SetKinematicTarget(BodyId id, Math::Vec3 position, Math::Quat rotation);

    /// Forces and torques accumulate until the next step. Impulses are immediate.
    /// Point arguments are in world space. Dynamic bodies wake automatically.
    bool ApplyForce(BodyId id, Math::Vec3 force);
    bool ApplyForceAtPoint(BodyId id, Math::Vec3 force, Math::Vec3 point);
    bool ApplyTorque(BodyId id, Math::Vec3 torque);
    bool ApplyImpulse(BodyId id, Math::Vec3 impulse);
    bool ApplyImpulseAtPoint(BodyId id, Math::Vec3 impulse, Math::Vec3 point);
    bool ApplyAngularImpulse(BodyId id, Math::Vec3 impulse);
    bool WakeBody(BodyId id);
    /// Stops motion and clears pending forces. Requires a sleep-enabled dynamic body.
    bool SleepBody(BodyId id);

    void Step();
    /// At most 15 steps per call. beforeStep may issue commands, never recurse.
    int Advance(double seconds, const std::function<void(float)>& beforeStep = {});

private:
    void Simulate();
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace SagaEngine::Physics
