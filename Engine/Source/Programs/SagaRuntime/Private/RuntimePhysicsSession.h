// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <SagaEngine/Math/Quat.h>
#include <SagaEngine/Math/Vec3.h>
#include <SagaEngine/Physics/PhysicsWorld.h>

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace SagaRuntimeApp
{
class RuntimeScriptWorld;

/// Simulates scene entities that have a Collider, on the gameplay thread.
///
/// Each fixed tick it brings the physics bodies in line with the scene
/// (new, removed, disabled or script-moved entities), steps the world and
/// writes the new position and rotation of every dynamic body back into the
/// scene. Kinematic bodies follow their scene transform and push dynamic
/// bodies out of the way. Only root entities are simulated; a Collider on a
/// child entity is ignored.
class RuntimePhysicsSession
{
public:
    using Vec3 = SagaEngine::Math::Vec3;

    /// Registers itself with `world` so script physics calls reach it, and
    /// unregisters on destruction.
    explicit RuntimePhysicsSession(RuntimeScriptWorld& world);
    ~RuntimePhysicsSession();
    RuntimePhysicsSession(const RuntimePhysicsSession&) = delete;
    RuntimePhysicsSession& operator=(const RuntimePhysicsSession&) = delete;

    /// Syncs, steps by `fixedDelta` seconds and writes results back.
    void Tick(double fixedDelta);
    void Reset() noexcept;

    [[nodiscard]] std::size_t BodyCount() const noexcept;

    // ── Commands for scripts, by entity id ─────────────────────────────
    // Getters fail when the entity has no simulated body; the commands also
    // fail for static and kinematic bodies, which only move with the scene.

    [[nodiscard]] bool SetVelocity(std::string_view entityId, const Vec3& velocity);
    [[nodiscard]] std::optional<Vec3> GetVelocity(std::string_view entityId);
    [[nodiscard]] std::optional<Vec3> GetAngularVelocity(std::string_view entityId);
    [[nodiscard]] bool SetAngularVelocity(std::string_view entityId, const Vec3& radiansPerSecond);
    /// Force in newtons, applied over the next step.
    [[nodiscard]] bool AddForce(std::string_view entityId, const Vec3& force);
    /// Instant change of momentum (N·s); a jump or a hit.
    [[nodiscard]] bool AddImpulse(std::string_view entityId, const Vec3& impulse);
    [[nodiscard]] bool AddTorque(std::string_view entityId, const Vec3& torque);

    struct RayHit
    {
        std::string entityId;
        Vec3 point{};
        Vec3 normal{};
        float distance = 0.0f;
    };
    /// Closest collider hit along the ray, skipping `ignoreEntityId` and,
    /// unless asked for, trigger colliders.
    [[nodiscard]] std::optional<RayHit> Raycast(const Vec3& origin, const Vec3& direction,
        float maxDistance, std::string_view ignoreEntityId = {}, bool includeTriggers = false);

private:
    using BodyId = SagaEngine::Physics::BodyId;

    struct Proxy
    {
        BodyId body = BodyId::kInvalid;
        /// Scene transform as physics last saw or wrote it; a difference
        /// means a script moved the entity.
        std::array<double, 3> position{};
        std::array<double, 4> rotation{0.0, 0.0, 0.0, 1.0};
        std::array<double, 3> scale{1.0, 1.0, 1.0};
        std::optional<SagaRuntime::Play::RuntimeCollider> collider;
        std::optional<SagaRuntime::Play::RuntimeRigidBody> rigidBody;
    };

    void Sync(double fixedDelta);
    void WriteBack();
    [[nodiscard]] BodyId BodyOf(std::string_view entityId);
    [[nodiscard]] BodyId DynamicBodyOf(std::string_view entityId);
    [[nodiscard]] SagaEngine::Physics::PhysicsWorld& Physics();

    RuntimeScriptWorld& world_;
    std::optional<SagaEngine::Physics::PhysicsWorld> physics_;
    std::vector<Proxy> proxies_;  ///< Per scene entity index.
};
} // namespace SagaRuntimeApp
