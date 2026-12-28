// SPDX-License-Identifier: MPL-2.0
#include "RuntimePhysicsSession.h"

#include "RuntimePhysics2D.h"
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
        Create();
        Sync(1.0 / 60.0);
    }
    return *physics_;
}

void RuntimePhysicsSession::Create()
{
    // A 2D scene keeps its bodies on the X/Y plane it is drawn on.
    Physics::PhysicsWorldConfig config;
    config.planar = world_.TwoDimensional();
    physics_.emplace(config);
}

RuntimePhysicsSession::RuntimePhysicsSession(RuntimeWorld& world) : world_(world)
{
    // A 2D scene's bodies, shapes and character moves are Box2D's.
    if (world_.TwoDimensional()) flat_ = std::make_unique<RuntimePhysics2D>(world_);
    world_.Script().AttachPhysics(this);
}

RuntimePhysicsSession::~RuntimePhysicsSession()
{
    world_.Script().AttachPhysics(nullptr);
}

void RuntimePhysicsSession::Reset() noexcept
{
    if (flat_) flat_->Reset();
    physics_.reset();
    proxies_.clear();
    overrides_.clear();
    riders_.clear();
    contacts_.Reset();
    contactsWanted_ = false;
}

std::size_t RuntimePhysicsSession::BodyCount() const noexcept
{
    if (flat_) return flat_->BodyCount();
    return physics_ ? physics_->BodyCount() : 0;
}

std::size_t RuntimePhysicsSession::JointCount() const noexcept
{
    return flat_ ? flat_->JointCount() : 0;
}

void RuntimePhysicsSession::Tick(const double fixedDelta)
{
    if (flat_) { flat_->Tick(fixedDelta); return; }
    if (!(fixedDelta > 0.0)) return;
    if (!physics_) Create();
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
    if (flat_) return flat_->Touching(entity);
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
    if (flat_) return flat_->MoveCharacter(entity, position, displacement);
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
    // In 2D a character walks and jumps on the X/Y plane, never into depth.
    const float depth = world_.TwoDimensional() ? 0.0F : displacement.z;
    const auto result = SagaEngine::Gameplay::MoveCharacter(physics, shape,
        Vec3{position.x, position.y, position.z},
        Vec3{displacement.x, displacement.y, depth}, settings);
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
        const bool simulated = live != nullptr && entity->collider.has_value() &&
            !world_.Script().Parent(RuntimeWorld::HandleAt(i)).IsValid() && world_.IsActive(i);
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
        const BodyOverrides* overrides = i < overrides_.size() ? &overrides_[i] : nullptr;
        const bool frozen = overrides != nullptr && overrides->frozen &&
            TypeOf(entity->rigidBody) == Physics::BodyType::Dynamic;
        // A changed collider, body settings, scale or freeze rebuilds the body.
        if (proxy.body != BodyId::kInvalid &&
            (proxy.collider != entity->collider || proxy.rigidBody != entity->rigidBody ||
             proxy.scale != transform.scale || proxy.frozen != frozen))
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
            // What scripts changed outlives the rebuild.
            if (frozen) desc.type = Physics::BodyType::Kinematic;
            if (overrides != nullptr)
            {
                if (overrides->gravityScale) desc.gravityScale = *overrides->gravityScale;
                if (overrides->layers) desc.collisionLayer = *overrides->layers;
                if (overrides->collidesWith) desc.collisionMask = *overrides->collidesWith;
            }
            proxy.body = physics.AddBody(desc);
            proxy.frozen = frozen;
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
    if (flat_) return flat_->SetVelocity(entityId, velocity);
    const BodyId id = DynamicBodyOf(entityId);
    if (id == BodyId::kInvalid) return false;
    physics_->SetLinearVelocity(id, velocity);
    return true;
}

