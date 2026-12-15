// SPDX-License-Identifier: MPL-2.0
#include "RuntimePhysicsSession.h"

#include "RuntimeScriptSession.h"

#include <SagaEngine/Gameplay/CharacterMotor.h>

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

/// The rotation as a unit quaternion; identity when it cannot be normalized.
[[nodiscard]] Quat Normalized(const Quat& q) noexcept
{
    const float lengthSq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    return lengthSq > 1.0e-12f && std::isfinite(lengthSq) ? q.Normalized() : Quat::Identity();
}

/// The collider's shape in body space, scaled by the entity's scale.
[[nodiscard]] Physics::CollisionShape MakeShape(const Play::RuntimeCollider& collider,
                                                const Vec3& scale) noexcept
{
    const float sx = static_cast<float>(collider.size[0] * std::fabs(static_cast<double>(scale.x)));
    const float sy = static_cast<float>(collider.size[1] * std::fabs(static_cast<double>(scale.y)));
    const float sz = static_cast<float>(collider.size[2] * std::fabs(static_cast<double>(scale.z)));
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
    shape.offset = {static_cast<float>(collider.center[0] * scale.x),
                    static_cast<float>(collider.center[1] * scale.y),
                    static_cast<float>(collider.center[2] * scale.z)};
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

RuntimePhysicsSession::RuntimePhysicsSession(RuntimeWorld& world) : world_(world)
{
    world_.Script().AttachPhysics(this);
}

RuntimePhysicsSession::~RuntimePhysicsSession()
{
    world_.Script().AttachPhysics(nullptr);
}

void RuntimePhysicsSession::Reset() noexcept
{
    physics_.reset();
    proxies_.clear();
    riders_.clear();
    contacts_.Reset();
    contactsWanted_ = false;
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
    if (contactsWanted_) UpdateContacts();
}

void RuntimePhysicsSession::UpdateContacts()
{
    auto& physics = Physics();
    std::vector<SagaEngine::Gameplay::ContactBody> bodies;
    for (std::size_t i = 0; i < proxies_.size(); ++i)
    {
        const Proxy& proxy = proxies_[i];
        const auto* body = physics.GetBody(proxy.body);
        if (body == nullptr || !proxy.collider) continue;
        bodies.push_back({static_cast<std::uint32_t>(i), MakeShape(*proxy.collider, proxy.scale),
                          body->position, body->rotation});
    }
    contacts_.Update(bodies);
}

std::vector<Scripting::ScriptEntityHandle> RuntimePhysicsSession::Touching(
    const Scripting::ScriptEntityHandle entity)
{
    const auto index = world_.IndexOf(entity);
    if (!index) return {};
    if (!contactsWanted_)
    {
        contactsWanted_ = true;
        UpdateContacts();
    }
    std::vector<Scripting::ScriptEntityHandle> handles;
    for (const auto other : contacts_.TouchingOf(static_cast<std::uint32_t>(*index)))
        handles.push_back(RuntimeWorld::HandleAt(other));
    return handles;
}

std::optional<Scripting::ISagaScriptPhysicsPort::CharacterMove> RuntimePhysicsSession::MoveCharacter(
    const Scripting::ScriptEntityHandle entity, const Scripting::ScriptVector3 position,
    const Scripting::ScriptVector3 displacement)
{
    const auto index = world_.IndexOf(entity);
    if (!index) return std::nullopt;
    // Children move with their parent; their position is not in world space.
    if (*index >= world_.Definitions().size() || world_.Script().Parent(entity).IsValid())
        return std::nullopt;
    auto& physics = Physics();

    SagaEngine::Gameplay::CharacterMoveSettings settings;
    // A standing person's size when the entity has no collider of its own.
    Physics::CollisionShape shape = Physics::CollisionShape::Capsule(0.35F, 0.55F);
    if (*index < proxies_.size())
    {
        const Proxy& proxy = proxies_[*index];
        settings.self = proxy.body;
        if (proxy.collider && !proxy.collider->isTrigger)
            shape = MakeShape(*proxy.collider, proxy.scale);
    }
    if (shape.type == Physics::ShapeType::Capsule)
        settings.maxStepHeight = std::min(0.30F, shape.params.x);
    if (const auto rider = riders_.find(*index); rider != riders_.end())
        settings.support = rider->second;
    const auto result = SagaEngine::Gameplay::MoveCharacter(physics, shape,
        Vec3{position.x, position.y, position.z},
        Vec3{displacement.x, displacement.y, displacement.z}, settings);
    if (result.support.body == BodyId::kInvalid) riders_.erase(*index);
    else riders_[*index] = result.support;
    CharacterMove move;
    move.position = {result.position.x, result.position.y, result.position.z};
    move.groundNormal = {result.groundNormal.x, result.groundNormal.y, result.groundNormal.z};
    move.grounded = result.grounded;
    move.hitWall = result.hitWall;
    move.hitCeiling = result.hitCeiling;
    move.crushed = result.crushed;
    return move;
}

void RuntimePhysicsSession::Sync(const double fixedDelta)
{
    auto& physics = *physics_;
    const auto& entities = world_.Definitions();
    proxies_.resize(std::max(proxies_.size(), entities.size()));
    std::erase_if(riders_, [&](const auto& rider) {
        const auto i = rider.first;
        return i >= entities.size() || !world_.IsActive(i) ||
               world_.Script().Parent(RuntimeWorld::HandleAt(i)).IsValid();
    });

    for (std::size_t i = 0; i < proxies_.size(); ++i)
    {
        Proxy& proxy = proxies_[i];
        const RuntimeEntityDefinition* entity = i < entities.size() ? &entities[i] : nullptr;
        const SagaEngine::Math::Transform* live = entity != nullptr ? world_.LocalTransform(i) : nullptr;
        const bool simulated = live != nullptr && world_.IsActive(i) &&
            entity->collider.has_value() &&
            !world_.Script().Parent(RuntimeWorld::HandleAt(i)).IsValid();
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

        const auto& transform = *live;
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
            desc.position = transform.position;
            desc.rotation = Normalized(transform.rotation);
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
            const Vec3 target = transform.position;
            if (proxy.rotation != transform.rotation)
                physics.SetTransform(proxy.body, body->position, Normalized(transform.rotation));
            physics.SetLinearVelocity(proxy.body,
                moved ? (target - body->position) * static_cast<float>(1.0 / fixedDelta) : Vec3{});
        }
        else if (moved)
        {
            // A script teleported the entity; dynamic bodies keep their velocity.
            physics.SetTransform(proxy.body, transform.position, Normalized(transform.rotation));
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
        const auto handle = RuntimeWorld::HandleAt(i);
        const Scripting::ScriptVector3 position{body->position.x, body->position.y, body->position.z};
        const Scripting::ScriptQuaternion rotation{body->rotation.x, body->rotation.y,
                                                   body->rotation.z, body->rotation.w};
        auto& script = world_.Script();
        if (!script.SetPosition(handle, position).succeeded ||
            !script.SetRotation(handle, rotation).succeeded)
            continue;
        // Remember the stored values exactly, so the next sync sees no script move.
        const auto* transform = world_.LocalTransform(i);
        proxy.position = transform->position;
        proxy.rotation = transform->rotation;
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
    const auto& entities = world_.Definitions();
    if (body == nullptr || body->userData >= entities.size()) return std::nullopt;
    return RayHit{entities[body->userData].entityId, hit.point, hit.normal, hit.distance};
}

std::string_view RuntimePhysicsSession::IdOf(const Scripting::ScriptEntityHandle entity) const
{
    const auto index = world_.IndexOf(entity);
    return index ? std::string_view(world_.Definitions()[*index].entityId) : std::string_view{};
}

bool RuntimePhysicsSession::SetVector(const Scripting::ScriptEntityHandle entity,
    const Scripting::ScriptPhysicsVector kind, const Scripting::ScriptVector3 value)
{
    const Vec3 vector{value.x, value.y, value.z};
    const auto id = IdOf(entity);
    return kind == Scripting::ScriptPhysicsVector::Velocity
        ? SetVelocity(id, vector) : SetAngularVelocity(id, vector);
}

std::optional<Scripting::ScriptVector3> RuntimePhysicsSession::GetVector(
    const Scripting::ScriptEntityHandle entity, const Scripting::ScriptPhysicsVector kind)
{
    const auto id = IdOf(entity);
    const auto value = kind == Scripting::ScriptPhysicsVector::Velocity
        ? GetVelocity(id) : GetAngularVelocity(id);
    if (!value) return std::nullopt;
    return Scripting::ScriptVector3{value->x, value->y, value->z};
}

bool RuntimePhysicsSession::ApplyForce(const Scripting::ScriptEntityHandle entity,
    const Scripting::ScriptForceMode mode, const Scripting::ScriptVector3 value)
{
    const Vec3 vector{value.x, value.y, value.z};
    const auto id = IdOf(entity);
    switch (mode)
    {
    case Scripting::ScriptForceMode::Force: return AddForce(id, vector);
    case Scripting::ScriptForceMode::Impulse: return AddImpulse(id, vector);
    case Scripting::ScriptForceMode::Torque: return AddTorque(id, vector);
    }
    return false;
}

std::optional<Scripting::ISagaScriptPhysicsPort::RayHit> RuntimePhysicsSession::Raycast(
    const Scripting::ScriptVector3 origin, const Scripting::ScriptVector3 direction,
    const float maxDistance, const Scripting::ScriptEntityHandle ignore)
{
    const auto hit = Raycast(Vec3{origin.x, origin.y, origin.z},
        Vec3{direction.x, direction.y, direction.z}, maxDistance, IdOf(ignore));
    if (!hit) return std::nullopt;
    return Scripting::ISagaScriptPhysicsPort::RayHit{world_.Handle(hit->entityId),
        {hit->point.x, hit->point.y, hit->point.z},
        {hit->normal.x, hit->normal.y, hit->normal.z}, hit->distance};
}

} // namespace SagaRuntimeApp
