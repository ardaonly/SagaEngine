// SPDX-License-Identifier: MPL-2.0
#include "RuntimePhysics2D.h"

#include "RuntimeScriptSession.h"

#include <SagaEngine/Physics/PhysicsTypes.h>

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
constexpr double kDefaultStep = 1.0 / 60.0;
// A standing person's size when the character has no collider of its own,
// the same as in 3D.
constexpr float kCharacterRadius = 0.35f;
constexpr float kCharacterHalfHeight = 0.55f;
// Box2D's mover needs a capsule a little wider than its contact slop.
constexpr float kMinCharacterRadius = 0.02f;

[[nodiscard]] Quat Normalized(const Quat& q) noexcept
{
    const float lengthSq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    return lengthSq > 1.0e-12f && std::isfinite(lengthSq) ? q.Normalized() : Quat::Identity();
}

/// The turn around world Z, in radians.
[[nodiscard]] float TurnAroundZ(const Quat& rotation) noexcept
{
    const Quat q = Normalized(rotation);
    return std::atan2(2.0f * (q.w * q.z + q.x * q.y), 1.0f - 2.0f * (q.y * q.y + q.z * q.z));
}

[[nodiscard]] Quat AroundZ(float radians) noexcept
{
    return {0.0f, 0.0f, std::sin(0.5f * radians), std::cos(0.5f * radians)};
}

[[nodiscard]] Physics::Body2DType TypeOf(const std::optional<Play::RuntimeRigidBody>& body) noexcept
{
    if (!body || body->bodyType == "Static") return Physics::Body2DType::Static;
    return body->bodyType == "Kinematic" ? Physics::Body2DType::Kinematic : Physics::Body2DType::Dynamic;
}

/// The collider's 2D shape in body space, scaled by the entity's scale.
[[nodiscard]] Physics::Shape2DDesc MakeShape(const Play::RuntimeCollider& collider, const Vec3& scale)
{
    const float scaleX = std::fabs(scale.x);
    const float scaleY = std::fabs(scale.y);
    const float sx = static_cast<float>(collider.size[0]) * scaleX;
    const float sy = static_cast<float>(collider.size[1]) * scaleY;
    Physics::Shape2DDesc shape;
    shape.offset = {static_cast<float>(collider.center[0]) * scale.x,
                    static_cast<float>(collider.center[1]) * scale.y};
    if (collider.shape == "Sphere")
    {
        shape.type = Physics::Shape2DType::Circle;
        shape.radius = 0.5f * std::max(sx, sy);
    }
    else if (collider.shape == "Capsule")
    {
        shape.type = Physics::Shape2DType::Capsule;
        shape.radius = 0.5f * sx;
        shape.halfHeight = std::max(0.0f, 0.5f * sy - shape.radius);
    }
    else if (collider.shape == "Polygon" || collider.shape == "Edge")
    {
        shape.type = collider.shape == "Polygon" ? Physics::Shape2DType::Polygon : Physics::Shape2DType::Edge;
        for (const auto& point : collider.points)
            shape.points.push_back({static_cast<float>(point[0]) * scale.x,
                                    static_cast<float>(point[1]) * scale.y});
    }
    else
    {
        shape.type = Physics::Shape2DType::Box;
        shape.halfSize = {0.5f * sx, 0.5f * sy};
    }
    return shape;
}

/// The upright capsule a character walks as, from its collider.
void CharacterSize(const Physics::Shape2DDesc& shape, float& radius, float& halfHeight) noexcept
{
    switch (shape.type)
    {
    case Physics::Shape2DType::Capsule:
        radius = shape.radius;
        halfHeight = shape.halfHeight;
        break;
    case Physics::Shape2DType::Circle:
        radius = shape.radius;
        halfHeight = 0.0f;
        break;
    case Physics::Shape2DType::Box:
        radius = shape.halfSize.x;
        halfHeight = std::max(0.0f, shape.halfSize.y - radius);
        break;
    case Physics::Shape2DType::Polygon:
    case Physics::Shape2DType::Edge:
    {
        float minX = 0.0f, maxX = 0.0f, minY = 0.0f, maxY = 0.0f;
        for (std::size_t i = 0; i < shape.points.size(); ++i)
        {
            const auto& p = shape.points[i];
            minX = i == 0 ? p.x : std::min(minX, p.x);
            maxX = i == 0 ? p.x : std::max(maxX, p.x);
            minY = i == 0 ? p.y : std::min(minY, p.y);
            maxY = i == 0 ? p.y : std::max(maxY, p.y);
        }
        radius = 0.5f * (maxX - minX);
        halfHeight = std::max(0.0f, 0.5f * (maxY - minY) - radius);
        break;
    }
    }
    radius = std::max(radius, kMinCharacterRadius);
}