std::optional<Vec3> RuntimePhysicsSession::GetVelocity(const std::string_view entityId)
{
    if (flat_) return flat_->GetVelocity(entityId);
    const BodyId id = BodyOf(entityId);
    if (id == BodyId::kInvalid) return std::nullopt;
    return physics_->GetBody(id)->velocity;
}

std::optional<Vec3> RuntimePhysicsSession::GetAngularVelocity(const std::string_view entityId)
{
    if (flat_) return flat_->GetAngularVelocity(entityId);
    const BodyId id = BodyOf(entityId);
    if (id == BodyId::kInvalid) return std::nullopt;
    return physics_->GetBody(id)->angularVelocity;
}

bool RuntimePhysicsSession::SetAngularVelocity(const std::string_view entityId, const Vec3& radiansPerSecond)
{
    if (flat_) return flat_->SetAngularVelocity(entityId, radiansPerSecond);
    const BodyId id = DynamicBodyOf(entityId);
    if (id == BodyId::kInvalid) return false;
    physics_->SetAngularVelocity(id, radiansPerSecond);
    return true;
}

bool RuntimePhysicsSession::AddForce(const std::string_view entityId, const Vec3& force)
{
    if (flat_) return flat_->AddForce(entityId, force);
    const BodyId id = DynamicBodyOf(entityId);
    if (id == BodyId::kInvalid) return false;
    physics_->ApplyForce(id, force);
    return true;
}

bool RuntimePhysicsSession::AddImpulse(const std::string_view entityId, const Vec3& impulse)
{
    if (flat_) return flat_->AddImpulse(entityId, impulse);
    const BodyId id = DynamicBodyOf(entityId);
    if (id == BodyId::kInvalid) return false;
    physics_->ApplyImpulse(id, impulse);
    return true;
}

bool RuntimePhysicsSession::AddTorque(const std::string_view entityId, const Vec3& torque)
{
    if (flat_) return flat_->AddTorque(entityId, torque);
    const BodyId id = DynamicBodyOf(entityId);
    if (id == BodyId::kInvalid) return false;
    physics_->ApplyTorque(id, torque);
    return true;
}

