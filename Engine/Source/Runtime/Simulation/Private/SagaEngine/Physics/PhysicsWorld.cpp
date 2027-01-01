// SPDX-License-Identifier: MPL-2.0
/// @file PhysicsWorld.cpp
/// @brief Rigid body simulation: integration, broadphase, contacts with
///        friction and rotation, sleeping and queries.

#include "SagaEngine/Physics/PhysicsWorld.h"
#include "SagaEngine/Physics/PhysicsWorldDetail.h"

#include "PhysicsCollision.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <stdexcept>
namespace SagaEngine::Physics
{
using namespace PhysicsWorldDetail;

using Math::Vec3;

namespace
{

bool AllowsQuery(const RigidBody& b, const QueryFilter& filter) noexcept
{
    return b.active && b.id != filter.ignoreBody && (b.collisionLayer & filter.mask) != 0u &&
           (!b.isTrigger || filter.includeTriggers);
}

std::optional<std::uint32_t> CollectOverlaps(std::span<const RigidBody> bodies,
    const Detail::Aabb& bounds, std::vector<BodyId>& out, const QueryFilter& filter, const auto& test)
{
    const auto start = out.size();
    for (const auto& b : bodies)
    {
        if (!AllowsQuery(b, filter)) continue;
        const auto shape = ShapeOf(b);
        if (!bounds.Overlaps(Detail::ComputeAabb(shape))) continue;
        const std::optional<bool> hit = test(shape);
        if (!hit)
        {
            out.resize(start);
            return {};
        }
        if (*hit) out.push_back(b.id);
    }
    return static_cast<std::uint32_t>(out.size() - start);
}

} // namespace

PhysicsWorld::PhysicsWorld(const PhysicsWorldConfig& cfg)
    : m_config(cfg)
{
    m_bodies.reserve(256);
    m_contacts.reserve(256);
    m_pairs.reserve(256);
}

// ─── Body management ─────────────────────────────────────────────────

std::int64_t PhysicsWorld::SlotOf(BodyId id) const noexcept
{
    const auto it = m_slotOfId.find(id);
    return it == m_slotOfId.end() ? -1 : static_cast<std::int64_t>(it->second);
}

void PhysicsWorld::ComputeInertia(std::uint32_t slot) noexcept
{
    RigidBody& b = m_bodies[slot];
    if (b.type != BodyType::Dynamic || b.invMass <= 0.0f || b.fixedRotation)
    {
        b.invInertiaLocal = {0.0f, 0.0f, 0.0f};
        return;
    }
    const Vec3 unit = Detail::UnitInertia(b.shape);
    const float mass = 1.0f / b.invMass;
    auto inv = [mass](float i) { return i > 1.0e-9f ? 1.0f / (i * mass) : 0.0f; };
    b.invInertiaLocal = {inv(unit.x), inv(unit.y), inv(unit.z)};
}

BodyId PhysicsWorld::AddBody(const RigidBodyDesc& desc)
{
    if (!IsPrimitive(desc.shape.type)) return BodyId::kInvalid;
    if (m_nextId == 0)
        throw std::overflow_error("Physics body ID space exhausted");
    RigidBody body{};
    body.id             = static_cast<BodyId>(m_nextId++);
    body.type           = desc.type;
    body.shape          = desc.shape;
    body.position       = desc.position;
    body.rotation       = desc.rotation.Normalized();
    body.velocity       = desc.type == BodyType::Static ? Vec3{} : desc.velocity;
    body.angularVelocity = desc.type == BodyType::Static || desc.fixedRotation ? Vec3{} : desc.angularVelocity;
    body.restitution    = desc.restitution;
    body.friction       = desc.friction;
    body.linearDamping  = desc.linearDamping;
    body.angularDamping = desc.angularDamping;
    body.gravityScale   = desc.gravityScale;
    body.fixedRotation  = desc.fixedRotation;
    body.allowSleep     = desc.allowSleep;
    body.isTrigger      = desc.isTrigger;
    body.collisionLayer = desc.collisionLayer;
    body.collisionMask  = desc.collisionMask;
    body.userData       = desc.userData;
    body.continuous     = desc.continuous;
    body.active         = true;
    body.invMass = (desc.type == BodyType::Dynamic && desc.mass > 0.0f) ? 1.0f / desc.mass : 0.0f;

    std::uint32_t slot = 0;
    if (!m_freeSlots.empty())
    {
        // Lowest slot first, so contact order does not depend on removal order.
        const auto lowest = std::min_element(m_freeSlots.begin(), m_freeSlots.end());
        slot = *lowest;
        m_freeSlots.erase(lowest);
        m_bodies[slot] = body;
    }
    else
    {
        slot = static_cast<std::uint32_t>(m_bodies.size());
        m_bodies.push_back(body);
        m_invInertiaWorld.emplace_back();
        m_wakeTouching.push_back(0);
    }
    m_wakeTouching[slot] = 0;

    m_slotOfId[body.id] = slot;

    ComputeInertia(slot);
    ++m_activeCount;
    return body.id;
}

void PhysicsWorld::RemoveBody(BodyId id)
{
    const std::int64_t slot = SlotOf(id);
    if (slot < 0)
        return;
    const auto s = static_cast<std::uint32_t>(slot);
    WakeOverlapping(s);
    m_bodies[s].active = false;
    m_bodies[s].id = BodyId::kInvalid;
    m_slotOfId.erase(id);
    m_freeSlots.push_back(s);
    --m_activeCount;
}

RigidBody* PhysicsWorld::GetBody(BodyId id) noexcept
{
    const std::int64_t slot = SlotOf(id);
    return slot < 0 ? nullptr : &m_bodies[static_cast<std::size_t>(slot)];
}

const RigidBody* PhysicsWorld::GetBody(BodyId id) const noexcept
{
    const std::int64_t slot = SlotOf(id);
    return slot < 0 ? nullptr : &m_bodies[static_cast<std::size_t>(slot)];
}

void PhysicsWorld::WakeSlot(std::uint32_t slot) noexcept
{
    RigidBody& b = m_bodies[slot];
    b.asleep = false;
    b.sleepTimer = 0.0f;
}

void PhysicsWorld::WakeOverlapping(std::uint32_t slot)
{
    // Wake sleepers around a body that is about to move or vanish. Touching
    // pairs from the last step cover awake neighbours cheaply; a sleeping or
    // static body has no such pairs, so scan around it instead.
    const RigidBody& body = m_bodies[slot];
    m_wakeTouching[slot] = 1;
    if (IsLive(body))
    {
        for (const Contact& c : m_contacts)
        {
            if (c.bodyA != body.id && c.bodyB != body.id)
                continue;
            const std::int64_t other = SlotOf(c.bodyA == body.id ? c.bodyB : c.bodyA);
            if (other >= 0)
                WakeSlot(static_cast<std::uint32_t>(other));
        }
        return;
    }

    Detail::Aabb box = Detail::ComputeAabb(ShapeOf(body));
    const Vec3 margin{0.05f, 0.05f, 0.05f};
    box.min = box.min - margin;
    box.max = box.max + margin;
    for (std::uint32_t i = 0; i < m_bodies.size(); ++i)
    {
        RigidBody& other = m_bodies[i];
        if (i == slot || !other.active || !other.asleep)
            continue;
        if (box.Overlaps(Detail::ComputeAabb(ShapeOf(other))))
            WakeSlot(i);
    }
}

void PhysicsWorld::SetKinematicTarget(BodyId id, const Vec3& position)
{
    RigidBody* b = GetBody(id);
    if (!b || b->type != BodyType::Kinematic)
        return;
    b->position = position;
    m_wakeTouching[static_cast<std::size_t>(SlotOf(id))] = 1;
}

void PhysicsWorld::SetTransform(BodyId id, const Vec3& position, const Math::Quat& rotation)
{
    const std::int64_t slot = SlotOf(id);
    if (slot < 0)
        return;
    const auto s = static_cast<std::uint32_t>(slot);
    WakeOverlapping(s);
    m_bodies[s].position = position;
    m_bodies[s].rotation = rotation.Normalized();
    WakeSlot(s);
}

void PhysicsWorld::SetLinearVelocity(BodyId id, const Vec3& velocity)
{
    const std::int64_t slot = SlotOf(id);
    if (slot < 0 || m_bodies[static_cast<std::size_t>(slot)].type == BodyType::Static)
        return;
    m_bodies[static_cast<std::size_t>(slot)].velocity = velocity;
    WakeSlot(static_cast<std::uint32_t>(slot));
}

void PhysicsWorld::SetAngularVelocity(BodyId id, const Vec3& angularVelocity)
{
    const std::int64_t slot = SlotOf(id);
    if (slot < 0)
        return;
    RigidBody& b = m_bodies[static_cast<std::size_t>(slot)];
    if (b.type == BodyType::Static || b.fixedRotation)
        return;
    b.angularVelocity = angularVelocity;
    WakeSlot(static_cast<std::uint32_t>(slot));
}

void PhysicsWorld::ApplyForce(BodyId id, const Vec3& force)
{
    const std::int64_t slot = SlotOf(id);
    if (slot < 0 || m_bodies[static_cast<std::size_t>(slot)].type != BodyType::Dynamic)
        return;
    m_bodies[static_cast<std::size_t>(slot)].force += force;
    WakeSlot(static_cast<std::uint32_t>(slot));
}

void PhysicsWorld::ApplyForceAtPoint(BodyId id, const Vec3& force, const Vec3& point)
{
    const std::int64_t slot = SlotOf(id);
    if (slot < 0 || m_bodies[static_cast<std::size_t>(slot)].type != BodyType::Dynamic)
        return;
    RigidBody& b = m_bodies[static_cast<std::size_t>(slot)];
    b.force += force;
    b.torque += (point - b.position).Cross(force);
    WakeSlot(static_cast<std::uint32_t>(slot));
}

void PhysicsWorld::ApplyTorque(BodyId id, const Vec3& torque)
{
    const std::int64_t slot = SlotOf(id);
    if (slot < 0 || m_bodies[static_cast<std::size_t>(slot)].type != BodyType::Dynamic)
        return;
    m_bodies[static_cast<std::size_t>(slot)].torque += torque;
    WakeSlot(static_cast<std::uint32_t>(slot));
}

void PhysicsWorld::ApplyImpulse(BodyId id, const Vec3& impulse)
{
    const std::int64_t slot = SlotOf(id);
    if (slot < 0 || m_bodies[static_cast<std::size_t>(slot)].type != BodyType::Dynamic)
        return;
    RigidBody& b = m_bodies[static_cast<std::size_t>(slot)];
    b.velocity += impulse * b.invMass;
    WakeSlot(static_cast<std::uint32_t>(slot));
}

void PhysicsWorld::ApplyImpulseAtPoint(BodyId id, const Vec3& impulse, const Vec3& point)
{
    const std::int64_t slot = SlotOf(id);
    if (slot < 0 || m_bodies[static_cast<std::size_t>(slot)].type != BodyType::Dynamic)
        return;
    const auto s = static_cast<std::uint32_t>(slot);
    RigidBody& b = m_bodies[s];
    b.velocity += impulse * b.invMass;
    if (!b.fixedRotation)
    {
        // World inverse inertia may be stale between steps; rebuild it here.
        const Vec3 axes[3] = {b.rotation.Rotate({1, 0, 0}), b.rotation.Rotate({0, 1, 0}),
                              b.rotation.Rotate({0, 0, 1})};
        const Vec3 local{axes[0].Dot((point - b.position).Cross(impulse)),
                         axes[1].Dot((point - b.position).Cross(impulse)),
                         axes[2].Dot((point - b.position).Cross(impulse))};
        b.angularVelocity += axes[0] * (local.x * b.invInertiaLocal.x) +
                             axes[1] * (local.y * b.invInertiaLocal.y) +
                             axes[2] * (local.z * b.invInertiaLocal.z);
    }
    WakeSlot(s);
}

void PhysicsWorld::WakeBody(BodyId id)
{
    const std::int64_t slot = SlotOf(id);
    if (slot >= 0)
        WakeSlot(static_cast<std::uint32_t>(slot));
}

std::uint32_t PhysicsWorld::SleepingBodyCount() const noexcept
{
    std::uint32_t count = 0;
    for (const RigidBody& b : m_bodies)
        count += (b.active && b.asleep) ? 1u : 0u;
    return count;
}

// ─── Simulation step ─────────────────────────────────────────────────

void PhysicsWorld::Step(float dt)
{
    const auto t0 = std::chrono::high_resolution_clock::now();
    if (dt <= 0.0f)
        return;
    ++m_stepIndex;
    m_continuousLimited = false;

    IntegrateVelocities(dt);
    Broadphase();
    Narrowphase();
    SolveContacts(dt);
    // Contacts may push along Z or tilt a body; a 2D world takes that back
    // before anything moves.
    if (m_config.planar) KeepOnPlane();
    IntegratePositions(dt);
    if (m_config.planar) KeepOnPlane();
    UpdateSleep(dt);

    for (std::uint32_t i = 0; i < m_bodies.size(); ++i)
    {
        m_bodies[i].force = {0.0f, 0.0f, 0.0f};
        m_bodies[i].torque = {0.0f, 0.0f, 0.0f};
        m_wakeTouching[i] = 0;
    }

    const auto t1 = std::chrono::high_resolution_clock::now();
    m_lastStepMs = std::chrono::duration<float, std::milli>(t1 - t0).count();
}

// ─── Queries ─────────────────────────────────────────────────────────

RaycastHit PhysicsWorld::Raycast(const Vec3& origin, const Vec3& direction, float maxDistance) const
{
    return Raycast(origin, direction, maxDistance, QueryFilter{});
}

RaycastHit PhysicsWorld::Raycast(const Vec3& origin,
                                 const Vec3& direction,
                                 float maxDistance,
                                 const QueryFilter& filter) const
{
    RaycastHit closest{};
    closest.distance = maxDistance;
    const auto unit = direction.TryNormalize(1e-8f);
    if (!unit || !origin.IsFinite() || !(maxDistance > 0.0f))
        return closest;
    const Vec3 dir = *unit;

    for (const RigidBody& b : m_bodies)
    {
        if (!AllowsQuery(b, filter))
            continue;
        float distance = 0.0f;
        Vec3 normal{};
        if (!Detail::RayCast(ShapeOf(b), origin, dir, closest.distance, distance, normal))
            continue;
        if (!(distance >= 0.0f && distance < closest.distance))
            continue;
        closest.body = b.id;
        closest.distance = distance;
        closest.point = origin + dir * distance;
        closest.normal = normal;
    }
    return closest;
}

std::uint32_t PhysicsWorld::OverlapSphere(const Vec3& centre,
                                          float radius,
                                          std::vector<BodyId>& out,
                                          const QueryFilter& filter) const
{
    const Detail::WorldShape probe =
        Detail::MakeWorldShape(CollisionShape::Sphere(radius), centre, Math::Quat::Identity());
    return CollectOverlaps(m_bodies, Detail::ComputeAabb(probe), out, filter,
        [&](const Detail::WorldShape& shape) {
            Detail::ContactResult result;
            return Detail::Collide(probe, shape, result);
        }).value();
}

namespace
{
ShapeCastHit CastBodies(std::span<const RigidBody> bodies, const CollisionShape& shape,
    const Vec3& position, const Math::Quat& rotation, const Vec3& displacement,
    const QueryFilter& filter, bool motion, BodyId support)
{
    ShapeCastHit closest{};
    if (!position.IsFinite() || !displacement.IsFinite()) return closest;
    const auto probe = Detail::MakeWorldShape(shape, position, rotation);
    auto bounds = Detail::ComputeAabb(probe);
    const auto moved = Detail::ComputeAabb(Detail::MakeWorldShape(shape, position + displacement, rotation));
    bounds.min = Math::Min(bounds.min, moved.min);
    bounds.max = Math::Max(bounds.max, moved.max);
    for (const RigidBody& b : bodies)
    {
        if (b.id == support || !AllowsQuery(b, filter)) continue;
        const auto other = ShapeOf(b);
        if (!bounds.Overlaps(Detail::ComputeAabb(other))) continue;
        const auto sweep = Detail::Sweep(probe, displacement, other, Vec3{});
        if (!sweep.Hit()) continue;
        // Sweep normals point from the probe towards the obstacle.
        if (motion && sweep.status == Math::SweepStatus::InitialOverlap &&
            displacement.Dot(sweep.normal) <= 0.0F) continue;
        const auto fraction = static_cast<float>(sweep.fraction);
        if (closest.Hit() && !(fraction < closest.fraction)) continue;
        closest.body = b.id;
        closest.fraction = fraction;
        closest.startsInside = sweep.status == Math::SweepStatus::InitialOverlap;
        closest.normal = -sweep.normal;
        closest.point = sweep.pointB;
    }
    return closest;
}

} // namespace

ShapeCastHit PhysicsWorld::ShapeCast(const CollisionShape& shape, const Vec3& position,
                                     const Math::Quat& rotation, const Vec3& displacement,
                                     const QueryFilter& filter) const
{
    return CastBodies(m_bodies, shape, position, rotation, displacement, filter, false, BodyId::kInvalid);
}

ShapeCastHit PhysicsWorld::CastMotion(const CollisionShape& shape, const Vec3& position,
    const Math::Quat& rotation, const Vec3& displacement, const QueryFilter& filter, BodyId support) const
{
    return CastBodies(m_bodies, shape, position, rotation, displacement, filter, true, support);
}

std::uint32_t PhysicsWorld::Penetrations(const CollisionShape& shape, const Vec3& position,
                                         const Math::Quat& rotation, std::vector<Penetration>& out,
                                         const QueryFilter& filter) const
{
    const auto start = out.size();
    if (!position.IsFinite()) return 0;
    const auto probe = Detail::MakeWorldShape(shape, position, rotation);
    const auto bounds = Detail::ComputeAabb(probe);
    for (const RigidBody& b : m_bodies)
    {
        if (!AllowsQuery(b, filter)) continue;
        const auto other = ShapeOf(b);
        if (!bounds.Overlaps(Detail::ComputeAabb(other))) continue;
        Detail::ContactResult result;
        if (!Detail::Collide(probe, other, result) || result.count == 0) continue;
        float depth = 0.0f;
        for (std::uint32_t i = 0; i < result.count; ++i) depth = std::max(depth, result.points[i].depth);
        if (!(depth > 0.0f)) continue;
        // The contact normal points from the probe to the body.
        out.push_back({b.id, -result.normal, depth});
    }
    return static_cast<std::uint32_t>(out.size() - start);
}

std::optional<std::uint32_t> PhysicsWorld::OverlapConvex(
    std::span<const Vec3> vertices, std::vector<BodyId>& out, const QueryFilter& filter) const
{
    const Math::ConvexHull3 hull{vertices};
    const auto bounds = hull.Bounds();
    if (!bounds) return {};
    return CollectOverlaps(m_bodies, *bounds, out, filter,
        [&](const Detail::WorldShape& shape) { return Detail::OverlapsHull(hull, shape); });
}

} // namespace SagaEngine::Physics
