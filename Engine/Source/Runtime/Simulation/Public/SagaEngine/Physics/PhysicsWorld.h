// SPDX-License-Identifier: MPL-2.0
/// @file PhysicsWorld.h
/// @brief The simulation container — owns bodies, steps the sim, resolves collisions.
///
/// Layer  : SagaEngine / Physics
/// Purpose: PhysicsWorld is the public API for the physics subsystem.  It
///          owns the rigid bodies, runs broadphase + narrowphase each step,
///          solves contacts with friction and rotation, and answers queries.
///
/// Design rules:
///   - Single-threaded step.  The world is ticked at a fixed rate.
///   - Bodies live in a flat vector; a handle → slot table makes lookups
///     O(1). Removed slots are reused lowest first; handles never are.
///   - Broadphase is sort-and-sweep on the X axis, so thousands of bodies
///     cost O(n log n) instead of O(n²).
///   - Contact solving is sequential impulses with warm starting: up to four
///     points per touching pair, Coulomb friction on two tangents.
///   - Bodies that stay still fall asleep and cost nothing until something
///     touches them, a force is applied or they are moved.

#pragma once

#include "SagaEngine/Physics/PhysicsTypes.h"
#include "SagaEngine/Math/ConvexQuery.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace SagaEngine::Physics
{

/// Configuration for the physics simulation.
struct PhysicsWorldConfig
{
    float gravity          = kDefaultGravity;  ///< Y-axis gravity (m/s²).
    int   solverIterations = 8;                ///< Velocity solver iterations per step.
    float maxPenetration   = 0.01f;            ///< Allowed overlap before correction.
    float baumgarte        = 0.2f;             ///< Position correction strength.
    float maxCorrectionSpeed = 4.0f;           ///< Cap on push-out speed (m/s) for deep overlaps.
    bool  enableSleeping   = true;
    float sleepLinearSpeed  = 0.08f;           ///< m/s below which a body may sleep.
    float sleepAngularSpeed = 0.08f;           ///< rad/s below which a body may sleep.
    float timeToSleep       = 0.5f;            ///< Seconds still before sleeping.
    /// A 2D world: dynamic bodies move only on the X/Y plane, keeping the
    /// depth (Z) they have, and turn only around the Z axis.
    bool  planar            = false;
};

class PhysicsWorld
{
public:
    explicit PhysicsWorld(const PhysicsWorldConfig& cfg = {});
    ~PhysicsWorld() = default;

    // Non-copyable, moveable.
    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;
    PhysicsWorld(PhysicsWorld&&) noexcept = default;
    PhysicsWorld& operator=(PhysicsWorld&&) noexcept = default;

    // ── Body management ──────────────────────────────────────────────────────

    /// Add a body to the world.  Returns its handle.
    [[nodiscard]] BodyId AddBody(const RigidBodyDesc& desc);

    /// Remove a body (slot reused later).
    void RemoveBody(BodyId id);

    /// Get mutable body state.  Returns nullptr if id is invalid/removed.
    /// Writing position/velocity directly does not wake a sleeping body;
    /// prefer the setters below.
    [[nodiscard]] RigidBody*       GetBody(BodyId id) noexcept;
    [[nodiscard]] const RigidBody* GetBody(BodyId id) const noexcept;

    /// Set the position of a kinematic body directly (teleport).
    void SetKinematicTarget(BodyId id, const Math::Vec3& position);

    /// Teleport any body. Wakes it and the bodies it touched.
    void SetTransform(BodyId id, const Math::Vec3& position, const Math::Quat& rotation);

    void SetLinearVelocity(BodyId id, const Math::Vec3& velocity);
    void SetAngularVelocity(BodyId id, const Math::Vec3& angularVelocity);

    /// Apply a force (in Newtons) to a dynamic body for this step.
    void ApplyForce(BodyId id, const Math::Vec3& force);

    /// Apply a force at a world-space point; produces torque too.
    void ApplyForceAtPoint(BodyId id, const Math::Vec3& force, const Math::Vec3& point);

    /// Apply a torque (N·m) for this step.
    void ApplyTorque(BodyId id, const Math::Vec3& torque);

    /// Apply an instantaneous impulse (velocity change = impulse * invMass).
    void ApplyImpulse(BodyId id, const Math::Vec3& impulse);

    /// Apply an impulse at a world-space point; changes spin too.
    void ApplyImpulseAtPoint(BodyId id, const Math::Vec3& impulse, const Math::Vec3& point);

    /// Wake a sleeping body.
    void WakeBody(BodyId id);

    // ── Simulation ───────────────────────────────────────────────────────────

    /// Advance the simulation by dt seconds.  Typical call: Step(1/60).
    void Step(float dt);

    // ── Queries ──────────────────────────────────────────────────────────────

    /// Return the nearest hit strictly below maxDistance in world units, including triggers.
    /// Direction need not be unit length. From inside a sphere or capsule the
    /// hit is the exit surface. From inside a box the distance is zero.
    [[nodiscard]] RaycastHit Raycast(const Math::Vec3& origin,
                                      const Math::Vec3& direction,
                                      float maxDistance = 1000.0f) const;

    /// Same distance rules as above, restricted to bodies allowed by the filter.
    [[nodiscard]] RaycastHit Raycast(const Math::Vec3& origin,
                                      const Math::Vec3& direction,
                                      float maxDistance,
                                      const QueryFilter& filter) const;

    /// Bodies whose shape overlaps the sphere. Appends to `out`; returns count added.
    std::uint32_t OverlapSphere(const Math::Vec3& centre,
                                float radius,
                                std::vector<BodyId>& out,
                                const QueryFilter& filter = {}) const;

    /// Moves `shape` from `position` along `displacement` and returns the first
    /// body in the way. A body the shape starts inside is a hit at fraction 0.
    [[nodiscard]] ShapeCastHit ShapeCast(const CollisionShape& shape,
                                         const Math::Vec3& position,
                                         const Math::Quat& rotation,
                                         const Math::Vec3& displacement,
                                         const QueryFilter& filter = {}) const;

    /// Motion sweep after resolving penetration. Ignores initial tangential
    /// and separating contacts. A rider may also exclude its moving support
    /// without losing the query filter's self exclusion.
    [[nodiscard]] ShapeCastHit CastMotion(const CollisionShape& shape,
        const Math::Vec3& position, const Math::Quat& rotation, const Math::Vec3& displacement,
        const QueryFilter& filter = {}, BodyId support = BodyId::kInvalid) const;

    /// Bodies `shape` overlaps at `position`, each with the push that would
    /// separate them. Appends to `out`; returns count added.
    std::uint32_t Penetrations(const CollisionShape& shape,
                               const Math::Vec3& position,
                               const Math::Quat& rotation,
                               std::vector<Penetration>& out,
                               const QueryFilter& filter = {}) const;

    /// Append bodies touching the convex hull of world-space points.
    /// Returns the number added. Invalid input or an inconclusive query
    /// returns nullopt and leaves the previous contents of out intact.
    [[nodiscard]] std::optional<std::uint32_t> OverlapConvex(
        std::span<const Math::Vec3> vertices, std::vector<BodyId>& out,
        const QueryFilter& filter = {}) const;

    // ── Diagnostics ──────────────────────────────────────────────────────────

    [[nodiscard]] std::uint32_t BodyCount()    const noexcept { return m_activeCount; }
    [[nodiscard]] std::uint32_t SleepingBodyCount() const noexcept;
    [[nodiscard]] std::uint32_t ContactCount() const noexcept { return static_cast<std::uint32_t>(m_contacts.size()); }
    [[nodiscard]] std::uint32_t BroadphasePairCount() const noexcept { return static_cast<std::uint32_t>(m_pairs.size()); }
    [[nodiscard]] float         LastStepMs()   const noexcept { return m_lastStepMs; }

    /// True if a sweep failed or the step exhausted its 32 impact passes.
    /// Unresolved solid candidates keep their last safe translation in that case.
    [[nodiscard]] bool ContinuousStepLimited() const noexcept { return m_continuousLimited; }

    /// Access the contact list from the last Step() for event processing.
    /// One entry per pair including swept impacts and trigger crossings.
    /// Linear CCD holds orientation fixed. Rotation is integrated once at
    /// the end of the step. Teleports are not swept.
    [[nodiscard]] const std::vector<Contact>& GetContacts() const noexcept { return m_contacts; }

    /// Up to four solver points for one touching pair, plus the solver's
    /// per-point scratch data. Internal; public only so the implementation
    /// file can name it.
    struct Manifold
    {
        std::uint32_t slotA = 0;
        std::uint32_t slotB = 0;
        std::uint32_t contactIndex = 0;            ///< Entry in GetContacts().
        Math::Vec3    normal{ 0.0f, 1.0f, 0.0f };  ///< A → B.
        Math::Vec3    tangents[2]{};
        float         friction = 0.5f;
        float         restitution = 0.0f;
        std::uint32_t pointCount = 0;
        Math::Vec3    points[4]{};
        float         depths[4]{};
        Math::Vec3    rA[4]{};
        Math::Vec3    rB[4]{};
        float         normalMass[4]{};
        float         tangentMass[4][2]{};
        float         velocityBias[4]{};
        float         normalImpulse[4]{};
        float         tangentImpulse[4][2]{};
    };

private:
    struct CachedPoint
    {
        Math::Vec3 point{};
        float normalImpulse = 0.0f;
        float tangentImpulse[2]{};
    };
    struct CachedManifold
    {
        std::uint32_t count = 0;
        CachedPoint   points[4]{};
        std::uint64_t stepIndex = 0;
    };

    void IntegrateVelocities(float dt);
    void Broadphase(float sweepTime = 0.f);
    void AdvanceContinuous(float dt);
    void Narrowphase();
    void SolveContacts(float dt);
    void IntegratePositions(float dt);
    void UpdateSleep(float dt);
    /// Planar worlds: drops motion along Z and every turn but the one around Z.
    void KeepOnPlane() noexcept;
    void WakeSlot(std::uint32_t slot) noexcept;
    void WakeOverlapping(std::uint32_t slot);
    void ComputeInertia(std::uint32_t slot) noexcept;
    [[nodiscard]] std::int64_t SlotOf(BodyId id) const noexcept;

    PhysicsWorldConfig       m_config;
    std::vector<RigidBody>   m_bodies;
    std::unordered_map<BodyId, std::uint32_t> m_slotOfId;  ///< Live handles only.
    std::vector<std::uint32_t> m_freeSlots;
    std::vector<std::array<float, 9>> m_invInertiaWorld;  ///< Per slot, row-major.
    std::vector<std::uint8_t> m_wakeTouching;  ///< Per slot: moved by hand, wake what it touches.
    std::vector<Contact>     m_contacts;
    std::vector<Manifold>    m_manifolds;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> m_pairs;  ///< Broadphase output (slots).
    std::vector<std::pair<std::uint32_t, std::uint32_t>> m_continuousPairs;
    struct Impact
    {
        std::uint32_t i, j;
        Math::ConvexSweep hit;
    };
    std::vector<Impact> m_impacts;
    std::vector<bool> m_held;
    bool m_continuousLimited = false;
    std::vector<Math::Vec3>  m_aabbMin;      ///< Per slot, rebuilt each step.
    std::vector<Math::Vec3>  m_aabbMax;
    std::vector<std::uint32_t> m_sweep;      ///< Slots sorted by AABB min x.
    std::unordered_map<std::uint64_t, CachedManifold> m_contactCache;  ///< Warm-start impulses.
    std::uint32_t            m_nextId      = 1;
    std::uint32_t            m_activeCount = 0;
    std::uint64_t            m_stepIndex   = 0;
    float                    m_lastStepMs  = 0.0f;
};

} // namespace SagaEngine::Physics