// A layer mask arrives as a double; only a whole number that fits 32 bits is one.
[[nodiscard]] bool IsLayerMask(const double value)
{
    return value >= 0.0 && value <= 4294967295.0 && value == std::floor(value);
}

[[nodiscard]] Physics::Vec2f Flat(const Vec3& value) noexcept { return {value.x, value.y}; }
[[nodiscard]] Physics::Vec2f Flat(const Scripting::ScriptVector3& value) noexcept { return {value.x, value.y}; }

} // namespace

RuntimePhysics2D::RuntimePhysics2D(RuntimeWorld& world) : world_(world) {}

Physics::Physics2DWorld& RuntimePhysics2D::Physics()
{
    if (!physics_)
    {
        Create();
        Sync(kDefaultStep);
    }
    return *physics_;
}

void RuntimePhysics2D::Create()
{
    Physics::Physics2DConfig config;
    // A scene seen from above has no down: its Gravity2D is 0, 0.
    const auto gravity = world_.Gravity2D();
    config.gravity = {static_cast<float>(gravity[0]), static_cast<float>(gravity[1])};
    physics_.emplace(config);
}

void RuntimePhysics2D::Reset() noexcept
{
    physics_.reset();
    proxies_.clear();
    overrides_.clear();
    riders_.clear();
    joints_.clear();
}

std::size_t RuntimePhysics2D::BodyCount() const noexcept
{
    return physics_ ? physics_->BodyCount() : 0;
}

std::size_t RuntimePhysics2D::JointCount() const noexcept
{
    return physics_ ? physics_->JointCount() : 0;
}

void RuntimePhysics2D::Tick(const double fixedDelta)
{
    if (!(fixedDelta > 0.0)) return;
    if (!physics_) Create();
    Sync(fixedDelta);
    physics_->Step(static_cast<float>(fixedDelta));
    WriteBack();
}

