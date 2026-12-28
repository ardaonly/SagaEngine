// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <SagaEngine/Math/Quat.h>
#include <SagaEngine/Math/Vec3.h>
#include <SagaEngine/Physics/Physics2DWorld.h>
#include <SagaEngine/Scripting/WorldStateScriptWorld.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace SagaRuntimeApp
{
class RuntimeWorld;

/// The physics of a 2D scene, on Box2D. RuntimePhysicsSession hands every
/// call to it when its world is 2D, so the game loop, scripts and tests see
/// one physics session either way.
///
/// It keeps the same rules as the 3D session: root entities with a Collider
/// are simulated, kinematic bodies follow their transform and push dynamic
/// ones, a script's move teleports a body, and what a script changed about
/// a body outlives the body being rebuilt. Bodies move on the X/Y plane and
/// turn only around Z; an entity's depth (Z) and any tilt it was given stay
/// as they are.
class RuntimePhysics2D final
{
public:
    using Vec3 = SagaEngine::Math::Vec3;
    using Handle = SagaEngine::Scripting::ScriptEntityHandle;
    using ScriptVector3 = SagaEngine::Scripting::ScriptVector3;
    using PortRayHit = SagaEngine::Scripting::ISagaScriptPhysicsPort::RayHit;
    using CharacterMove = SagaEngine::Scripting::ISagaScriptPhysicsPort::CharacterMove;

    explicit RuntimePhysics2D(RuntimeWorld& world);

    void Tick(double fixedDelta);
    void Reset() noexcept;
    [[nodiscard]] std::size_t BodyCount() const noexcept;
    /// The scene's joints that hold now; broken ones are gone.
    [[nodiscard]] std::size_t JointCount() const noexcept;

    [[nodiscard]] bool SetVelocity(std::string_view entityId, const Vec3& velocity);
    [[nodiscard]] std::optional<Vec3> GetVelocity(std::string_view entityId);
    [[nodiscard]] std::optional<Vec3> GetAngularVelocity(std::string_view entityId);
    [[nodiscard]] bool SetAngularVelocity(std::string_view entityId, const Vec3& radiansPerSecond);
    [[nodiscard]] bool AddForce(std::string_view entityId, const Vec3& force);
    [[nodiscard]] bool AddImpulse(std::string_view entityId, const Vec3& impulse);
    [[nodiscard]] bool AddTorque(std::string_view entityId, const Vec3& torque);

    struct RayHit
    {
        std::string entityId;
        Vec3 point{};
        Vec3 normal{};
        float distance = 0.0f;
    };
    [[nodiscard]] std::optional<RayHit> Raycast(const Vec3& origin, const Vec3& direction,
        float maxDistance, std::string_view ignoreEntityId, bool includeTriggers);

    [[nodiscard]] bool SetVector(Handle entity, SagaEngine::Scripting::ScriptPhysicsVector kind,
        ScriptVector3 value);
    [[nodiscard]] std::optional<ScriptVector3> GetVector(Handle entity,
        SagaEngine::Scripting::ScriptPhysicsVector kind);
    [[nodiscard]] bool ApplyForce(Handle entity, SagaEngine::Scripting::ScriptForceMode mode,
        ScriptVector3 value);
    [[nodiscard]] bool ApplyForceAtPoint(Handle entity, SagaEngine::Scripting::ScriptForceMode mode,
        ScriptVector3 value, ScriptVector3 point);
    [[nodiscard]] std::optional<PortRayHit> Raycast(ScriptVector3 origin, ScriptVector3 direction,
        float maxDistance, Handle ignore);
    [[nodiscard]] std::optional<PortRayHit> RaycastLayers(ScriptVector3 origin,
        ScriptVector3 direction, float maxDistance, Handle ignore, std::uint32_t layers);
    [[nodiscard]] std::vector<Handle> Touching(Handle entity);
    [[nodiscard]] std::optional<CharacterMove> MoveCharacter(Handle entity, ScriptVector3 position,
        ScriptVector3 displacement);
    [[nodiscard]] bool SetBodySetting(Handle entity, SagaEngine::Scripting::ScriptBodySetting setting,
        double value);
    [[nodiscard]] std::optional<double> GetBodySetting(Handle entity,
        SagaEngine::Scripting::ScriptBodySetting setting);
    [[nodiscard]] std::optional<std::vector<Handle>> OverlapSphere(ScriptVector3 centre, float radius,
        std::uint32_t layers, Handle ignore);

private:
    using BodyId = SagaEngine::Physics::Body2DId;

    struct Proxy
    {
        BodyId body = BodyId::kInvalid;
        /// Entity transform as physics last saw or wrote it; a difference
        /// means a script moved the entity.
        Vec3 position{};
        SagaEngine::Math::Quat rotation = SagaEngine::Math::Quat::Identity();
        Vec3 scale = Vec3::One();
        /// The rotation the body was made with and its turn around Z, so a
        /// turn written back keeps any tilt the entity had.
        SagaEngine::Math::Quat baseRotation = SagaEngine::Math::Quat::Identity();
        float baseAngle = 0.0f;
        std::optional<SagaRuntime::Play::RuntimeCollider> collider;
        std::optional<SagaRuntime::Play::RuntimeRigidBody> rigidBody;
        bool frozen = false;
    };

    struct BodyOverrides
    {
        std::optional<float> gravityScale;
        std::optional<std::uint32_t> layers;
        std::optional<std::uint32_t> collidesWith;
        bool frozen = false;
    };

    /// The body a character stood on and where that body was, so a moving
    /// platform carries what stands on it.
    struct Rider
    {
        BodyId ground = BodyId::kInvalid;
        SagaEngine::Physics::Vec2f at{};
    };

    /// A scene joint as it was last made: the bodies at each end. A broken
    /// joint stays broken until the scene starts again.
    struct JointLink
    {
        SagaEngine::Physics::Joint2DId joint = SagaEngine::Physics::Joint2DId::kInvalid;
        BodyId bodyA = BodyId::kInvalid;
        BodyId bodyB = BodyId::kInvalid;
        bool broken = false;
    };

    void Create();
    void Sync(double fixedDelta);
    /// Makes each scene joint whose ends have bodies, and makes it again
    /// when a body was rebuilt.
    void Connect();
    void WriteBack();
    [[nodiscard]] SagaEngine::Physics::Physics2DWorld& Physics();
    [[nodiscard]] BodyId BodyAt(Handle entity);
    [[nodiscard]] BodyId DynamicBodyAt(Handle entity);
    [[nodiscard]] BodyId BodyOf(std::string_view entityId);
    [[nodiscard]] Handle HandleOf(BodyId id) const;
    [[nodiscard]] std::optional<PortRayHit> CastRay(const Vec3& origin, const Vec3& direction,
        float maxDistance, BodyId ignore, std::uint32_t layers, bool includeTriggers);

    RuntimeWorld& world_;
    std::optional<SagaEngine::Physics::Physics2DWorld> physics_;
    std::vector<Proxy> proxies_;            ///< Per world entity index.
    std::vector<BodyOverrides> overrides_;  ///< Per world entity index, grown on demand.
    std::unordered_map<std::size_t, Rider> riders_;
    /// By entity index times kMaxJoints2DPerEntity plus the joint's place.
    std::unordered_map<std::size_t, JointLink> joints_;
};
} // namespace SagaRuntimeApp