std::optional<RuntimePhysicsSession::RayHit> RuntimePhysicsSession::Raycast(
    const Vec3& origin, const Vec3& direction, const float maxDistance,
    const std::string_view ignoreEntityId, const bool includeTriggers)
{
    if (flat_)
    {
        auto hit = flat_->Raycast(origin, direction, maxDistance, ignoreEntityId, includeTriggers);
        if (!hit) return std::nullopt;
        return RayHit{std::move(hit->entityId), hit->point, hit->normal, hit->distance};
    }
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

RuntimePhysicsSession::BodyId RuntimePhysicsSession::BodyAt(const Scripting::ScriptEntityHandle entity)
{
    auto& physics = Physics();
    const auto index = world_.IndexOf(entity);
    if (!index) return BodyId::kInvalid;
    if (*index >= proxies_.size()) Sync(1.0 / 60.0);
    if (*index >= proxies_.size()) return BodyId::kInvalid;
    return physics.GetBody(proxies_[*index].body) ? proxies_[*index].body : BodyId::kInvalid;
}

RuntimePhysicsSession::BodyId RuntimePhysicsSession::DynamicBodyAt(const Scripting::ScriptEntityHandle entity)
{
    const BodyId id = BodyAt(entity);
    if (id == BodyId::kInvalid) return id;
    return physics_->GetBody(id)->type == Physics::BodyType::Dynamic ? id : BodyId::kInvalid;
}

bool RuntimePhysicsSession::SetVector(const Scripting::ScriptEntityHandle entity,
    const Scripting::ScriptPhysicsVector kind, const Scripting::ScriptVector3 value)
{
    if (flat_) return flat_->SetVector(entity, kind, value);
    const BodyId id = DynamicBodyAt(entity);
    if (id == BodyId::kInvalid) return false;
    const Vec3 vector{value.x, value.y, value.z};
    if (kind == Scripting::ScriptPhysicsVector::Velocity) physics_->SetLinearVelocity(id, vector);
    else physics_->SetAngularVelocity(id, vector);
    return true;
}

std::optional<Scripting::ScriptVector3> RuntimePhysicsSession::GetVector(
    const Scripting::ScriptEntityHandle entity, const Scripting::ScriptPhysicsVector kind)
{
    if (flat_) return flat_->GetVector(entity, kind);
    const BodyId id = BodyAt(entity);
    if (id == BodyId::kInvalid) return std::nullopt;
    const auto* body = physics_->GetBody(id);
    const Vec3& value = kind == Scripting::ScriptPhysicsVector::Velocity ? body->velocity : body->angularVelocity;
    return Scripting::ScriptVector3{value.x, value.y, value.z};
}

bool RuntimePhysicsSession::ApplyForce(const Scripting::ScriptEntityHandle entity,
    const Scripting::ScriptForceMode mode, const Scripting::ScriptVector3 value)
{
    if (flat_) return flat_->ApplyForce(entity, mode, value);
    const BodyId id = DynamicBodyAt(entity);
    if (id == BodyId::kInvalid) return false;
    const Vec3 vector{value.x, value.y, value.z};
    switch (mode)
    {
    case Scripting::ScriptForceMode::Force: physics_->ApplyForce(id, vector); return true;
    case Scripting::ScriptForceMode::Impulse: physics_->ApplyImpulse(id, vector); return true;
    case Scripting::ScriptForceMode::Torque: physics_->ApplyTorque(id, vector); return true;
    }
    return false;
}

bool RuntimePhysicsSession::ApplyForceAtPoint(const Scripting::ScriptEntityHandle entity,
    const Scripting::ScriptForceMode mode, const Scripting::ScriptVector3 value,
    const Scripting::ScriptVector3 point)
{
    if (flat_) return flat_->ApplyForceAtPoint(entity, mode, value, point);
    const BodyId id = DynamicBodyAt(entity);
    if (id == BodyId::kInvalid) return false;
    const Vec3 vector{value.x, value.y, value.z};
    const Vec3 at{point.x, point.y, point.z};
    switch (mode)
    {
    case Scripting::ScriptForceMode::Force: physics_->ApplyForceAtPoint(id, vector, at); return true;
    case Scripting::ScriptForceMode::Impulse: physics_->ApplyImpulseAtPoint(id, vector, at); return true;
    case Scripting::ScriptForceMode::Torque: break;
    }
    return false;
}

namespace
{
// A layer mask arrives as a double; only a whole number that fits 32 bits is one.
bool IsLayerMask(const double value)
{
    return value >= 0.0 && value <= 4294967295.0 && value == std::floor(value);
}
} // namespace

bool RuntimePhysicsSession::SetBodySetting(const Scripting::ScriptEntityHandle entity,
    const Scripting::ScriptBodySetting setting, const double value)
{
    if (flat_) return flat_->SetBodySetting(entity, setting, value);
    const auto index = world_.IndexOf(entity);
    const BodyId id = BodyAt(entity);
    if (!index || id == BodyId::kInvalid || !std::isfinite(value)) return false;
    auto* body = physics_->GetBody(id);
    if (body->type == Physics::BodyType::Static) return false;
    if (overrides_.size() <= *index) overrides_.resize(*index + 1);
    auto& overrides = overrides_[*index];
    switch (setting)
    {
    case Scripting::ScriptBodySetting::GravityScale:
        overrides.gravityScale = static_cast<float>(value);
        body->gravityScale = *overrides.gravityScale;
        physics_->WakeBody(id);
        return true;
    case Scripting::ScriptBodySetting::Frozen:
    {
        const bool frozen = value != 0.0;
        // Only a dynamic body can be frozen; a kinematic one already holds still.
        if (frozen && !overrides.frozen && body->type != Physics::BodyType::Dynamic) return false;
        overrides.frozen = frozen;
        // It stops now; the next tick rebuilds it kinematic or dynamic.
        if (frozen && body->type == Physics::BodyType::Dynamic)
        {
            physics_->SetLinearVelocity(id, {});
            physics_->SetAngularVelocity(id, {});
        }
        return true;
    }
    case Scripting::ScriptBodySetting::Asleep:
        if (body->type != Physics::BodyType::Dynamic || (value != 0.0 && value != 1.0)) return false;
        if (value != 0.0)
        {
            body->asleep = true;
            body->sleepTimer = 0.0f;
            body->velocity = {};
            body->angularVelocity = {};
        }
        else
            physics_->WakeBody(id);
        return true;
    case Scripting::ScriptBodySetting::Layers:
        if (!IsLayerMask(value)) return false;
        overrides.layers = static_cast<std::uint32_t>(value);
        body->collisionLayer = *overrides.layers;
        physics_->WakeBody(id);
        return true;
    case Scripting::ScriptBodySetting::CollidesWith:
        if (!IsLayerMask(value)) return false;
        overrides.collidesWith = static_cast<std::uint32_t>(value);
        body->collisionMask = *overrides.collidesWith;
        physics_->WakeBody(id);
        return true;
    case Scripting::ScriptBodySetting::Mass:
    case Scripting::ScriptBodySetting::Grounded:
        break;
    }
    return false;
}

std::optional<double> RuntimePhysicsSession::GetBodySetting(const Scripting::ScriptEntityHandle entity,
    const Scripting::ScriptBodySetting setting)
{
    if (flat_) return flat_->GetBodySetting(entity, setting);
    const auto index = world_.IndexOf(entity);
    const BodyId id = BodyAt(entity);
    if (!index || id == BodyId::kInvalid) return std::nullopt;
    const auto* body = physics_->GetBody(id);
    const BodyOverrides* overrides = *index < overrides_.size() ? &overrides_[*index] : nullptr;
    switch (setting)
    {
    case Scripting::ScriptBodySetting::GravityScale: return body->gravityScale;
    case Scripting::ScriptBodySetting::Frozen: return overrides != nullptr && overrides->frozen ? 1.0 : 0.0;
    case Scripting::ScriptBodySetting::Asleep: return body->asleep ? 1.0 : 0.0;
    case Scripting::ScriptBodySetting::Layers: return static_cast<double>(body->collisionLayer);
    case Scripting::ScriptBodySetting::CollidesWith: return static_cast<double>(body->collisionMask);
    case Scripting::ScriptBodySetting::Mass:
    {
        // A frozen body is kinematic for now, so its mass comes from its settings.
        if (body->invMass > 0.0f) return 1.0 / static_cast<double>(body->invMass);
        const auto& rigidBody = proxies_[*index].rigidBody;
        return rigidBody && TypeOf(rigidBody) == Physics::BodyType::Dynamic ? rigidBody->mass : 0.0;
    }
    case Scripting::ScriptBodySetting::Grounded: return Grounded(*index, id) ? 1.0 : 0.0;
    }
    return std::nullopt;
}

bool RuntimePhysicsSession::Grounded(const std::size_t index, const BodyId id)
{
    // How far below the body to look for ground; a resting body sinks a
    // millimeter or two into what it stands on.
    constexpr float kProbe = 0.05f;
    const Proxy& proxy = proxies_[index];
    const auto* body = physics_->GetBody(id);
    if (body == nullptr || !proxy.collider || proxy.collider->isTrigger) return false;
    Physics::QueryFilter filter;
    filter.includeTriggers = false;
    filter.ignoreBody = id;
    filter.mask = body->collisionMask;
    std::vector<Physics::Penetration> touching;
    physics_->Penetrations(MakeShape(*proxy.collider, proxy.scale),
        body->position - Vec3{0.0f, kProbe, 0.0f}, body->rotation, touching, filter);
    return std::any_of(touching.begin(), touching.end(),
        [](const Physics::Penetration& contact) { return contact.normal.y > 0.5f; });
}

std::optional<std::vector<Scripting::ScriptEntityHandle>> RuntimePhysicsSession::OverlapSphere(
    const Scripting::ScriptVector3 centre, const float radius, const std::uint32_t layers,
    const Scripting::ScriptEntityHandle ignore)
{
    if (flat_) return flat_->OverlapSphere(centre, radius, layers, ignore);
    auto& physics = Physics();
    if (proxies_.size() < world_.EntityCount()) Sync(1.0 / 60.0);
    Physics::QueryFilter filter;
    filter.mask = layers;
    filter.includeTriggers = false;
    if (ignore.IsValid()) filter.ignoreBody = BodyAt(ignore);
    std::vector<BodyId> bodies;
    physics.OverlapSphere(Vec3{centre.x, centre.y, centre.z}, radius, bodies, filter);
    std::vector<Scripting::ScriptEntityHandle> handles;
    handles.reserve(bodies.size());
    const auto count = world_.EntityCount();
    for (const BodyId id : bodies)
        if (const auto* body = physics.GetBody(id); body != nullptr && body->userData < count)
            handles.push_back(RuntimeWorld::HandleAt(body->userData));
    return handles;
}

std::optional<Scripting::ISagaScriptPhysicsPort::RayHit> RuntimePhysicsSession::CastRay(const Vec3& origin,
    const Vec3& direction, const float maxDistance, const BodyId ignore, const std::uint32_t layers)
{
    auto& physics = Physics();
    if (proxies_.size() < world_.EntityCount()) Sync(1.0 / 60.0);
    Physics::QueryFilter filter;
    filter.includeTriggers = false;
    filter.ignoreBody = ignore;
    filter.mask = layers;
    const auto hit = physics.Raycast(origin, direction, maxDistance, filter);
    if (!hit.Hit()) return std::nullopt;
    const auto* body = physics.GetBody(hit.body);
    if (body == nullptr || body->userData >= world_.EntityCount()) return std::nullopt;
    return Scripting::ISagaScriptPhysicsPort::RayHit{RuntimeWorld::HandleAt(body->userData),
        {hit.point.x, hit.point.y, hit.point.z}, {hit.normal.x, hit.normal.y, hit.normal.z}, hit.distance};
}

std::optional<Scripting::ISagaScriptPhysicsPort::RayHit> RuntimePhysicsSession::RaycastLayers(
    const Scripting::ScriptVector3 origin, const Scripting::ScriptVector3 direction, const float maxDistance,
    const Scripting::ScriptEntityHandle ignore, const std::uint32_t layers)
{
    if (flat_) return flat_->RaycastLayers(origin, direction, maxDistance, ignore, layers);
    const BodyId skipped = ignore.IsValid() ? BodyAt(ignore) : BodyId::kInvalid;
    return CastRay(Vec3{origin.x, origin.y, origin.z}, Vec3{direction.x, direction.y, direction.z},
        maxDistance, skipped, layers);
}

std::optional<Scripting::ISagaScriptPhysicsPort::RayHit> RuntimePhysicsSession::Raycast(
    const Scripting::ScriptVector3 origin, const Scripting::ScriptVector3 direction,
    const float maxDistance, const Scripting::ScriptEntityHandle ignore)
{
    if (flat_) return flat_->Raycast(origin, direction, maxDistance, ignore);
    const auto hit = Raycast(Vec3{origin.x, origin.y, origin.z},
        Vec3{direction.x, direction.y, direction.z}, maxDistance, IdOf(ignore));
    if (!hit) return std::nullopt;
    return Scripting::ISagaScriptPhysicsPort::RayHit{world_.Handle(hit->entityId),
        {hit->point.x, hit->point.y, hit->point.z},
        {hit->normal.x, hit->normal.y, hit->normal.z}, hit->distance};
}

} // namespace SagaRuntimeApp
