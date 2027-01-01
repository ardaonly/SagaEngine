// SPDX-License-Identifier: MPL-2.0
/// @file Physics2DWorldQueries.cpp
/// @brief Asking the 2D physics world: rays, overlaps, what touches a body, and
///        moving a character.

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
constexpr std::uint64_t kLayerBits = 0xFFFFFFFFull;

constexpr int kMoverIterations = 5;
constexpr int kMoverPlaneCapacity = 16;
constexpr float kGroundProbe = 0.04f;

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
