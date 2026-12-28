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
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace SagaRuntimeApp
{
class RuntimeWorld;
class RuntimePhysics2D;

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
///
/// A 2D scene's physics runs on Box2D instead (RuntimePhysics2D), with the
/// same rules; this session hands it every call. Its colliders can then be
/// polygons and edges too, and one-way platforms.
///
/// Scripts can also change a body's settings (the physics package): its
/// gravity, whether it is frozen, its collision layers and whether it rests.
/// Those settings outlive a body rebuilt for a changed collider. A frozen
/// dynamic body is rebuilt as a kinematic one on the next tick, so it holds
/// still and moves only with its transform; unfreezing rebuilds it dynamic.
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
    /// A 2D scene's joints that hold now; 0 in a 3D scene.
    [[nodiscard]] std::size_t JointCount() const noexcept;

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
    [[nodiscard]] bool SetBodySetting(SagaEngine::Scripting::ScriptEntityHandle entity,
        SagaEngine::Scripting::ScriptBodySetting setting, double value) override;
    [[nodiscard]] std::optional<double> GetBodySetting(SagaEngine::Scripting::ScriptEntityHandle entity,
        SagaEngine::Scripting::ScriptBodySetting setting) override;
    [[nodiscard]] bool ApplyForceAtPoint(SagaEngine::Scripting::ScriptEntityHandle entity,
        SagaEngine::Scripting::ScriptForceMode mode, SagaEngine::Scripting::ScriptVector3 value,
        SagaEngine::Scripting::ScriptVector3 point) override;
    [[nodiscard]] std::optional<std::vector<SagaEngine::Scripting::ScriptEntityHandle>> OverlapSphere(
        SagaEngine::Scripting::ScriptVector3 centre, float radius, std::uint32_t layers,
        SagaEngine::Scripting::ScriptEntityHandle ignore) override;
    [[nodiscard]] std::optional<SagaEngine::Scripting::ISagaScriptPhysicsPort::RayHit> RaycastLayers(
        SagaEngine::Scripting::ScriptVector3 origin, SagaEngine::Scripting::ScriptVector3 direction,
        float maxDistance, SagaEngine::Scripting::ScriptEntityHandle ignore, std::uint32_t layers) override;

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
        bool frozen = false;  ///< Built kinematic because a script froze it.
    };

    /// Settings a script changed, kept per entity index across rebuilds.
    struct BodyOverrides
    {
        std::optional<float> gravityScale;
        std::optional<std::uint32_t> layers;
        std::optional<std::uint32_t> collidesWith;
        bool frozen = false;
    };

    /// Makes the physics world, planar for a 2D scene.
    void Create();
    void Sync(double fixedDelta);
    void WriteBack();
    /// Records which colliders touch, as the bodies stand now.
    void UpdateContacts();
    [[nodiscard]] BodyId BodyOf(std::string_view entityId);
    [[nodiscard]] BodyId DynamicBodyOf(std::string_view entityId);
    /// The body of a script handle, without the detour through its string id.
    [[nodiscard]] BodyId BodyAt(SagaEngine::Scripting::ScriptEntityHandle entity);
    [[nodiscard]] BodyId DynamicBodyAt(SagaEngine::Scripting::ScriptEntityHandle entity);
    [[nodiscard]] std::optional<SagaEngine::Scripting::ISagaScriptPhysicsPort::RayHit> CastRay(
        const Vec3& origin, const Vec3& direction, float maxDistance, BodyId ignore, std::uint32_t layers);
    /// Whether something solid is just below the body of entity `index`.
    [[nodiscard]] bool Grounded(std::size_t index, BodyId id);
    [[nodiscard]] SagaEngine::Physics::PhysicsWorld& Physics();

    /// Entity id of a handle, or empty.
    [[nodiscard]] std::string_view IdOf(SagaEngine::Scripting::ScriptEntityHandle entity) const;

    RuntimeWorld& world_;
    /// Set for a 2D scene; then it does all the work.
    std::unique_ptr<RuntimePhysics2D> flat_;
    std::optional<SagaEngine::Physics::PhysicsWorld> physics_;
    std::vector<Proxy> proxies_;  ///< Per world entity index.
    std::vector<BodyOverrides> overrides_;  ///< Per world entity index, grown on demand.
    SagaEngine::Gameplay::ContactTracker contacts_;
    // Characters without colliders have no persistent physics proxy.
    std::unordered_map<std::size_t, SagaEngine::Gameplay::CharacterSupport> riders_;
    bool contactsWanted_ = false;  ///< Set by the first Touching query.
};
} // namespace SagaRuntimeApp