void RuntimePhysics2D::Sync(const double fixedDelta)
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
            TypeOf(entity->rigidBody) == Physics::Body2DType::Dynamic;
        // A changed collider, body settings, scale or freeze rebuilds the body.
        if (proxy.body != BodyId::kInvalid &&
            (proxy.collider != entity->collider || proxy.rigidBody != entity->rigidBody ||
             proxy.scale != transform.scale || proxy.frozen != frozen))
            drop();

        if (proxy.body == BodyId::kInvalid)
        {
            const auto& collider = *entity->collider;
            Physics::Body2DDesc desc;
            desc.type = TypeOf(entity->rigidBody);
            desc.shape = MakeShape(collider, transform.scale);
            desc.position = Flat(transform.position);
            desc.angle = TurnAroundZ(transform.rotation);
            desc.friction = static_cast<float>(collider.friction);
            desc.restitution = static_cast<float>(collider.restitution);
            desc.isTrigger = collider.isTrigger;
            desc.oneWay = collider.oneWay;
            desc.layers = 1u << collider.layer;
            desc.userData = static_cast<std::uint32_t>(i);
            if (entity->rigidBody)
            {
                desc.mass = static_cast<float>(entity->rigidBody->mass);
                desc.linearDamping = static_cast<float>(entity->rigidBody->linearDamping);
                desc.angularDamping = static_cast<float>(entity->rigidBody->angularDamping);
                desc.gravityScale = static_cast<float>(entity->rigidBody->gravityScale);
                desc.fixedRotation = entity->rigidBody->fixedRotation;
            }
            if (frozen) desc.type = Physics::Body2DType::Kinematic;
            if (overrides != nullptr)
            {
                if (overrides->gravityScale) desc.gravityScale = *overrides->gravityScale;
                if (overrides->layers) desc.layers = *overrides->layers;
                if (overrides->collidesWith) desc.collidesWith = *overrides->collidesWith;
            }
            proxy.body = physics.AddBody(desc);
            proxy.frozen = frozen;
            proxy.collider = entity->collider;
            proxy.rigidBody = entity->rigidBody;
            proxy.scale = transform.scale;
            proxy.position = transform.position;
            proxy.rotation = transform.rotation;
            proxy.baseRotation = Normalized(transform.rotation);
            proxy.baseAngle = desc.angle;
            continue;
        }

        const bool turned = proxy.rotation != transform.rotation;
        const bool moved = proxy.position != transform.position || turned;
        const auto state = physics.State(proxy.body);
        if (!state) continue;
        if (turned)
        {
            proxy.baseRotation = Normalized(transform.rotation);
            proxy.baseAngle = TurnAroundZ(transform.rotation);
        }
        if (state->type == Physics::Body2DType::Kinematic)
        {
            // Kinematic bodies move by velocity, so what they bump into is pushed.
            if (moved)
                physics.MoveKinematic(proxy.body, Flat(transform.position),
                    turned ? proxy.baseAngle : state->angle, static_cast<float>(fixedDelta));
            else
            {
                physics.SetLinearVelocity(proxy.body, {});
                physics.SetAngularVelocity(proxy.body, 0.0f);
            }
        }
        else if (moved)
        {
            // A script teleported the entity; dynamic bodies keep their velocity.
            physics.SetTransform(proxy.body, Flat(transform.position),
                turned ? proxy.baseAngle : state->angle);
        }
        proxy.position = transform.position;
        proxy.rotation = transform.rotation;
    }
    Connect();
}

void RuntimePhysics2D::Connect()
{
    auto& physics = *physics_;
    for (const auto broken : physics.TakeBrokenJoints())
        for (auto& [key, link] : joints_)
            if (link.joint == broken) link.broken = true;

    const auto& entities = world_.Definitions();
    const auto turned = [](Physics::Vec2f offset, float angle) -> Physics::Vec2f
    {
        const float c = std::cos(angle);
        const float sn = std::sin(angle);
        return {offset.x * c - offset.y * sn, offset.x * sn + offset.y * c};
    };
    const auto flat = [](const std::array<double, 2>& value) -> Physics::Vec2f
    { return {static_cast<float>(value[0]), static_cast<float>(value[1])}; };
    for (std::size_t i = 0; i < entities.size() && i < proxies_.size(); ++i)
    {
        const auto& joints = entities[i].joints2D;
        for (std::size_t k = 0; k < joints.size() && k < Play::kMaxJoints2DPerEntity; ++k)
        {
            const auto key = i * Play::kMaxJoints2DPerEntity + k;
            auto& link = joints_[key];
            if (link.broken) continue;
            const auto& joint = joints[k];
            const BodyId bodyA = physics.Contains(proxies_[i].body) ? proxies_[i].body : BodyId::kInvalid;
            BodyId bodyB = BodyId::kInvalid;
            bool ready = bodyA != BodyId::kInvalid;
            if (ready && !joint.connectedEntityId.empty())
            {
                const auto other = world_.IndexOf(world_.Handle(joint.connectedEntityId));
                bodyB = other && *other < proxies_.size() && physics.Contains(proxies_[*other].body)
                    ? proxies_[*other].body : BodyId::kInvalid;
                ready = bodyB != BodyId::kInvalid && bodyB != bodyA;
            }
            const bool holds = link.joint != Physics::Joint2DId::kInvalid && physics.ContainsJoint(link.joint) &&
                link.bodyA == bodyA && link.bodyB == bodyB;
            if (holds) continue;
            if (link.joint != Physics::Joint2DId::kInvalid) physics.RemoveJoint(link.joint);
            link = JointLink{};
            if (!ready) continue;

            const auto a = physics.State(bodyA);
            const auto b = bodyB != BodyId::kInvalid ? physics.State(bodyB) : std::nullopt;
            if (!a) continue;
            const auto onA = [&](const std::array<double, 2>& offset) -> Physics::Vec2f
            {
                const auto turn = turned(flat(offset), a->angle);
                return {a->position.x + turn.x, a->position.y + turn.y};
            };
            Physics::Joint2DDesc desc;
            desc.type = joint.joint == "Distance" ? Physics::Joint2DType::Distance
                      : joint.joint == "Slider" ? Physics::Joint2DType::Slider
                      : joint.joint == "Wheel" ? Physics::Joint2DType::Wheel
                      : joint.joint == "Weld" ? Physics::Joint2DType::Weld
                                              : Physics::Joint2DType::Hinge;
            desc.bodyA = bodyA;
            desc.bodyB = bodyB;
            desc.anchor = onA(joint.anchor);
            if (b)
            {
                const auto turn = turned(flat(joint.connectedAnchor), b->angle);
                desc.anchorB = {b->position.x + turn.x, b->position.y + turn.y};
            }
            else desc.anchorB = onA(joint.connectedAnchor);
            desc.axis = turned(flat(joint.axis), a->angle);
            desc.collideConnected = joint.collideConnected;
            if (joint.limit)
            {
                desc.limit = true;
                desc.lower = static_cast<float>((*joint.limit)[0]);
                desc.upper = static_cast<float>((*joint.limit)[1]);
            }
            if (joint.motor)
            {
                desc.motor = true;
                desc.motorSpeed = static_cast<float>((*joint.motor)[0]);
                desc.maxMotorForce = static_cast<float>((*joint.motor)[1]);
            }
            if (joint.spring)
            {
                desc.springHertz = static_cast<float>((*joint.spring)[0]);
                desc.springDamping = static_cast<float>((*joint.spring)[1]);
            }
            desc.breakForce = static_cast<float>(joint.breakForce);
            link.joint = physics.AddJoint(desc);
            if (link.joint == Physics::Joint2DId::kInvalid) continue;
            link.bodyA = bodyA;
            link.bodyB = bodyB;
        }
    }
}

