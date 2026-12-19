// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Physics/CollisionEvent.h"
#include "SagaEngine/Physics/PhysicsJoint.h"
#include "SagaEngine/Physics/Vehicle.h"
#include "SagaEngine/Physics/ColliderAsset.h"
#include "SagaEngine/Math/WorldCoordinates.h"
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace SagaEngine::Math { class HeightField; }

namespace SagaEngine::Physics
{
struct RigidBodyWorldConfig
{
    std::uint32_t capacity = 4096; // 1..65536, including static bodies.
    int workers = 0; // 0..32 extra threads in addition to the calling thread.
    float gravity = kDefaultGravity;
    bool collectContactEvents = true;
    std::uint32_t tickRateHz = 60; // Constant for the lifetime of this world.
    /// 1..16 collision intervals per fixed tick. Improves angular sampling at
    /// extra solver cost. Contacts remain aggregated by pair and outer tick.
    int collisionSteps = 1;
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
    ShapeType shapeType{};
};

/// Immutable collision poses for one instant. Owns references to the original
/// Jolt shapes, never to bodies. A removed body can still occlude a ray.
class RaycastFrame
{
public:
    [[nodiscard]] std::optional<Math::Vec3> Origin(BodyId id) const;
    [[nodiscard]] RaycastHit Raycast(Math::Vec3 origin, Math::Vec3 direction,
        float distance, const QueryFilter& filter = {}) const;

private:
    friend class RigidBodyWorld;
    struct Impl;
    explicit RaycastFrame(const std::shared_ptr<Impl>& data) : m_data(data) {}
    std::shared_ptr<const Impl> m_data;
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
    /// The asset replaces desc.shape. Reject a mismatched manifest before creation.
    [[nodiscard]] BodyId AddAsset(RigidBodyDesc desc, const ColliderAsset& asset,
                                  ColliderVersion expected);
    /// Cook a static, upward-facing tile using the render grid's triangles.
    /// The world owns the mesh after creation. Use the same origin for all
    /// local positions and queries. RemoveBody releases the tile.
    [[nodiscard]] BodyId AddTerrain(const Math::HeightField& field,
        const Math::WorldOrigin& origin = {}, CollisionFilter filter = {}, std::uint32_t userData = 0);
    /// Endpoints must be distinct live bodies, at least one dynamic. Detach
    /// before changing either shape. Removing a body removes its joints.
    [[nodiscard]] JointId AddDistanceJoint(BodyId a, BodyId b, const DistanceJoint& desc);
    [[nodiscard]] JointId AddHingeJoint(BodyId a, BodyId b, const HingeJoint& desc);
    [[nodiscard]] JointId AddSwingTwistJoint(BodyId a, BodyId b, const SwingTwistJoint& desc);
    [[nodiscard]] JointId AddFixedJoint(BodyId a, BodyId b, const FixedJoint& desc);
    bool SetHingeMotor(JointId id, HingeMotor motor);
    [[nodiscard]] std::optional<JointState> GetJoint(JointId id) const;
    bool RemoveJoint(JointId id);
    /// Breaks across all fixed ticks in the latest Step or Advance.
    [[nodiscard]] std::span<const JointBreak> JointBreaks() const noexcept;
    /// Attach four simulated wheels to a dynamic box chassis. Removing the
    /// chassis unregisters the constraints and the physics step listener.
    bool InstallVehicle(BodyId chassis, const VehicleConfig& config = {});
    bool Drive(BodyId chassis, VehicleInput input);
    [[nodiscard]] std::optional<VehicleState> Vehicle(BodyId chassis) const;
    bool RemoveBody(BodyId id);
    [[nodiscard]] std::optional<BodyState> GetBody(BodyId id) const;
    [[nodiscard]] std::uint32_t BodyCount() const;
    /// Includes active dynamic and kinematic bodies, excludes static bodies.
    [[nodiscard]] std::uint32_t ActiveBodyCount() const;
    void OptimizeBroadPhase();

    /// Mutations take effect on the next fixed step. Sensors are sampled at
    /// discrete steps, including on bodies with continuous solid collision.
    bool SetCollisionFilter(BodyId id, CollisionFilter filter);
    bool SetTrigger(BodyId id, bool enabled);

    /// Read-only, on the owning thread. Queries see edits immediately. Invalid
    /// geometry or non-finite inputs throw std::invalid_argument, never a miss.
    /// All bodies or no frame. Capture on the simulation thread after Step.
    [[nodiscard]] std::optional<RaycastFrame> CaptureRayFrame(std::uint32_t maxBodies) const;
    /// Map a world point on a captured collider to the same point on its live pose.
    /// Use a frame from this world. Removed or replaced colliders have no mapping.
    [[nodiscard]] std::optional<Math::Vec3> ReprojectPoint(const RaycastFrame& frame,
        BodyId id, Math::Vec3 point) const;

    /// Directions need not be unit length. The ray excludes its far endpoint.
    /// From inside spheres/capsules it hits the exit, inside boxes it hits at 0.
    [[nodiscard]] RaycastHit Raycast(const Math::Vec3& origin, const Math::Vec3& direction,
        float maxDistance = 1000.f, const QueryFilter& filter = {}) const;

    /// Fixed orientation, world displacement. Includes both endpoints. At zero
    /// displacement only the initial pose is tested. The point is on the target.
    [[nodiscard]] ShapeCastHit ShapeCast(const CollisionShape& shape, const Math::Vec3& position,
        const Math::Quat& rotation, const Math::Vec3& displacement, const QueryFilter& filter = {}) const;
    /// Append every crossed body in fraction / BodyId order, including sensors
    /// and hits beyond the first solid. The caller decides where to stop.
    std::uint32_t ShapeCastAll(const CollisionShape& shape, const Math::Vec3& position,
        const Math::Quat& rotation, const Math::Vec3& displacement, std::vector<ShapeCastHit>& out,
        const QueryFilter& filter = {}) const;
    /// Ignore separating or tangential initial contacts, plus an optional support.
    [[nodiscard]] ShapeCastHit CastMotion(const CollisionShape& shape, const Math::Vec3& position,
        const Math::Quat& rotation, const Math::Vec3& displacement, const QueryFilter& filter = {},
        BodyId support = BodyId::kInvalid) const;

    /// Append hits ordered by BodyId, leaving the existing prefix intact.
    /// Overlaps include touching. Depths up to 1 micrometre count as touching.
    std::uint32_t Overlap(const CollisionShape& shape, const Math::Vec3& position,
        const Math::Quat& rotation, std::vector<BodyId>& out, const QueryFilter& filter = {}) const;
    std::uint32_t OverlapSphere(const Math::Vec3& centre, float radius, std::vector<BodyId>& out,
        const QueryFilter& filter = {}) const;
    std::uint32_t Penetrations(const CollisionShape& shape, const Math::Vec3& position,
        const Math::Quat& rotation, std::vector<Penetration>& out, const QueryFilter& filter = {}) const;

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
    /// Manual wake and sleep follow connected dynamic bodies, stopping at anchors.
    bool WakeBody(BodyId id);
    /// Rejects driven islands and groups containing a sleep-disabled body.
    bool SleepBody(BodyId id);

    void Step();
    /// At most 15 steps per call. beforeStep may issue commands, never recurse.
    int Advance(double seconds, const std::function<void(float)>& beforeStep = {});

private:
    BodyId AddCollider(const RigidBodyDesc& desc, const ColliderAsset* asset);
    void Simulate();
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace SagaEngine::Physics
