// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Physics/Physics2DWorld.h"
#include "SagaEngine/Physics/Physics2DWorldDetail.h"

#include <box2d/box2d.h>
#include <box2d/collision.h>
#include <box2d/math_functions.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <unordered_map>
namespace SagaEngine::Physics
{
using namespace Physics2DWorldDetail;

namespace
{
constexpr std::uint64_t kReservedBits = kOneWayBit | kTriggerBit;

// What a new contact may already overlap before a one-way platform lets it
// through: deeper means it came in from below or from the side.
constexpr float kOneWayEntryDepth = 0.05f;

/// Box2D's own b2MakeRot and b2Rot_GetAngle are fast approximations; an
/// angle a script set must come back as it was.
[[nodiscard]] b2Rot RotOf(float angle) noexcept { return {std::cos(angle), std::sin(angle)}; }

[[nodiscard]] b2Filter FilterOf(const Entry& entry) noexcept
{
    b2Filter filter = b2DefaultFilter();
    filter.categoryBits = entry.trigger ? kTriggerBit
                        : entry.oneWay ? kOneWayBit
                                       : std::uint64_t{entry.layers};
    // Everything always meets triggers and one-way platforms; their own
    // masks say what they meet.
    filter.maskBits = std::uint64_t{entry.collidesWith} | kReservedBits;
    filter.groupIndex = 0;
    return filter;
}

/// One-way platforms: a contact counts only from the platform's up side.
/// The manifold normal points from A to B.
void PreSolve(b2ShapeId shapeA, b2ShapeId shapeB, b2Manifold* manifold, void*)
{
    const Entry* a = EntryOf(shapeA);
    const Entry* b = EntryOf(shapeB);
    float side = 0.0f;
    b2BodyId platform = b2_nullBodyId;
    if (a != nullptr && a->oneWay) { side = 1.0f; platform = a->body; }
    else if (b != nullptr && b->oneWay) { side = -1.0f; platform = b->body; }
    else return;
    const b2Vec2 up = UpOf(platform);
    if (side * b2Dot(manifold->normal, up) < 0.5f)
    {
        manifold->pointCount = 0;
        return;
    }
    // A new contact that already overlaps deeply came through from below.
    for (int i = 0; i < manifold->pointCount; ++i)
    {
        const auto& point = manifold->points[i];
        if (!point.persisted && point.separation < -kOneWayEntryDepth)
        {
            manifold->pointCount = 0;
            return;
        }
    }
}

bool PreContinuous(b2ShapeId shapeA, b2ShapeId shapeB, b2Pos, b2Vec2 normal, void*)
{
    const Entry* a = EntryOf(shapeA);
    const Entry* b = EntryOf(shapeB);
    if (a != nullptr && a->oneWay) return b2Dot(normal, UpOf(a->body)) >= 0.5f;
    if (b != nullptr && b->oneWay) return -b2Dot(normal, UpOf(b->body)) >= 0.5f;
    return true;
}

[[nodiscard]] bool ValidShape(const Shape2DDesc& shape) noexcept
{
    constexpr float minimum = 0.001f;
    if (!Finite(shape.offset)) return false;
    switch (shape.type)
    {
    case Shape2DType::Box:
        return Finite(shape.halfSize) && shape.halfSize.x > minimum && shape.halfSize.y > minimum;
    case Shape2DType::Circle:
        return Finite(shape.radius) && shape.radius > minimum;
    case Shape2DType::Capsule:
        return Finite(shape.radius) && shape.radius > minimum && Finite(shape.halfHeight) &&
               shape.halfHeight >= 0.0f;
    case Shape2DType::Polygon:
        return shape.points.size() >= 3 && shape.points.size() <= kMaxPolygon2DPoints &&
               std::all_of(shape.points.begin(), shape.points.end(),
                   [](Vec2f point) { return Finite(point); });
    case Shape2DType::Edge:
        return shape.points.size() >= 2 && shape.points.size() <= kMaxEdge2DPoints &&
               std::all_of(shape.points.begin(), shape.points.end(),
                   [](Vec2f point) { return Finite(point); });
    }
    return false;
}

/// Adds the shape's Box2D shapes to `body`; false if Box2D refused all of them.
bool CreateShapes(b2BodyId body, const Shape2DDesc& shape, const b2ShapeDef& def,
                  std::vector<b2ShapeId>& out)
{
    const b2Vec2 offset = ToB2(shape.offset);
    switch (shape.type)
    {
    case Shape2DType::Box:
    {
        const b2Polygon box = b2MakeOffsetBox(shape.halfSize.x, shape.halfSize.y, offset, b2Rot_identity);
        out.push_back(b2CreatePolygonShape(body, &def, &box));
        break;
    }
    case Shape2DType::Circle:
    {
        const b2Circle circle{offset, shape.radius};
        out.push_back(b2CreateCircleShape(body, &def, &circle));
        break;
    }
    case Shape2DType::Capsule:
    {
        // Too short a capsule is a circle; Box2D refuses it as a capsule.
        if (shape.halfHeight < 2.0f * B2_LINEAR_SLOP)
        {
            const b2Circle circle{offset, shape.radius};
            out.push_back(b2CreateCircleShape(body, &def, &circle));
            break;
        }
        const b2Capsule capsule{{offset.x, offset.y - shape.halfHeight},
                                {offset.x, offset.y + shape.halfHeight}, shape.radius};
        out.push_back(b2CreateCapsuleShape(body, &def, &capsule));
        break;
    }
    case Shape2DType::Polygon:
    {
        b2Vec2 points[kMaxPolygon2DPoints];
        const int count = static_cast<int>(shape.points.size());
        for (int i = 0; i < count; ++i) points[i] = b2Add(ToB2(shape.points[static_cast<std::size_t>(i)]), offset);
        const b2Hull hull = b2ComputeHull(points, count);
        if (hull.count < 3) return false;
        const b2Polygon polygon = b2MakePolygon(&hull, 0.0f);
        out.push_back(b2CreatePolygonShape(body, &def, &polygon));
        break;
    }
    case Shape2DType::Edge:
        for (std::size_t i = 0; i + 1 < shape.points.size(); ++i)
        {
            const b2Segment segment{b2Add(ToB2(shape.points[i]), offset),
                                    b2Add(ToB2(shape.points[i + 1]), offset)};
            if (b2DistanceSquared(segment.point1, segment.point2) <= 4.0f * B2_LINEAR_SLOP * B2_LINEAR_SLOP)
                continue;
            out.push_back(b2CreateSegmentShape(body, &def, &segment));
        }
        break;
    }
    std::erase_if(out, [](b2ShapeId id) { return !b2Shape_IsValid(id); });
    return !out.empty();
}

} // namespace

Physics2DWorld::Physics2DWorld(const Physics2DConfig& config) : impl_(std::make_unique<Impl>())
{
    b2WorldDef def = b2DefaultWorldDef();
    def.gravity = Finite(config.gravity) ? ToB2(config.gravity) : b2Vec2{0.0f, -9.81f};
    // Scripts and the game loop run on one thread; so does the solver.
    def.workerCount = 1;
    impl_->world = b2CreateWorld(&def);
    impl_->subSteps = std::clamp(config.subSteps, 1, 16);
    b2World_SetPreSolveCallback(impl_->world, PreSolve, PreContinuous, nullptr);
}

Physics2DWorld::~Physics2DWorld() = default;
Physics2DWorld::Physics2DWorld(Physics2DWorld&&) noexcept = default;
Physics2DWorld& Physics2DWorld::operator=(Physics2DWorld&&) noexcept = default;

Body2DId Physics2DWorld::AddBody(const Body2DDesc& desc)
{
    if (!ValidShape(desc.shape) || !Finite(desc.position) || !Finite(desc.angle) ||
        !Finite(desc.mass) || !Finite(desc.friction) || !Finite(desc.restitution) ||
        !Finite(desc.linearDamping) || !Finite(desc.angularDamping) || !Finite(desc.gravityScale))
        return Body2DId::kInvalid;

    auto entry = std::make_unique<Entry>();
    entry->id = impl_->nextId;
    entry->type = desc.type;
    entry->userData = desc.userData;
    entry->layers = desc.layers;
    entry->collidesWith = desc.collidesWith;
    entry->trigger = desc.isTrigger;
    entry->oneWay = desc.oneWay && !desc.isTrigger;

    b2BodyDef body = b2DefaultBodyDef();
    body.type = ToB2(desc.type);
    body.position = ToPos(desc.position);
    body.rotation = RotOf(desc.angle);
    body.linearDamping = std::max(0.0f, desc.linearDamping);
    body.angularDamping = std::max(0.0f, desc.angularDamping);
    body.gravityScale = desc.gravityScale;
    body.motionLocks.angularZ = desc.fixedRotation;
    body.isBullet = desc.bullet;
    body.userData = entry.get();
    entry->body = b2CreateBody(impl_->world, &body);

    b2ShapeDef shape = b2DefaultShapeDef();
    shape.userData = entry.get();
    shape.density = 1.0f;
    shape.material.friction = std::max(0.0f, desc.friction);
    shape.material.restitution = std::clamp(desc.restitution, 0.0f, 1.0f);
    shape.filter = FilterOf(*entry);
    shape.isSensor = entry->trigger;
    // Sensors see only shapes that ask to be seen, and only report when
    // they ask too.
    shape.enableSensorEvents = true;
    shape.enableContactEvents = false;
    shape.enablePreSolveEvents = entry->oneWay;
    if (!CreateShapes(entry->body, desc.shape, shape, entry->shapes))
    {
        b2DestroyBody(entry->body);
        return Body2DId::kInvalid;
    }

    if (desc.type == Body2DType::Dynamic)
    {
        // Saga gives a body its mass; Box2D derives it from area. Keep the
        // shape's mass distribution, scaled to the asked-for mass.
        const float mass = desc.mass > 0.0f ? desc.mass : 1.0f;
        b2MassData data = b2Body_GetMassData(entry->body);
        if (data.mass > 0.0f)
        {
            data.rotationalInertia *= mass / data.mass;
            data.mass = mass;
        }
        else
        {
            // An edge has no area: treat it as a thin rod of that mass.
            data.mass = mass;
            data.center = ToB2(desc.shape.offset);
            data.rotationalInertia = mass * 0.1f;
        }
        b2Body_SetMassData(entry->body, data);
    }

    const auto id = static_cast<Body2DId>(impl_->nextId++);
    impl_->bodies.emplace(entry->id, std::move(entry));
    return id;
}

void Physics2DWorld::RemoveBody(Body2DId id)
{
    const auto found = impl_->bodies.find(static_cast<std::uint32_t>(id));
    if (found == impl_->bodies.end()) return;
    // Box2D takes a body's joints with it; forget them first.
    std::vector<std::uint32_t> attached;
    for (const auto& [jointId, joint] : impl_->joints)
        if (joint.bodyA == id || joint.bodyB == id) attached.push_back(jointId);
    for (const auto jointId : attached) impl_->DropJoint(jointId);
    if (b2Body_IsValid(found->second->body)) b2DestroyBody(found->second->body);
    impl_->bodies.erase(found);
}

bool Physics2DWorld::Contains(Body2DId id) const noexcept { return impl_->Find(id) != nullptr; }

std::size_t Physics2DWorld::BodyCount() const noexcept { return impl_->bodies.size(); }

std::uint32_t Physics2DWorld::UserData(Body2DId id) const noexcept
{
    const Entry* entry = impl_->Find(id);
    return entry != nullptr ? entry->userData : 0u;
}

std::optional<Body2DState> Physics2DWorld::State(Body2DId id) const
{
    const Entry* entry = impl_->Find(id);
    if (entry == nullptr) return std::nullopt;
    Body2DState state;
    state.type = entry->type;
    state.position = FromPos(b2Body_GetPosition(entry->body));
    state.angle = AngleOf(b2Body_GetRotation(entry->body));
    state.velocity = FromB2(b2Body_GetLinearVelocity(entry->body));
    state.angularVelocity = b2Body_GetAngularVelocity(entry->body);
    state.gravityScale = b2Body_GetGravityScale(entry->body);
    state.awake = b2Body_IsAwake(entry->body);
    state.userData = entry->userData;
    return state;
}

void Physics2DWorld::SetTransform(Body2DId id, Vec2f position, float angle)
{
    Entry* entry = impl_->Find(id);
    if (entry == nullptr || !Finite(position) || !Finite(angle)) return;
    b2Body_SetTransform(entry->body, ToPos(position), RotOf(angle));
    b2Body_SetAwake(entry->body, true);
}

void Physics2DWorld::MoveKinematic(Body2DId id, Vec2f position, float angle, float stepSeconds)
{
    Entry* entry = impl_->Find(id);
    if (entry == nullptr || !Finite(position) || !Finite(angle) || !(stepSeconds > 0.0f)) return;
    if (entry->type != Body2DType::Kinematic)
    {
        SetTransform(id, position, angle);
        return;
    }
    b2WorldTransform target{};
    target.p = ToPos(position);
    target.q = RotOf(angle);
    b2Body_SetTargetTransform(entry->body, target, stepSeconds, true);
}

void Physics2DWorld::SetLinearVelocity(Body2DId id, Vec2f velocity)
{
    if (Entry* entry = impl_->Find(id); entry != nullptr && entry->type != Body2DType::Static && Finite(velocity))
        b2Body_SetLinearVelocity(entry->body, ToB2(velocity));
}

void Physics2DWorld::SetAngularVelocity(Body2DId id, float radiansPerSecond)
{
    if (Entry* entry = impl_->Find(id); entry != nullptr && entry->type != Body2DType::Static &&
                                        Finite(radiansPerSecond))
        b2Body_SetAngularVelocity(entry->body, radiansPerSecond);
}

void Physics2DWorld::ApplyForce(Body2DId id, Vec2f force)
{
    if (Entry* entry = impl_->Moving(id); entry != nullptr && Finite(force))
        b2Body_ApplyForceToCenter(entry->body, ToB2(force), true);
}

void Physics2DWorld::ApplyForceAtPoint(Body2DId id, Vec2f force, Vec2f point)
{
    if (Entry* entry = impl_->Moving(id); entry != nullptr && Finite(force) && Finite(point))
        b2Body_ApplyForce(entry->body, ToB2(force), ToPos(point), true);
}

void Physics2DWorld::ApplyImpulse(Body2DId id, Vec2f impulse)
{
    if (Entry* entry = impl_->Moving(id); entry != nullptr && Finite(impulse))
        b2Body_ApplyLinearImpulseToCenter(entry->body, ToB2(impulse), true);
}

void Physics2DWorld::ApplyImpulseAtPoint(Body2DId id, Vec2f impulse, Vec2f point)
{
    if (Entry* entry = impl_->Moving(id); entry != nullptr && Finite(impulse) && Finite(point))
        b2Body_ApplyLinearImpulse(entry->body, ToB2(impulse), ToPos(point), true);
}

void Physics2DWorld::ApplyTorque(Body2DId id, float torque)
{
    if (Entry* entry = impl_->Moving(id); entry != nullptr && Finite(torque))
        b2Body_ApplyTorque(entry->body, torque, true);
}

void Physics2DWorld::SetGravityScale(Body2DId id, float scale)
{
    if (Entry* entry = impl_->Find(id); entry != nullptr && Finite(scale))
    {
        b2Body_SetGravityScale(entry->body, scale);
        b2Body_SetAwake(entry->body, true);
    }
}

void Physics2DWorld::SetAwake(Body2DId id, bool awake)
{
    Entry* entry = impl_->Moving(id);
    if (entry == nullptr) return;
    if (!awake)
    {
        b2Body_SetLinearVelocity(entry->body, b2Vec2_zero);
        b2Body_SetAngularVelocity(entry->body, 0.0f);
    }
    b2Body_SetAwake(entry->body, awake);
}

bool Physics2DWorld::Grounded(Body2DId id, float minNormalY) const
{
    const Entry* self = impl_->Find(id);
    if (self == nullptr || self->trigger) return false;
    const int capacity = b2Body_GetContactCapacity(self->body);
    if (capacity <= 0) return false;
    std::vector<b2ContactData> contacts(static_cast<std::size_t>(capacity));
    const int count = b2Body_GetContactData(self->body, contacts.data(), capacity);
    for (int i = 0; i < count; ++i)
    {
        const auto& contact = contacts[static_cast<std::size_t>(i)];
        if (contact.manifold.pointCount <= 0) continue;
        // The normal points from A to B: up into B when A is below it.
        const float up = EntryOf(contact.shapeIdB) == self ? contact.manifold.normal.y
                                                           : -contact.manifold.normal.y;
        if (up >= minNormalY) return true;
    }
    return false;
}

void Physics2DWorld::SetLayers(Body2DId id, std::uint32_t layers, std::uint32_t collidesWith)
{
    Entry* entry = impl_->Find(id);
    if (entry == nullptr) return;
    entry->layers = layers;
    entry->collidesWith = collidesWith;
    const b2Filter filter = FilterOf(*entry);
    for (const auto shape : entry->shapes) b2Shape_SetFilter(shape, filter);
}

void Physics2DWorld::Step(float seconds)
{
    if (!(seconds > 0.0f) || !Finite(seconds)) return;
    b2World_Step(impl_->world, seconds, impl_->subSteps);
    // Joints that pulled past their break force. The events point into
    // Box2D's own buffer, which destroying a joint invalidates.
    const b2JointEvents events = b2World_GetJointEvents(impl_->world);
    std::vector<std::uint32_t> breaking;
    for (int i = 0; i < events.count; ++i)
    {
        const auto id = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(events.jointEvents[i].userData));
        if (id != 0 && std::find(breaking.begin(), breaking.end(), id) == breaking.end()) breaking.push_back(id);
    }
    for (const auto id : breaking)
    {
        if (!impl_->joints.contains(id)) continue;
        impl_->DropJoint(id);
        impl_->broken.push_back(static_cast<Joint2DId>(id));
    }
}

} // namespace SagaEngine::Physics