void RuntimePhysics2D::WriteBack()
{
    auto& physics = *physics_;
    for (std::size_t i = 0; i < proxies_.size(); ++i)
    {
        Proxy& proxy = proxies_[i];
        const auto state = proxy.body != BodyId::kInvalid ? physics.State(proxy.body) : std::nullopt;
        if (!state || state->type != Physics::Body2DType::Dynamic || !state->awake) continue;
        const auto* transform = world_.LocalTransform(i);
        if (transform == nullptr) continue;
        const auto handle = RuntimeWorld::HandleAt(i);
        // Depth and any tilt stay; only the place on the plane and the turn change.
        const Quat rotation = Normalized(AroundZ(state->angle - proxy.baseAngle) * proxy.baseRotation);
        const Scripting::ScriptVector3 position{state->position.x, state->position.y, transform->position.z};
        auto& script = world_.Script();
        if (!script.SetPosition(handle, position).succeeded ||
            !script.SetRotation(handle, {rotation.x, rotation.y, rotation.z, rotation.w}).succeeded)
            continue;
        // Remember the stored values exactly, so the next sync sees no script move.
        transform = world_.LocalTransform(i);
        proxy.position = transform->position;
        proxy.rotation = transform->rotation;
    }
}

RuntimePhysics2D::BodyId RuntimePhysics2D::BodyAt(const Handle entity)
{
    auto& physics = Physics();
    const auto index = world_.IndexOf(entity);
    if (!index) return BodyId::kInvalid;
    if (*index >= proxies_.size()) Sync(kDefaultStep);
    if (*index >= proxies_.size()) return BodyId::kInvalid;
    return physics.Contains(proxies_[*index].body) ? proxies_[*index].body : BodyId::kInvalid;
}

RuntimePhysics2D::BodyId RuntimePhysics2D::DynamicBodyAt(const Handle entity)
{
    const BodyId id = BodyAt(entity);
    if (id == BodyId::kInvalid) return id;
    const auto state = physics_->State(id);
    return state && state->type == Physics::Body2DType::Dynamic ? id : BodyId::kInvalid;
}

