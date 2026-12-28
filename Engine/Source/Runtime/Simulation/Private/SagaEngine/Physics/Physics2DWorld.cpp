// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Physics/Physics2DWorld.h"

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
namespace
{
// Box2D filters with 64 bits; layers use the low 32. Two more bits keep
// triggers and one-way platforms apart, so queries can leave them out.
constexpr std::uint64_t kOneWayBit = std::uint64_t{1} << 32;
constexpr std::uint64_t kTriggerBit = std::uint64_t{1} << 33;
constexpr std::uint64_t kReservedBits = kOneWayBit | kTriggerBit;
constexpr std::uint64_t kLayerBits = 0xFFFFFFFFull;
// What a new contact may already overlap before a one-way platform lets it
// through: deeper means it came in from below or from the side.
constexpr float kOneWayEntryDepth = 0.05f;
constexpr int kMoverIterations = 5;
constexpr int kMoverPlaneCapacity = 16;
constexpr float kGroundProbe = 0.04f;

[[nodiscard]] bool Finite(float value) noexcept { return std::isfinite(value); }
[[nodiscard]] bool Finite(Vec2f value) noexcept { return Finite(value.x) && Finite(value.y); }

[[nodiscard]] b2Vec2 ToB2(Vec2f value) noexcept { return {value.x, value.y}; }
[[nodiscard]] b2Pos ToPos(Vec2f value) noexcept { return {value.x, value.y}; }
[[nodiscard]] Vec2f FromB2(b2Vec2 value) noexcept { return {value.x, value.y}; }
[[nodiscard]] Vec2f FromPos(b2Pos value) noexcept
{
    return {static_cast<float>(value.x), static_cast<float>(value.y)};
}

/// Box2D's own b2MakeRot and b2Rot_GetAngle are fast approximations; an
/// angle a script set must come back as it was.
[[nodiscard]] b2Rot RotOf(float angle) noexcept { return {std::cos(angle), std::sin(angle)}; }
[[nodiscard]] float AngleOf(b2Rot rotation) noexcept { return std::atan2(rotation.s, rotation.c); }

[[nodiscard]] b2BodyType ToB2(Body2DType type) noexcept
{
    switch (type)
    {
    case Body2DType::Static: return b2_staticBody;
    case Body2DType::Kinematic: return b2_kinematicBody;
    case Body2DType::Dynamic: break;
    }
    return b2_dynamicBody;
}

struct Entry
{
    std::uint32_t id = 0;
    b2BodyId body = b2_nullBodyId;
    std::vector<b2ShapeId> shapes;
    Body2DType type = Body2DType::Static;
    std::uint32_t userData = 0;
    std::uint32_t layers = 1u;
    std::uint32_t collidesWith = ~0u;
    bool trigger = false;
    bool oneWay = false;
};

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

[[nodiscard]] Entry* EntryOf(b2ShapeId shape) noexcept
{
    return static_cast<Entry*>(b2Shape_GetUserData(shape));
}

/// The body's own up, its local +Y in the world.
[[nodiscard]] b2Vec2 UpOf(b2BodyId body) noexcept
{
    const b2Rot rotation = b2Body_GetRotation(body);
    return {-rotation.s, rotation.c};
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

struct RayContext
{
    const Entry* ignore = nullptr;
    bool includeTriggers = false;
    Ray2DHit best;
    float fraction = 2.0f;
};

float RayCallback(b2ShapeId shape, b2Pos point, b2Vec2 normal, float fraction, void* context)
{
    auto& ray = *static_cast<RayContext*>(context);
    const Entry* entry = EntryOf(shape);
    if (entry == nullptr || entry == ray.ignore) return -1.0f;
    if (entry->trigger && !ray.includeTriggers) return -1.0f;
    if (fraction < ray.fraction)
    {
        ray.fraction = fraction;
        ray.best.hit = true;
        ray.best.body = static_cast<Body2DId>(entry->id);
        ray.best.userData = entry->userData;
        ray.best.point = FromPos(point);
        ray.best.normal = FromB2(normal);
    }
    return fraction;
}

struct OverlapContext
{
    const Entry* ignore = nullptr;
    std::vector<Body2DId> found;
};

bool OverlapCallback(b2ShapeId shape, void* context)
{
    auto& overlap = *static_cast<OverlapContext*>(context);
    const Entry* entry = EntryOf(shape);
    if (entry == nullptr || entry == overlap.ignore || entry->trigger) return true;
    const auto id = static_cast<Body2DId>(entry->id);
    if (std::find(overlap.found.begin(), overlap.found.end(), id) == overlap.found.end())
        overlap.found.push_back(id);
    return true;
}

struct MoverContext
{
    b2CollisionPlane planes[kMoverPlaneCapacity];
    const Entry* owners[kMoverPlaneCapacity] = {};
    int count = 0;
    /// One-way platforms hold the character only while it stands on them.
    bool oneWaySolid = false;
};

bool PlaneCallback(b2ShapeId shape, const b2PlaneResult* result, void* context)
{
    auto& mover = *static_cast<MoverContext*>(context);
    const Entry* entry = EntryOf(shape);
    if (entry == nullptr || entry->trigger || !result->hit) return true;
    if (entry->oneWay && (!mover.oneWaySolid ||
                          b2Dot(result->plane.normal, UpOf(entry->body)) < 0.5f))
        return true;
    if (mover.count >= kMoverPlaneCapacity) return false;
    mover.planes[mover.count] = {result->plane, FLT_MAX, 0.0f, true};
    mover.owners[mover.count] = entry;
    ++mover.count;
    return true;
}

/// The highest point of a shape, in the world.
[[nodiscard]] float TopOf(b2ShapeId shape) noexcept
{
    const b2BodyId body = b2Shape_GetBody(shape);
    float top = -FLT_MAX;
    const auto lift = [&](b2Vec2 local, float radius)
    { top = std::max(top, static_cast<float>(b2Body_GetWorldPoint(body, local).y) + radius); };
    switch (b2Shape_GetType(shape))
    {
    case b2_circleShape:
    {
        const b2Circle circle = b2Shape_GetCircle(shape);
        lift(circle.center, circle.radius);
        break;
    }
    case b2_capsuleShape:
    {
        const b2Capsule capsule = b2Shape_GetCapsule(shape);
        lift(capsule.center1, capsule.radius);
        lift(capsule.center2, capsule.radius);
        break;
    }
    case b2_segmentShape:
    {
        const b2Segment segment = b2Shape_GetSegment(shape);
        lift(segment.point1, 0.0f);
        lift(segment.point2, 0.0f);
        break;
    }
    case b2_polygonShape:
    {
        const b2Polygon polygon = b2Shape_GetPolygon(shape);
        for (int i = 0; i < polygon.count; ++i) lift(polygon.vertices[i], polygon.radius);
        break;
    }
    default:
        top = static_cast<float>(b2Shape_GetBounds(shape).upperBound.y);
        break;
    }
    return top;
}

struct OneWayInside
{
    float bottom = 0.0f;
    bool inside = false;
};

bool OneWayInsideCallback(b2ShapeId shape, void* context)
{
    auto& check = *static_cast<OneWayInside*>(context);
    const Entry* entry = EntryOf(shape);
    if (entry == nullptr || !entry->oneWay) return true;
    if (TopOf(shape) > check.bottom + 2.0f * B2_LINEAR_SLOP)
    {
        check.inside = true;
        return false;
    }
    return true;
}

} // namespace

struct JointEntry
{
    b2JointId joint = b2_nullJointId;
    Joint2DType type = Joint2DType::Hinge;
    Body2DId bodyA = Body2DId::kInvalid;
    Body2DId bodyB = Body2DId::kInvalid;
};

[[nodiscard]] bool Finite(const Joint2DDesc& desc) noexcept
{
    return Finite(desc.anchor) && Finite(desc.anchorB) && Finite(desc.axis) && Finite(desc.lower) &&
           Finite(desc.upper) && Finite(desc.motorSpeed) && Finite(desc.maxMotorForce) &&
           Finite(desc.springHertz) && Finite(desc.springDamping) && Finite(desc.breakForce) &&
           Finite(desc.breakTorque);
}

/// How far body B's joint frame has turned against body A's.
[[nodiscard]] float FrameAngle(b2JointId joint) noexcept
{
    const b2Rot frameA = b2MulRot(b2Body_GetRotation(b2Joint_GetBodyA(joint)), b2Joint_GetLocalFrameA(joint).q);
    const b2Rot frameB = b2MulRot(b2Body_GetRotation(b2Joint_GetBodyB(joint)), b2Joint_GetLocalFrameB(joint).q);
    return AngleOf(b2InvMulRot(frameA, frameB));
}

/// How far body B's joint point has moved from body A's along A's frame axis.
[[nodiscard]] float FrameTranslation(b2JointId joint) noexcept
{
    const b2BodyId bodyA = b2Joint_GetBodyA(joint);
    const b2BodyId bodyB = b2Joint_GetBodyB(joint);
    const b2Transform frameA = b2Joint_GetLocalFrameA(joint);
    const Vec2f pointA = FromPos(b2Body_GetWorldPoint(bodyA, frameA.p));
    const Vec2f pointB = FromPos(b2Body_GetWorldPoint(bodyB, b2Joint_GetLocalFrameB(joint).p));
    const b2Rot axis = b2MulRot(b2Body_GetRotation(bodyA), frameA.q);
    return (pointB.x - pointA.x) * axis.c + (pointB.y - pointA.y) * axis.s;
}

struct Physics2DWorld::Impl
{
    b2WorldId world = b2_nullWorldId;
    int subSteps = 4;
    std::uint32_t nextId = 1;
    std::unordered_map<std::uint32_t, std::unique_ptr<Entry>> bodies;
    std::uint32_t nextJointId = 1;
    std::unordered_map<std::uint32_t, JointEntry> joints;
    std::vector<Joint2DId> broken;
    /// What a joint pinned to the world hangs on: a static body with no shape.
    b2BodyId ground = b2_nullBodyId;

