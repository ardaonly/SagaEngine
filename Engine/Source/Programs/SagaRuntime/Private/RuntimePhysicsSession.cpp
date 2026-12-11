// SPDX-License-Identifier: MPL-2.0
#include "RuntimePhysicsSession.h"

#include "RuntimeScriptSession.h"

#include <algorithm>
#include <cmath>

namespace SagaRuntimeApp
{
namespace Play = SagaRuntime::Play;
namespace Physics = SagaEngine::Physics;
namespace Scripting = SagaEngine::Scripting;
using SagaEngine::Math::Quat;
using SagaEngine::Math::Vec3;

namespace
{

[[nodiscard]] Vec3 ToVec3(const std::array<double, 3>& value) noexcept
{
    return {static_cast<float>(value[0]), static_cast<float>(value[1]), static_cast<float>(value[2])};
}

[[nodiscard]] Quat ToQuat(const std::array<double, 4>& value) noexcept
{
    const Quat q{static_cast<float>(value[0]), static_cast<float>(value[1]),
                 static_cast<float>(value[2]), static_cast<float>(value[3])};
    const float lengthSq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    return lengthSq > 1.0e-12f && std::isfinite(lengthSq) ? q.Normalized() : Quat::Identity();
}

/// The collider's shape in body space, scaled by the entity's scale.
[[nodiscard]] Physics::CollisionShape MakeShape(const Play::RuntimeCollider& collider,
                                                const std::array<double, 3>& scale) noexcept
{
    const float sx = static_cast<float>(collider.size[0] * std::fabs(scale[0]));
    const float sy = static_cast<float>(collider.size[1] * std::fabs(scale[1]));
    const float sz = static_cast<float>(collider.size[2] * std::fabs(scale[2]));
    Physics::CollisionShape shape;
    if (collider.shape == "Sphere")
        shape = Physics::CollisionShape::Sphere(0.5f * std::max({sx, sy, sz}));
    else if (collider.shape == "Capsule")
    {
        const float radius = 0.5f * std::max(sx, sz);
        shape = Physics::CollisionShape::Capsule(radius, std::max(0.0f, 0.5f * sy - radius));
    }
    else
        shape = Physics::CollisionShape::Box(0.5f * sx, 0.5f * sy, 0.5f * sz);
    shape.offset = {static_cast<float>(collider.center[0] * scale[0]),
                    static_cast<float>(collider.center[1] * scale[1]),
                    static_cast<float>(collider.center[2] * scale[2])};
    return shape;
}

[[nodiscard]] Physics::BodyType TypeOf(const std::optional<Play::RuntimeRigidBody>& body) noexcept
{
    if (!body || body->bodyType == "Static") return Physics::BodyType::Static;
    return body->bodyType == "Kinematic" ? Physics::BodyType::Kinematic : Physics::BodyType::Dynamic;
}

} // namespace

Physics::PhysicsWorld& RuntimePhysicsSession::Physics()
{
    if (!physics_)
    {
        physics_.emplace();
        Sync(1.0 / 60.0);
    }
    return *physics_;
}

RuntimePhysicsSession::RuntimePhysicsSession(RuntimeScriptWorld& world) : world_(world)
{
    world_.AttachPhysics(this);
}

RuntimePhysicsSession::~RuntimePhysicsSession()
{
    world_.AttachPhysics(nullptr);
}

void RuntimePhysicsSession::Reset() noexcept
{
    physics_.reset();
    proxies_.clear();
}

std::size_t RuntimePhysicsSession::BodyCount() const noexcept
{
    return physics_ ? physics_->BodyCount() : 0;
}

void RuntimePhysicsSession::Tick(const double fixedDelta)
{
    if (!(fixedDelta > 0.0)) return;
    if (!physics_) physics_.emplace();
    Sync(fixedDelta);
    physics_->Step(static_cast<float>(fixedDelta));
    WriteBack();
}

void RuntimePhysicsSession::Sync(const double fixedDelta)
{
    auto& physics = *physics_;
    const auto& entities = world_.Scene().entities;
    proxies_.resize(std::max(proxies_.size(), entities.size()));

    for (std::size_t i = 0; i < proxies_.size(); ++i)
    {
        Proxy& proxy = proxies_[i];
        const Play::RuntimeSceneEntity* entity = i < entities.size() ? &entities[i] : nullptr;
        const bool simulated = entity != nullptr && entity->active && !world_.IsDestroyed(i) &&
            entity->collider.has_value() && !entity->parentEntityId.has_value();
        const auto drop = [&]
        {
            if (proxy.body != BodyId::kInvalid) physics.RemoveBody(proxy.body);
            proxy = Proxy{};
        };
        if (!simulated)
        {
            drop();
            continue;
        }

        const auto& transform = entity->transform;
        // A changed collider, body settings or scale rebuilds the body.
        if (proxy.body != BodyId::kInvalid &&
            (proxy.collider != entity->collider || proxy.rigidBody != entity->rigidBody ||
             proxy.scale != transform.scale))
            drop();

        if (proxy.body == BodyId::kInvalid)
        {
            const auto& collider = *entity->collider;
            Physics::RigidBodyDesc desc;
            desc.type = TypeOf(entity->rigidBody);
            desc.shape = MakeShape(collider, transform.scale);
            desc.position = ToVec3(transform.position);
            desc.rotation = ToQuat(transform.rotation);
            desc.friction = static_cast<float>(collider.friction);
            desc.restitution = static_cast<float>(collider.restitution);
            desc.isTrigger = collider.isTrigger;
            desc.collisionLayer = 1u << collider.layer;
            desc.userData = static_cast<std::uint32_t>(i);
            if (entity->rigidBody)
            {
                desc.mass = static_cast<float>(entity->rigidBody->mass);
                desc.linearDamping = static_cast<float>(entity->rigidBody->linearDamping);
                desc.angularDamping = static_cast<float>(entity->rigidBody->angularDamping);
                desc.gravityScale = static_cast<float>(entity->rigidBody->gravityScale);
                desc.fixedRotation = entity->rigidBody->fixedRotation;
            }
            proxy.body = physics.AddBody(desc);
            proxy.collider = entity->collider;
            proxy.rigidBody = entity->rigidBody;
            proxy.scale = transform.scale;
            proxy.position = transform.position;
            proxy.rotation = transform.rotation;
            continue;
        }

        const bool moved = proxy.position != transform.position || proxy.rotation != transform.rotation;
        const auto* body = physics.GetBody(proxy.body);
        if (body == nullptr) continue;
        if (body->type == Physics::BodyType::Kinematic)
        {
            // Move kinematic bodies by velocity, so what they bump into is pushed.
            const Vec3 target = ToVec3(transform.position);
            if (proxy.rotation != transform.rotation)
                physics.SetTransform(proxy.body, body->position, ToQuat(transform.rotation));
            physics.SetLinearVelocity(proxy.body,
                moved ? (target - body->position) * static_cast<float>(1.0 / fixedDelta) : Vec3{});
        }
        else if (moved)
        {
            // A script teleported the entity; dynamic bodies keep their velocity.
            physics.SetTransform(proxy.body, ToVec3(transform.position), ToQuat(transform.rotation));
        }
        proxy.position = transform.position;
        proxy.rotation = transform.rotation;
    }
}

void RuntimePhysicsSession::WriteBack()
{
    auto& physics = *physics_;
    for (std::size_t i = 0; i < proxies_.size(); ++i)
    {
        Proxy& proxy = proxies_[i];
        const auto* body = physics.GetBody(proxy.body);
        if (body == nullptr || body->type != Physics::BodyType::Dynamic || body->asleep) continue;
        const Scripting::ScriptEntityHandle handle{i + 1};
        const Scripting::ScriptVector3 position{body->position.x, body->position.y, body->position.z};
        const Scripting::ScriptQuaternion rotation{body->rotation.x, body->rotation.y,
                                                   body->rotation.z, body->rotation.w};
        if (!world_.SetPosition(handle, position).succeeded ||
            !world_.SetRotation(handle, rotation).succeeded)
            continue;
        // Remember the stored values exactly, so the next sync sees no script move.
        const auto& transform = world_.Scene().entities[i].transform;
        proxy.position = transform.position;
        proxy.rotation = transform.rotation;
    }
}

RuntimePhysicsSession::BodyId RuntimePhysicsSession::BodyOf(const std::string_view entityId)
{
    auto& physics = Physics();
    const auto handle = world_.Handle(entityId);
    if (!handle.IsValid()) return BodyId::kInvalid;
    const auto index = static_cast<std::size_t>(handle.value - 1);
    if (index >= proxies_.size()) Sync(1.0 / 60.0);
    if (index >= proxies_.size()) return BodyId::kInvalid;
    return physics.GetBody(proxies_[index].body) ? proxies_[index].body : BodyId::kInvalid;
}

RuntimePhysicsSession::BodyId RuntimePhysicsSession::DynamicBodyOf(const std::string_view entityId)
{
    const BodyId id = BodyOf(entityId);
    if (id == BodyId::kInvalid) return id;
    return physics_->GetBody(id)->type == Physics::BodyType::Dynamic ? id : BodyId::kInvalid;
}

bool RuntimePhysicsSession::SetVelocity(const std::string_view entityId, const Vec3& velocity)
{
    const BodyId id = DynamicBodyOf(entityId);
    if (id == BodyId::kInvalid) return false;
    physics_->SetLinearVelocity(id, velocity);
    return true;
}

std::optional<Vec3> RuntimePhysicsSession::GetVelocity(const std::string_view entityId)
{
    const BodyId id = BodyOf(entityId);
    if (id == BodyId::kInvalid) return std::nullopt;
    return physics_->GetBody(id)->velocity;
}

std::optional<Vec3> RuntimePhysicsSession::GetAngularVelocity(const std::string_view entityId)
{
    const BodyId id = BodyOf(entityId);
    if (id == BodyId::kInvalid) return std::nullopt;
    return physics_->GetBody(id)->angularVelocity;
}

bool RuntimePhysicsSession::SetAngularVelocity(const std::string_view entityId, const Vec3& radiansPerSecond)
{
    const BodyId id = DynamicBodyOf(entityId);
    if (id == BodyId::kInvalid) return false;
    physics_->SetAngularVelocity(id, radiansPerSecond);
    return true;
}

bool RuntimePhysicsSession::AddForce(const std::string_view entityId, const Vec3& force)
{
    const BodyId id = DynamicBodyOf(entityId);
    if (id == BodyId::kInvalid) return false;
    physics_->ApplyForce(id, force);
    return true;
}

bool RuntimePhysicsSession::AddImpulse(const std::string_view entityId, const Vec3& impulse)
{
    const BodyId id = DynamicBodyOf(entityId);
    if (id == BodyId::kInvalid) return false;
    physics_->ApplyImpulse(id, impulse);
    return true;
}

bool RuntimePhysicsSession::AddTorque(const std::string_view entityId, const Vec3& torque)
{
    const BodyId id = DynamicBodyOf(entityId);
    if (id == BodyId::kInvalid) return false;
    physics_->ApplyTorque(id, torque);
    return true;
}

std::optional<RuntimePhysicsSession::RayHit> RuntimePhysicsSession::Raycast(
    const Vec3& origin, const Vec3& direction, const float maxDistance,
    const std::string_view ignoreEntityId, const bool includeTriggers)
{
    auto& physics = Physics();
    if (proxies_.size() < world_.EntityCount()) Sync(1.0 / 60.0);
    Physics::QueryFilter filter;
    filter.includeTriggers = includeTriggers;
    if (!ignoreEntityId.empty()) filter.ignoreBody = BodyOf(ignoreEntityId);
    const auto hit = physics.Raycast(origin, direction, maxDistance, filter);
    if (!hit.Hit()) return std::nullopt;
    const auto* body = physics.GetBody(hit.body);
    const auto& entities = world_.Scene().entities;
    if (body == nullptr || body->userData >= entities.size()) return std::nullopt;
    return RayHit{entities[body->userData].entityId, hit.point, hit.normal, hit.distance};
}

} // namespace SagaRuntimeApp