RuntimePhysics2D::BodyId RuntimePhysics2D::BodyOf(const std::string_view entityId)
{
    const auto handle = world_.Handle(entityId);
    return handle.IsValid() ? BodyAt(handle) : BodyId::kInvalid;
}

RuntimePhysics2D::Handle RuntimePhysics2D::HandleOf(const BodyId id) const
{
    if (!physics_ || !physics_->Contains(id)) return {};
    const auto index = physics_->UserData(id);
    return index < world_.EntityCount() ? RuntimeWorld::HandleAt(index) : Handle{};
}

bool RuntimePhysics2D::SetVelocity(const std::string_view entityId, const Vec3& velocity)
{
    const auto handle = world_.Handle(entityId);
    return handle.IsValid() &&
           SetVector(handle, Scripting::ScriptPhysicsVector::Velocity, {velocity.x, velocity.y, velocity.z});
}

std::optional<Vec3> RuntimePhysics2D::GetVelocity(const std::string_view entityId)
{
    const auto handle = world_.Handle(entityId);
    if (!handle.IsValid()) return std::nullopt;
    const auto value = GetVector(handle, Scripting::ScriptPhysicsVector::Velocity);
    if (!value) return std::nullopt;
    return Vec3{value->x, value->y, value->z};
}

std::optional<Vec3> RuntimePhysics2D::GetAngularVelocity(const std::string_view entityId)
{
    const auto handle = world_.Handle(entityId);
    if (!handle.IsValid()) return std::nullopt;
    const auto value = GetVector(handle, Scripting::ScriptPhysicsVector::AngularVelocity);
    if (!value) return std::nullopt;
    return Vec3{value->x, value->y, value->z};
}

bool RuntimePhysics2D::SetAngularVelocity(const std::string_view entityId, const Vec3& radiansPerSecond)
{
    const auto handle = world_.Handle(entityId);
    return handle.IsValid() && SetVector(handle, Scripting::ScriptPhysicsVector::AngularVelocity,
        {radiansPerSecond.x, radiansPerSecond.y, radiansPerSecond.z});
}

bool RuntimePhysics2D::AddForce(const std::string_view entityId, const Vec3& force)
{
    const auto handle = world_.Handle(entityId);
    return handle.IsValid() &&
           ApplyForce(handle, Scripting::ScriptForceMode::Force, {force.x, force.y, force.z});
}

bool RuntimePhysics2D::AddImpulse(const std::string_view entityId, const Vec3& impulse)
{
    const auto handle = world_.Handle(entityId);
    return handle.IsValid() &&
           ApplyForce(handle, Scripting::ScriptForceMode::Impulse, {impulse.x, impulse.y, impulse.z});
}

bool RuntimePhysics2D::AddTorque(const std::string_view entityId, const Vec3& torque)
{
    const auto handle = world_.Handle(entityId);
    return handle.IsValid() &&
           ApplyForce(handle, Scripting::ScriptForceMode::Torque, {torque.x, torque.y, torque.z});
}

bool RuntimePhysics2D::SetVector(const Handle entity, const Scripting::ScriptPhysicsVector kind,
    const ScriptVector3 value)
{
    const BodyId id = DynamicBodyAt(entity);
    if (id == BodyId::kInvalid) return false;
    if (kind == Scripting::ScriptPhysicsVector::Velocity) physics_->SetLinearVelocity(id, Flat(value));
    else physics_->SetAngularVelocity(id, value.z);
    return true;
}

std::optional<RuntimePhysics2D::ScriptVector3> RuntimePhysics2D::GetVector(const Handle entity,
    const Scripting::ScriptPhysicsVector kind)
{
    const BodyId id = BodyAt(entity);
    const auto state = id != BodyId::kInvalid ? physics_->State(id) : std::nullopt;
    if (!state) return std::nullopt;
    if (kind == Scripting::ScriptPhysicsVector::Velocity)
        return ScriptVector3{state->velocity.x, state->velocity.y, 0.0f};
    return ScriptVector3{0.0f, 0.0f, state->angularVelocity};
}