    [[nodiscard]] b2BodyId Ground()
    {
        if (!b2Body_IsValid(ground))
        {
            b2BodyDef def = b2DefaultBodyDef();
            def.type = b2_staticBody;
            ground = b2CreateBody(world, &def);
        }
        return ground;
    }

    [[nodiscard]] const JointEntry* FindJoint(Joint2DId id) const noexcept
    {
        const auto found = joints.find(static_cast<std::uint32_t>(id));
        return found == joints.end() || !b2Joint_IsValid(found->second.joint) ? nullptr : &found->second;
    }

    void DropJoint(std::uint32_t id)
    {
        const auto found = joints.find(id);
        if (found == joints.end()) return;
        if (b2Joint_IsValid(found->second.joint)) b2DestroyJoint(found->second.joint);
        joints.erase(found);
    }

    ~Impl()
    {
        if (b2World_IsValid(world)) b2DestroyWorld(world);
    }

    [[nodiscard]] Entry* Find(Body2DId id) const noexcept
    {
        const auto found = bodies.find(static_cast<std::uint32_t>(id));
        return found == bodies.end() ? nullptr : found->second.get();
    }

    [[nodiscard]] Entry* Moving(Body2DId id) const noexcept
    {
        Entry* entry = Find(id);
        return entry != nullptr && entry->type == Body2DType::Dynamic ? entry : nullptr;
    }
};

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

Joint2DId Physics2DWorld::AddJoint(const Joint2DDesc& desc)
{
    const Entry* hanging = impl_->Find(desc.bodyA);
    const Entry* holder = desc.bodyB == Body2DId::kInvalid ? nullptr : impl_->Find(desc.bodyB);
    if (hanging == nullptr || (desc.bodyB != Body2DId::kInvalid && holder == nullptr) || desc.bodyA == desc.bodyB ||
        !Finite(desc) || desc.maxMotorForce < 0.0f || desc.springHertz < 0.0f || desc.springDamping < 0.0f ||
        desc.breakForce < 0.0f || desc.breakTorque < 0.0f || (desc.limit && desc.lower > desc.upper))
        return Joint2DId::kInvalid;
    const bool sliding = desc.type == Joint2DType::Slider || desc.type == Joint2DType::Wheel;
    const float axisLength = std::hypot(desc.axis.x, desc.axis.y);
    if (sliding && !(axisLength > 1e-6f)) return Joint2DId::kInvalid;

    // In Box2D's terms the holder is body A, and the joint frames sit on the
    // anchor turned to the axis, so every joint starts at angle and
    // translation 0.
    const b2BodyId bodyA = holder != nullptr ? holder->body : impl_->Ground();
    const b2BodyId bodyB = hanging->body;
    const b2Rot along = sliding ? b2Rot{desc.axis.x / axisLength, desc.axis.y / axisLength} : b2Rot_identity;
    const Vec2f pointA = desc.type == Joint2DType::Distance ? desc.anchorB : desc.anchor;
    const auto id = impl_->nextJointId;
    const auto frame = [&](b2JointDef& def)
    {
        def.userData = reinterpret_cast<void*>(static_cast<std::uintptr_t>(id));
        def.bodyIdA = bodyA;
        def.bodyIdB = bodyB;
        def.localFrameA = {b2Body_GetLocalPoint(bodyA, ToPos(pointA)), b2InvMulRot(b2Body_GetRotation(bodyA), along)};
        def.localFrameB = {b2Body_GetLocalPoint(bodyB, ToPos(desc.anchor)), b2InvMulRot(b2Body_GetRotation(bodyB), along)};
        def.collideConnected = desc.collideConnected;
        def.forceThreshold = desc.breakForce > 0.0f ? desc.breakForce : FLT_MAX;
        def.torqueThreshold = desc.breakTorque > 0.0f ? desc.breakTorque : FLT_MAX;
    };
    constexpr float kMostTurn = 0.99f * 3.14159265f;
    const bool spring = desc.springHertz > 0.0f;
    b2JointId joint = b2_nullJointId;
    switch (desc.type)
    {
    case Joint2DType::Hinge:
    {
        b2RevoluteJointDef def = b2DefaultRevoluteJointDef();
        frame(def.base);
        def.enableSpring = spring;
        def.hertz = desc.springHertz;
        def.dampingRatio = desc.springDamping;
        def.targetAngle = 0.0f;
        // Box2D checks the limits even when they are off.
        def.enableLimit = desc.limit;
        if (desc.limit)
        {
            def.lowerAngle = std::clamp(desc.lower, -kMostTurn, kMostTurn);
            def.upperAngle = std::clamp(desc.upper, -kMostTurn, kMostTurn);
        }
        def.enableMotor = desc.motor;
        def.motorSpeed = desc.motorSpeed;
        def.maxMotorTorque = desc.maxMotorForce;
        joint = b2CreateRevoluteJoint(impl_->world, &def);
        break;
    }
    case Joint2DType::Distance:
    {
        b2DistanceJointDef def = b2DefaultDistanceJointDef();
        frame(def.base);
        def.length = std::hypot(desc.anchor.x - desc.anchorB.x, desc.anchor.y - desc.anchorB.y);
        // A limit without a spring is a rope: free inside the limit.
        def.enableSpring = spring || desc.limit;
        def.hertz = desc.springHertz;
        def.dampingRatio = desc.springDamping;
        def.enableLimit = desc.limit;
        if (desc.limit)
        {
            def.minLength = std::max(desc.lower, 0.0f);
            def.maxLength = std::max(desc.upper, def.minLength);
        }
        def.enableMotor = desc.motor;
        def.motorSpeed = desc.motorSpeed;
        def.maxMotorForce = desc.maxMotorForce;
        joint = b2CreateDistanceJoint(impl_->world, &def);
        break;
    }
    case Joint2DType::Slider:
    {
        b2PrismaticJointDef def = b2DefaultPrismaticJointDef();
        frame(def.base);
        def.enableSpring = spring;
        def.hertz = desc.springHertz;
        def.dampingRatio = desc.springDamping;
        def.targetTranslation = 0.0f;
        def.enableLimit = desc.limit;
        if (desc.limit)
        {
            def.lowerTranslation = desc.lower;
            def.upperTranslation = desc.upper;
        }
        def.enableMotor = desc.motor;
        def.motorSpeed = desc.motorSpeed;
        def.maxMotorForce = desc.maxMotorForce;
        joint = b2CreatePrismaticJoint(impl_->world, &def);
        break;
    }
    case Joint2DType::Wheel:
    {
        b2WheelJointDef def = b2DefaultWheelJointDef();
        frame(def.base);
        def.enableSpring = spring;
        def.hertz = desc.springHertz;
        def.dampingRatio = desc.springDamping;
        def.enableLimit = desc.limit;
        if (desc.limit)
        {
            def.lowerTranslation = desc.lower;
            def.upperTranslation = desc.upper;
        }
        def.enableMotor = desc.motor;
        def.motorSpeed = desc.motorSpeed;
        def.maxMotorTorque = desc.maxMotorForce;
        joint = b2CreateWheelJoint(impl_->world, &def);
        break;
    }
    case Joint2DType::Weld:
    {
        b2WeldJointDef def = b2DefaultWeldJointDef();
        frame(def.base);
        def.linearHertz = desc.springHertz;
        def.angularHertz = desc.springHertz;
        def.linearDampingRatio = desc.springDamping;
        def.angularDampingRatio = desc.springDamping;
        joint = b2CreateWeldJoint(impl_->world, &def);
        break;
    }
    }
    if (!b2Joint_IsValid(joint)) return Joint2DId::kInvalid;
    ++impl_->nextJointId;
    impl_->joints.emplace(id, JointEntry{joint, desc.type, desc.bodyA, desc.bodyB});
    b2Joint_WakeBodies(joint);
    return static_cast<Joint2DId>(id);
}

void Physics2DWorld::RemoveJoint(Joint2DId id) { impl_->DropJoint(static_cast<std::uint32_t>(id)); }

bool Physics2DWorld::ContainsJoint(Joint2DId id) const noexcept { return impl_->FindJoint(id) != nullptr; }

std::size_t Physics2DWorld::JointCount() const noexcept { return impl_->joints.size(); }

std::optional<Joint2DState> Physics2DWorld::JointState(Joint2DId id) const
{
    const JointEntry* entry = impl_->FindJoint(id);
    if (entry == nullptr) return std::nullopt;
    Joint2DState state;
    state.type = entry->type;
    state.bodyA = entry->bodyA;
    state.bodyB = entry->bodyB;
    state.angle = FrameAngle(entry->joint);
    state.translation = entry->type == Joint2DType::Distance ? b2DistanceJoint_GetCurrentLength(entry->joint)
                                                             : FrameTranslation(entry->joint);
    state.force = FromB2(b2Joint_GetConstraintForce(entry->joint));
    state.torque = b2Joint_GetConstraintTorque(entry->joint);
    return state;
}

void Physics2DWorld::SetJointMotor(Joint2DId id, bool on, float speed, float maxForce)
{
    const JointEntry* entry = impl_->FindJoint(id);
    if (entry == nullptr || !Finite(speed) || !Finite(maxForce) || maxForce < 0.0f) return;
    const b2JointId joint = entry->joint;
    switch (entry->type)
    {
    case Joint2DType::Hinge:
        b2RevoluteJoint_EnableMotor(joint, on);
        b2RevoluteJoint_SetTargetMotorSpeed(joint, speed);
        b2RevoluteJoint_SetMaxMotorTorque(joint, maxForce);
        break;
    case Joint2DType::Distance:
        b2DistanceJoint_EnableMotor(joint, on);
        b2DistanceJoint_SetTargetMotorSpeed(joint, speed);
        b2DistanceJoint_SetMaxMotorForce(joint, maxForce);
        break;
    case Joint2DType::Slider:
        b2PrismaticJoint_EnableMotor(joint, on);
        b2PrismaticJoint_SetTargetMotorSpeed(joint, speed);
        b2PrismaticJoint_SetMaxMotorForce(joint, maxForce);
        break;
    case Joint2DType::Wheel:
        b2WheelJoint_EnableMotor(joint, on);
        b2WheelJoint_SetTargetMotorSpeed(joint, speed);
        b2WheelJoint_SetMaxMotorTorque(joint, maxForce);
        break;
    case Joint2DType::Weld: return;
    }
    b2Joint_WakeBodies(joint);
}

std::vector<Joint2DId> Physics2DWorld::TakeBrokenJoints()
{
    std::vector<Joint2DId> broken;
    broken.swap(impl_->broken);
    return broken;
}

Ray2DHit Physics2DWorld::Raycast(Vec2f origin, Vec2f direction, float maxDistance,
                                 std::uint32_t layers, Body2DId ignore, bool includeTriggers) const
{
    Ray2DHit none;
    const float length = std::sqrt(direction.x * direction.x + direction.y * direction.y);
    if (!Finite(origin) || !Finite(direction) || !(length > 1.0e-6f) || !(maxDistance > 0.0f) ||
        !Finite(maxDistance))
        return none;
    const b2Vec2 translation{direction.x / length * maxDistance, direction.y / length * maxDistance};
    RayContext context;
    context.ignore = impl_->Find(ignore);
    context.includeTriggers = includeTriggers;
    b2QueryFilter filter = b2DefaultQueryFilter();
    filter.categoryBits = ~std::uint64_t{0};
    filter.maskBits = std::uint64_t{layers} | kOneWayBit | (includeTriggers ? kTriggerBit : 0u);
    (void)b2World_CastRay(impl_->world, ToPos(origin), translation, filter, RayCallback, &context);
    if (context.best.hit) context.best.distance = context.fraction * maxDistance;
    return context.best;
}

std::vector<Body2DId> Physics2DWorld::OverlapCircle(Vec2f centre, float radius,
                                                    std::uint32_t layers, Body2DId ignore) const
{
    if (!Finite(centre) || !(radius > 0.0f) || !Finite(radius)) return {};
    OverlapContext context;
    context.ignore = impl_->Find(ignore);
    const b2Vec2 point = ToB2(centre);
    const b2ShapeProxy proxy = b2MakeProxy(&point, 1, radius);
    b2QueryFilter filter = b2DefaultQueryFilter();
    filter.categoryBits = ~std::uint64_t{0};
    filter.maskBits = std::uint64_t{layers} | kOneWayBit;
    (void)b2World_OverlapShape(impl_->world, b2Pos_zero, &proxy, filter, OverlapCallback, &context);
    return context.found;
}

std::vector<Body2DId> Physics2DWorld::Touching(Body2DId id) const
{
    const Entry* self = impl_->Find(id);
    if (self == nullptr) return {};
    std::vector<Body2DId> touching;
    const auto add = [&](const Entry* other)
    {
        if (other == nullptr || other == self) return;
        const auto otherId = static_cast<Body2DId>(other->id);
        if (std::find(touching.begin(), touching.end(), otherId) == touching.end())
            touching.push_back(otherId);
    };
    const int capacity = b2Body_GetContactCapacity(self->body);
    if (capacity > 0)
    {
        std::vector<b2ContactData> contacts(static_cast<std::size_t>(capacity));
        const int count = b2Body_GetContactData(self->body, contacts.data(), capacity);
        for (int i = 0; i < count; ++i)
        {
            const auto& contact = contacts[static_cast<std::size_t>(i)];
            if (contact.manifold.pointCount <= 0) continue;
            const Entry* a = EntryOf(contact.shapeIdA);
            add(a == self ? EntryOf(contact.shapeIdB) : a);
        }
    }
    const auto visitorsOf = [](const Entry& sensor, std::vector<b2ShapeId>& out)
    {
        for (const auto shape : sensor.shapes)
        {
            const int sensorCapacity = b2Shape_GetSensorCapacity(shape);
            if (sensorCapacity <= 0) continue;
            const auto start = out.size();
            out.resize(start + static_cast<std::size_t>(sensorCapacity));
            const int count = b2Shape_GetSensorData(shape, out.data() + start, sensorCapacity);
            out.resize(start + static_cast<std::size_t>(std::max(0, count)));
        }
    };
    std::vector<b2ShapeId> visitors;
    if (self->trigger)
    {
        visitorsOf(*self, visitors);
        for (const auto visitor : visitors)
            if (b2Shape_IsValid(visitor)) add(EntryOf(visitor));
        return touching;
    }
    for (const auto& [_, other] : impl_->bodies)
    {
        if (!other->trigger || other.get() == self) continue;
        visitors.clear();
        visitorsOf(*other, visitors);
        for (const auto visitor : visitors)
            if (b2Shape_IsValid(visitor) && EntryOf(visitor) == self)
            {
                add(other.get());
                break;
            }
    }
    return touching;
}

Character2DMove Physics2DWorld::MoveCharacter(Vec2f position, Vec2f displacement,
                                              const Character2DSettings& settings)
{
    Character2DMove move;
    move.position = position;
    if (!Finite(position) || !Finite(displacement) || !(settings.radius > 0.0f) ||
        !Finite(settings.radius) || !(settings.halfHeight >= 0.0f) || !Finite(settings.halfHeight))
        return move;

    // The character's own collider would stop every move it makes.
    Entry* self = impl_->Find(settings.self);
    const bool reenable = self != nullptr && b2Body_IsEnabled(self->body);
    if (reenable) b2Body_Disable(self->body);

    const float halfHeight = std::max(settings.halfHeight, 2.0f * B2_LINEAR_SLOP);
    const b2Vec2 centre = Finite(settings.offset) ? ToB2(settings.offset) : b2Vec2_zero;
    const b2Capsule capsule{{centre.x, centre.y - halfHeight}, {centre.x, centre.y + halfHeight},
                            settings.radius};
    const float minGround = std::clamp(settings.minGroundNormalY, 0.0f, 1.0f);

    // A one-way platform holds the character only from above: while it
    // rises, and while any part of it is still inside one, they let it pass.
    OneWayInside inside;
    inside.bottom = position.y + centre.y - halfHeight - settings.radius;
    {
        const b2Vec2 ends[2] = {capsule.center1, capsule.center2};
        const b2ShapeProxy proxy = b2MakeProxy(ends, 2, settings.radius);
        b2QueryFilter only = b2DefaultQueryFilter();
        only.categoryBits = ~std::uint64_t{0};
        only.maskBits = kOneWayBit;
        (void)b2World_OverlapShape(impl_->world, ToPos(position), &proxy, only,
                                   OneWayInsideCallback, &inside);
    }
    const bool oneWaySolid = displacement.y <= 1.0e-5f && !inside.inside;

    b2QueryFilter filter = b2DefaultQueryFilter();
    filter.categoryBits = ~std::uint64_t{0};
    filter.maskBits = (std::uint64_t{settings.collidesWith} & kLayerBits) | (oneWaySolid ? kOneWayBit : 0u);

    MoverContext mover;
    mover.oneWaySolid = oneWaySolid;
    b2Pos at = ToPos(position);
    const b2Pos target = b2OffsetPos(at, ToB2(displacement));
    constexpr float tolerance = 0.005f;
    for (int iteration = 0; iteration < kMoverIterations; ++iteration)
    {
        mover.count = 0;
        b2World_CollideMover(impl_->world, at, &capsule, filter, PlaneCallback, &mover);
        const b2PlaneSolverResult solved = b2SolvePlanes(b2SubPos(target, at), mover.planes, mover.count);
        const float fraction = b2World_CastMover(impl_->world, at, &capsule, solved.delta, filter);
        const b2Vec2 step = b2MulSV(fraction, solved.delta);
        at = b2OffsetPos(at, step);
        if (b2LengthSquared(step) < tolerance * tolerance) break;
    }

    // What the character touches where it ended: walls and ceilings.
    mover.count = 0;
    b2World_CollideMover(impl_->world, at, &capsule, filter, PlaneCallback, &mover);
    for (int i = 0; i < mover.count; ++i)
    {
        const b2Vec2 normal = mover.planes[i].plane.normal;
        if (normal.y >= minGround) continue;
        if (normal.y <= -minGround) move.hitCeiling = move.hitCeiling || displacement.y > 0.0f;
        else move.hitWall = true;
    }

    // Ground: what is just below the character. Rising, it is not on ground.
    if (displacement.y <= 1.0e-5f)
    {
        MoverContext below;
        below.oneWaySolid = !inside.inside;
        b2QueryFilter groundFilter = filter;
        if (below.oneWaySolid) groundFilter.maskBits |= kOneWayBit;
        b2World_CollideMover(impl_->world, b2OffsetPos(at, b2Vec2{0.0f, -kGroundProbe}), &capsule,
                             groundFilter, PlaneCallback, &below);
        float bestY = -2.0f;
        for (int i = 0; i < below.count; ++i)
        {
            const b2Vec2 normal = below.planes[i].plane.normal;
            if (normal.y < minGround || normal.y <= bestY) continue;
            bestY = normal.y;
            move.grounded = true;
            move.groundNormal = FromB2(normal);
            move.ground = static_cast<Body2DId>(below.owners[i]->id);
        }
    }

    move.position = FromPos(at);
    if (reenable)
    {
        b2Body_Enable(self->body);
        b2Body_SetTransform(self->body, at, b2Body_GetRotation(self->body));
    }
    return move;
}

} // namespace SagaEngine::Physics
