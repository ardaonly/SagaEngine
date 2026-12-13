// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <SagaEngine/Gameplay/ContactTracker.h>
#include <SagaEngine/Gameplay/CharacterMotor.h>
#include <SagaEngine/Math/Quat.h>
#include <SagaEngine/Math/Vec3.h>
#include <SagaEngine/Physics/PhysicsWorld.h>
#include <SagaEngine/Scripting/WorldStateScriptWorld.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace SagaRuntimeApp
{
class RuntimeWorld;

/// Simulates scene entities that have a Collider, on the gameplay thread.
///
/// Each fixed tick it brings the physics bodies in line with the world's
/// live state (new, removed, disabled or script-moved entities), steps the
/// physics world and writes the new position and rotation of every dynamic
/// body back into the entity's TransformComponent. Kinematic bodies follow their scene transform and push dynamic
/// bodies out of the way. Only root entities are simulated; a Collider on a
/// child entity is ignored.
///
/// A script can walk a root entity as a character: the move slides along
/// solid colliders instead of passing through them, using the entity's own
/// collider (a capsule when it has none) and never the entity's own body.
/// Capsules step up to the lesser of 30 cm and their radius. Call MoveCharacter
/// with zero displacement when idle to follow a moving kinematic support.
///
/// Once a script first asks what an entity touches, every tick also records
/// which colliders touch, triggers and resting bodies included.
class RuntimePhysicsSession final : public SagaEngine::Scripting::ISagaScriptPhysicsPort
{
public:
    using Vec3 = SagaEngine::Math::Vec3;

    /// Registers itself with `world`'s script world so script physics calls
    /// reach it, and unregisters on destruction.
    explicit RuntimePhysicsSession(RuntimeWorld& world);
    ~RuntimePhysicsSession() override;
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

    // ── ISagaScriptPhysicsPort ─────────────────────────────────────────

    [[nodiscard]] bool SetVector(SagaEngine::Scripting::ScriptEntityHandle entity,
        SagaEngine::Scripting::ScriptPhysicsVector kind,
        SagaEngine::Scripting::ScriptVector3 value) override;
    [[nodiscard]] std::optional<SagaEngine::Scripting::ScriptVector3> GetVector(
        SagaEngine::Scripting::ScriptEntityHandle entity,
        SagaEngine::Scripting::ScriptPhysicsVector kind) override;
    [[nodiscard]] bool ApplyForce(SagaEngine::Scripting::ScriptEntityHandle entity,
        SagaEngine::Scripting::ScriptForceMode mode,
        SagaEngine::Scripting::ScriptVector3 value) override;
    [[nodiscard]] std::optional<SagaEngine::Scripting::ISagaScriptPhysicsPort::RayHit> Raycast(
        SagaEngine::Scripting::ScriptVector3 origin, SagaEngine::Scripting::ScriptVector3 direction,
        float maxDistance, SagaEngine::Scripting::ScriptEntityHandle ignore) override;
    [[nodiscard]] std::vector<SagaEngine::Scripting::ScriptEntityHandle> Touching(
        SagaEngine::Scripting::ScriptEntityHandle entity) override;
    [[nodiscard]] std::optional<CharacterMove> MoveCharacter(
        SagaEngine::Scripting::ScriptEntityHandle entity,
        SagaEngine::Scripting::ScriptVector3 position,
        SagaEngine::Scripting::ScriptVector3 displacement) override;

private:
    using BodyId = SagaEngine::Physics::BodyId;

    struct Proxy
    {
        BodyId body = BodyId::kInvalid;
        /// Entity transform as physics last saw or wrote it; a difference
        /// means a script moved the entity.
        SagaEngine::Math::Vec3 position{};
        SagaEngine::Math::Quat rotation = SagaEngine::Math::Quat::Identity();
        SagaEngine::Math::Vec3 scale = SagaEngine::Math::Vec3::One();
        std::optional<SagaRuntime::Play::RuntimeCollider> collider;
        std::optional<SagaRuntime::Play::RuntimeRigidBody> rigidBody;
    };

    void Sync(double fixedDelta);
    void WriteBack();
    /// Records which colliders touch, as the bodies stand now.
    void UpdateContacts();
    [[nodiscard]] BodyId BodyOf(std::string_view entityId);
    [[nodiscard]] BodyId DynamicBodyOf(std::string_view entityId);
    [[nodiscard]] SagaEngine::Physics::PhysicsWorld& Physics();

    /// Entity id of a handle, or empty.
    [[nodiscard]] std::string_view IdOf(SagaEngine::Scripting::ScriptEntityHandle entity) const;

    RuntimeWorld& world_;
    std::optional<SagaEngine::Physics::PhysicsWorld> physics_;
    std::vector<Proxy> proxies_;  ///< Per world entity index.
    SagaEngine::Gameplay::ContactTracker contacts_;
    // Characters without colliders have no persistent physics proxy.
    std::unordered_map<std::size_t, SagaEngine::Gameplay::CharacterSupport> riders_;
    bool contactsWanted_ = false;  ///< Set by the first Touching query.
};
} // namespace SagaRuntimeApp