bool RuntimePhysics2D::ApplyForce(const Handle entity, const Scripting::ScriptForceMode mode,
    const ScriptVector3 value)
{
    const BodyId id = DynamicBodyAt(entity);
    if (id == BodyId::kInvalid) return false;
    switch (mode)
    {
    case Scripting::ScriptForceMode::Force: physics_->ApplyForce(id, Flat(value)); return true;
    case Scripting::ScriptForceMode::Impulse: physics_->ApplyImpulse(id, Flat(value)); return true;
    // Only a turn around Z exists in 2D.
    case Scripting::ScriptForceMode::Torque: physics_->ApplyTorque(id, value.z); return true;
    }
    return false;
}

bool RuntimePhysics2D::ApplyForceAtPoint(const Handle entity, const Scripting::ScriptForceMode mode,
    const ScriptVector3 value, const ScriptVector3 point)
{
    const BodyId id = DynamicBodyAt(entity);
    if (id == BodyId::kInvalid) return false;
    switch (mode)
    {
    case Scripting::ScriptForceMode::Force: physics_->ApplyForceAtPoint(id, Flat(value), Flat(point)); return true;
    case Scripting::ScriptForceMode::Impulse: physics_->ApplyImpulseAtPoint(id, Flat(value), Flat(point)); return true;
    case Scripting::ScriptForceMode::Torque: break;
    }
    return false;
}

std::optional<RuntimePhysics2D::PortRayHit> RuntimePhysics2D::CastRay(const Vec3& origin,
    const Vec3& direction, const float maxDistance, const BodyId ignore, const std::uint32_t layers,
    const bool includeTriggers)
{
    auto& physics = Physics();
    if (proxies_.size() < world_.EntityCount()) Sync(kDefaultStep);
    // A ray straight into the screen meets nothing on the plane.
    const float flat = std::sqrt(direction.x * direction.x + direction.y * direction.y);
    const float length = std::sqrt(flat * flat + direction.z * direction.z);
    if (!(flat > 1.0e-6f) || !(length > 0.0f)) return std::nullopt;
    // The distance along the plane that covers maxDistance along the ray.
    const auto hit = physics.Raycast(Flat(origin), Flat(direction), maxDistance * flat / length,
        layers, ignore, includeTriggers);
    if (!hit.hit) return std::nullopt;
    const auto handle = HandleOf(hit.body);
    if (!handle.IsValid()) return std::nullopt;
    const float travelled = hit.distance * length / flat;
    return PortRayHit{handle, {hit.point.x, hit.point.y, origin.z + direction.z / length * travelled},
        {hit.normal.x, hit.normal.y, 0.0f}, travelled};
}

std::optional<RuntimePhysics2D::RayHit> RuntimePhysics2D::Raycast(const Vec3& origin,
    const Vec3& direction, const float maxDistance, const std::string_view ignoreEntityId,
    const bool includeTriggers)
{
    const BodyId ignore = ignoreEntityId.empty() ? BodyId::kInvalid : BodyOf(ignoreEntityId);
    const auto hit = CastRay(origin, direction, maxDistance, ignore, ~0u, includeTriggers);
    if (!hit) return std::nullopt;
    const auto index = world_.IndexOf(hit->entity);
    if (!index) return std::nullopt;
    return RayHit{world_.Definitions()[*index].entityId, {hit->point.x, hit->point.y, hit->point.z},
        {hit->normal.x, hit->normal.y, hit->normal.z}, hit->distance};
}

std::optional<RuntimePhysics2D::PortRayHit> RuntimePhysics2D::Raycast(const ScriptVector3 origin,
    const ScriptVector3 direction, const float maxDistance, const Handle ignore)
{
    const BodyId skipped = ignore.IsValid() ? BodyAt(ignore) : BodyId::kInvalid;
    return CastRay(Vec3{origin.x, origin.y, origin.z}, Vec3{direction.x, direction.y, direction.z},
        maxDistance, skipped, ~0u, false);
}

std::optional<RuntimePhysics2D::PortRayHit> RuntimePhysics2D::RaycastLayers(const ScriptVector3 origin,
    const ScriptVector3 direction, const float maxDistance, const Handle ignore, const std::uint32_t layers)
{
    const BodyId skipped = ignore.IsValid() ? BodyAt(ignore) : BodyId::kInvalid;
    return CastRay(Vec3{origin.x, origin.y, origin.z}, Vec3{direction.x, direction.y, direction.z},
        maxDistance, skipped, layers, false);
}

std::vector<RuntimePhysics2D::Handle> RuntimePhysics2D::Touching(const Handle entity)
{
    const BodyId id = BodyAt(entity);
    if (id == BodyId::kInvalid) return {};
    std::vector<Handle> handles;
    for (const auto other : physics_->Touching(id))
        if (const auto handle = HandleOf(other); handle.IsValid()) handles.push_back(handle);
    return handles;
}

std::optional<RuntimePhysics2D::CharacterMove> RuntimePhysics2D::MoveCharacter(const Handle entity,
    const ScriptVector3 position, const ScriptVector3 displacement)
{
    const auto index = world_.IndexOf(entity);
    if (!index) return std::nullopt;
    // Children move with their parent; their position is not in world space.
    if (*index >= world_.Definitions().size() || world_.Script().Parent(entity).IsValid())
        return std::nullopt;
    auto& physics = Physics();
    if (*index >= proxies_.size()) Sync(kDefaultStep);

    Physics::Character2DSettings settings;
    settings.radius = kCharacterRadius;
    settings.halfHeight = kCharacterHalfHeight;
    if (*index < proxies_.size())
    {
        const Proxy& proxy = proxies_[*index];
        if (physics.Contains(proxy.body)) settings.self = proxy.body;
        if (proxy.collider && !proxy.collider->isTrigger)
        {
            const auto shape = MakeShape(*proxy.collider, proxy.scale);
            CharacterSize(shape, settings.radius, settings.halfHeight);
            settings.offset = shape.offset;
        }
    }
    if (*index < overrides_.size() && overrides_[*index].collidesWith)
        settings.collidesWith = *overrides_[*index].collidesWith;

    // What it stood on moved since: a moving platform carries it along.
    Physics::Vec2f step = Flat(displacement);
    if (const auto rider = riders_.find(*index); rider != riders_.end())
        if (const auto ground = physics.State(rider->second.ground))
        {
            step.x += ground->position.x - rider->second.at.x;
            step.y += ground->position.y - rider->second.at.y;
        }

    const auto result = physics.MoveCharacter(Flat(position), step, settings);
    if (result.ground != BodyId::kInvalid)
    {
        if (const auto ground = physics.State(result.ground))
            riders_[*index] = {result.ground, ground->position};
    }
    else riders_.erase(*index);

    // In 2D a character walks and jumps on the X/Y plane, never into depth.
    CharacterMove move;
    move.position = {result.position.x, result.position.y, position.z};
    move.groundNormal = {result.groundNormal.x, result.groundNormal.y, 0.0f};
    move.grounded = result.grounded;
    move.hitWall = result.hitWall;
    move.hitCeiling = result.hitCeiling;
    move.crushed = false;
    // The body was put where the character ended up; the next sync must
    // not see a script move of its own.
    if (*index < proxies_.size()) proxies_[*index].position = {move.position.x, move.position.y, position.z};
    return move;
}

bool RuntimePhysics2D::SetBodySetting(const Handle entity, const Scripting::ScriptBodySetting setting,
    const double value)
{
    const auto index = world_.IndexOf(entity);
    const BodyId id = BodyAt(entity);
    if (!index || id == BodyId::kInvalid || !std::isfinite(value)) return false;
    const auto state = physics_->State(id);
    if (!state || state->type == Physics::Body2DType::Static) return false;
    if (overrides_.size() <= *index) overrides_.resize(*index + 1);
    auto& overrides = overrides_[*index];
    switch (setting)
    {
    case Scripting::ScriptBodySetting::GravityScale:
        overrides.gravityScale = static_cast<float>(value);
        physics_->SetGravityScale(id, *overrides.gravityScale);
        return true;
    case Scripting::ScriptBodySetting::Frozen:
    {
        const bool frozen = value != 0.0;
        // Only a dynamic body can be frozen; a kinematic one already holds still.
        if (frozen && !overrides.frozen && state->type != Physics::Body2DType::Dynamic) return false;
        overrides.frozen = frozen;
        // It stops now; the next tick rebuilds it kinematic or dynamic.
        if (frozen && state->type == Physics::Body2DType::Dynamic)
        {
            physics_->SetLinearVelocity(id, {});
            physics_->SetAngularVelocity(id, 0.0f);
        }
        return true;
    }
    case Scripting::ScriptBodySetting::Asleep:
        if (state->type != Physics::Body2DType::Dynamic || (value != 0.0 && value != 1.0)) return false;
        physics_->SetAwake(id, value == 0.0);
        return true;
    case Scripting::ScriptBodySetting::Layers:
        if (!IsLayerMask(value)) return false;
        overrides.layers = static_cast<std::uint32_t>(value);
        physics_->SetLayers(id, *overrides.layers, overrides.collidesWith.value_or(~0u));
        return true;
    case Scripting::ScriptBodySetting::CollidesWith:
        if (!IsLayerMask(value)) return false;
        overrides.collidesWith = static_cast<std::uint32_t>(value);
        physics_->SetLayers(id,
            overrides.layers.value_or(proxies_[*index].collider ? 1u << proxies_[*index].collider->layer : 1u),
            *overrides.collidesWith);
        return true;
    case Scripting::ScriptBodySetting::Mass:
    case Scripting::ScriptBodySetting::Grounded:
        break;
    }
    return false;
}

std::optional<double> RuntimePhysics2D::GetBodySetting(const Handle entity,
    const Scripting::ScriptBodySetting setting)
{
    const auto index = world_.IndexOf(entity);
    const BodyId id = BodyAt(entity);
    if (!index || id == BodyId::kInvalid) return std::nullopt;
    const auto state = physics_->State(id);
    if (!state) return std::nullopt;
    const Proxy& proxy = proxies_[*index];
    const BodyOverrides* overrides = *index < overrides_.size() ? &overrides_[*index] : nullptr;
    const std::uint32_t layers = overrides != nullptr && overrides->layers ? *overrides->layers
        : proxy.collider ? 1u << proxy.collider->layer : 1u;
    switch (setting)
    {
    case Scripting::ScriptBodySetting::GravityScale: return state->gravityScale;
    case Scripting::ScriptBodySetting::Frozen: return overrides != nullptr && overrides->frozen ? 1.0 : 0.0;
    case Scripting::ScriptBodySetting::Asleep:
        return state->type == Physics::Body2DType::Dynamic && !state->awake ? 1.0 : 0.0;
    case Scripting::ScriptBodySetting::Layers: return static_cast<double>(layers);
    case Scripting::ScriptBodySetting::CollidesWith:
        return static_cast<double>(overrides != nullptr && overrides->collidesWith ? *overrides->collidesWith : ~0u);
    case Scripting::ScriptBodySetting::Mass:
        // A frozen body is kinematic for now, so its mass comes from its settings.
        return proxy.rigidBody && TypeOf(proxy.rigidBody) == Physics::Body2DType::Dynamic
            ? proxy.rigidBody->mass : 0.0;
    case Scripting::ScriptBodySetting::Grounded: return physics_->Grounded(id, 0.5f) ? 1.0 : 0.0;
    }
    return std::nullopt;
}

std::optional<std::vector<RuntimePhysics2D::Handle>> RuntimePhysics2D::OverlapSphere(
    const ScriptVector3 centre, const float radius, const std::uint32_t layers, const Handle ignore)
{
    auto& physics = Physics();
    if (proxies_.size() < world_.EntityCount()) Sync(kDefaultStep);
    const BodyId skipped = ignore.IsValid() ? BodyAt(ignore) : BodyId::kInvalid;
    std::vector<Handle> handles;
    for (const auto id : physics.OverlapCircle(Flat(centre), radius, layers, skipped))
        if (const auto handle = HandleOf(id); handle.IsValid()) handles.push_back(handle);
    return handles;
}

} // namespace SagaRuntimeApp
