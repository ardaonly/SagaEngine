// SPDX-License-Identifier: MPL-2.0
/// @file PhysicsWorld.cpp
/// @brief Rigid body simulation: integration, broadphase, contacts with
///        friction and rotation, sleeping and queries.

#include "SagaEngine/Physics/PhysicsWorld.h"

#include "PhysicsCollision.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>

namespace SagaEngine::Physics
{

using Math::Vec3;

namespace
{

<<<<<<< ours
Math::Sphere3 AsSphere(const RigidBody& body) noexcept
{
    return {body.position + body.shape.offset, body.shape.params.x};
}

Math::Capsule3 AsCapsule(const RigidBody& body) noexcept
{
    const auto centre = body.position + body.shape.offset;
    const Math::Vec3 halfAxis{0, body.shape.params.y, 0};
    return {{centre - halfAxis, centre + halfAxis}, body.shape.params.x};
}

Math::Aabb3 ComputeAABB(const RigidBody& body) noexcept
{
    if (body.shape.type == ShapeType::Sphere) return AsSphere(body).Bounds();
    if (body.shape.type == ShapeType::Capsule) return AsCapsule(body).Bounds();
    const auto centre = body.position + body.shape.offset;
    return {centre - body.shape.params, centre + body.shape.params};
=======
using Mat3 = std::array<float, 9>;

[[nodiscard]] Vec3 Mul(const Mat3& m, const Vec3& v) noexcept
{
    return {m[0] * v.x + m[1] * v.y + m[2] * v.z,
            m[3] * v.x + m[4] * v.y + m[5] * v.z,
            m[6] * v.x + m[7] * v.y + m[8] * v.z};
>>>>>>> theirs
}

[[nodiscard]] Detail::WorldShape ShapeOf(const RigidBody& body) noexcept
{
<<<<<<< ours
    Math::Vec3 posA = a.position + a.shape.offset;
    Math::Vec3 posB = b.position + b.shape.offset;
    float rA = a.shape.params.x;
    float rB = b.shape.params.x;

    Math::Vec3 diff = posB - posA;
    float distSq = diff.LengthSq();
    float sumR = rA + rB;

    if (distSq >= sumR * sumR) return false;

    float dist = std::sqrt(distSq);
    out.normal = (dist > 1e-8f) ? diff / dist : Math::Vec3::Up();
    out.depth  = sumR - dist;
    out.point  = posA + out.normal * (rA - out.depth * 0.5f);
    return true;
=======
    return Detail::MakeWorldShape(body.shape, body.position, body.rotation);
>>>>>>> theirs
}

/// A stable pair of tangents for a contact normal, so warm-started
/// friction impulses stay meaningful from one step to the next.
void TangentBasis(const Vec3& n, Vec3& t1, Vec3& t2) noexcept
{
    if (std::fabs(n.x) >= 0.57735f)
        t1 = Vec3{n.y, -n.x, 0.0f}.Normalized();
    else
<<<<<<< ours
    {
        out.normal = diff / dist;
        out.depth  = radius - dist;
    }
=======
        t1 = Vec3{0.0f, n.z, -n.y}.Normalized();
    t2 = n.Cross(t1);
}
>>>>>>> theirs

[[nodiscard]] bool IsLive(const RigidBody& b) noexcept
{
    return b.type == BodyType::Kinematic || (b.type == BodyType::Dynamic && !b.asleep);
}

[[nodiscard]] bool LayersMatch(const RigidBody& a, const RigidBody& b) noexcept
{
    return (a.collisionLayer & b.collisionMask) != 0u && (b.collisionLayer & a.collisionMask) != 0u;
}

[[nodiscard]] std::uint64_t PairKey(BodyId a, BodyId b) noexcept
{
    return (static_cast<std::uint64_t>(a) << 32) | static_cast<std::uint64_t>(b);
}

constexpr float kWarmStartMatchSq = 0.1f * 0.1f;
constexpr float kRestitutionThreshold = 1.0f;  // m/s of approach before bouncing.
constexpr float kMaxRotationPerStep = 0.5f * 3.14159265f;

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
<<<<<<< ours
    const auto ball = AsSphere(sphere);
    const auto section = AsCapsule(capsule).SectionNearest(ball.centre);
    const auto diff = section.centre - ball.centre;
    float distSq = diff.LengthSq();
    const float sumR = ball.radius + section.radius;

    if (distSq >= sumR * sumR) return false;

    float dist = std::sqrt(distSq);
    out.normal = (dist > 1e-8f) ? diff / dist : Math::Vec3::Right();
    out.depth  = sumR - dist;
    out.point  = section.centre - out.normal * section.radius;
    return true;
=======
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
>>>>>>> theirs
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
        if (Detail::Overlaps(box, Detail::ComputeAabb(ShapeOf(other))))
            WakeSlot(i);
    }
}

<<<<<<< ours
// ─── Ray intersection helpers ────────────────────────────────────────────────

std::optional<Math::RaySurfaceHit> RaycastBody(Math::Ray3 ray, const RigidBody& body,
                                               float limit) noexcept
{
    switch (body.shape.type)
    {
    case ShapeType::Sphere:
        return Math::IntersectSphere(ray, AsSphere(body), limit);
    case ShapeType::Capsule:
        if (body.shape.params.y < 0) return {};
        return Math::IntersectCapsule(ray, AsCapsule(body), limit);
    case ShapeType::Box:
    {
        // Retain the box convention of t = 0 for an inside origin.
        const auto interval = Math::IntersectRay(ray, ComputeAABB(body), limit, 1e-8f);
        if (!interval) return {};
        const auto point = ray.origin + ray.direction * interval->enter;
        const auto local = point - (body.position + body.shape.offset);
        const auto half = body.shape.params;
        const auto relative = [](float coordinate, float extent) {
            return extent == 0 ? 1.f : std::abs(coordinate / extent);
        };
        const float x = relative(local.x, half.x);
        const float y = relative(local.y, half.y);
        const float z = relative(local.z, half.z);
        Math::Vec3 normal;
        if (x >= y && x >= z)
            normal = local.x >= 0 ? Math::Vec3::Right() : Math::Vec3::Left();
        else if (y >= z)
            normal = local.y >= 0 ? Math::Vec3::Up() : Math::Vec3::Down();
        else
            normal = local.z >= 0 ? Math::Vec3::Back() : Math::Vec3::Forward();
        return Math::RaySurfaceHit{interval->enter, point, normal};
    }
    }
    return {};
}

} // anonymous namespace
=======
void PhysicsWorld::SetKinematicTarget(BodyId id, const Vec3& position)
{
    RigidBody* b = GetBody(id);
    if (!b || b->type != BodyType::Kinematic)
        return;
    b->position = position;
    m_wakeTouching[static_cast<std::size_t>(SlotOf(id))] = 1;
}
>>>>>>> theirs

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

    IntegrateVelocities(dt);
    Broadphase();
    Narrowphase();
    SolveContacts(dt);
    IntegratePositions(dt);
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

void PhysicsWorld::IntegrateVelocities(float dt)
{
    const Vec3 gravity{0.0f, m_config.gravity, 0.0f};
    for (std::uint32_t i = 0; i < m_bodies.size(); ++i)
    {
        RigidBody& b = m_bodies[i];
        Mat3& inertia = m_invInertiaWorld[i];
        inertia.fill(0.0f);
        if (!b.active || b.type != BodyType::Dynamic || b.asleep)
            continue;

        // World inverse inertia: R · diag(invI) · Rᵀ.
        const Vec3 axes[3] = {b.rotation.Rotate({1, 0, 0}), b.rotation.Rotate({0, 1, 0}),
                              b.rotation.Rotate({0, 0, 1})};
        const float d[3] = {b.invInertiaLocal.x, b.invInertiaLocal.y, b.invInertiaLocal.z};
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c)
                inertia[static_cast<std::size_t>(r * 3 + c)] =
                    axes[0][static_cast<std::size_t>(r)] * d[0] * axes[0][static_cast<std::size_t>(c)] +
                    axes[1][static_cast<std::size_t>(r)] * d[1] * axes[1][static_cast<std::size_t>(c)] +
                    axes[2][static_cast<std::size_t>(r)] * d[2] * axes[2][static_cast<std::size_t>(c)];

        b.velocity += (gravity * b.gravityScale + b.force * b.invMass) * dt;
        b.velocity *= std::max(0.0f, 1.0f - b.linearDamping * dt);
        if (b.fixedRotation)
        {
            b.angularVelocity = {0.0f, 0.0f, 0.0f};
            continue;
        }
        b.angularVelocity += Mul(inertia, b.torque) * dt;
        b.angularVelocity *= std::max(0.0f, 1.0f - b.angularDamping * dt);
    }
}

void PhysicsWorld::Broadphase()
{
    m_pairs.clear();
    const auto n = static_cast<std::uint32_t>(m_bodies.size());
    m_aabbMin.resize(n);
    m_aabbMax.resize(n);
    m_sweep.clear();

    for (std::uint32_t i = 0; i < n; ++i)
    {
        if (!m_bodies[i].active)
            continue;
        const Detail::Aabb box = Detail::ComputeAabb(ShapeOf(m_bodies[i]));
        m_aabbMin[i] = box.min;
        m_aabbMax[i] = box.max;
        m_sweep.push_back(i);
    }

    // Sort and sweep on X: each body is only tested against the bodies whose
    // X range starts inside its own.
    std::sort(m_sweep.begin(), m_sweep.end(), [this](std::uint32_t a, std::uint32_t b)
    {
        return m_aabbMin[a].x < m_aabbMin[b].x || (m_aabbMin[a].x == m_aabbMin[b].x && a < b);
    });

    for (std::size_t k = 0; k < m_sweep.size(); ++k)
    {
        const std::uint32_t i = m_sweep[k];
        const RigidBody& a = m_bodies[i];
        const float maxX = m_aabbMax[i].x;
        for (std::size_t m = k + 1; m < m_sweep.size(); ++m)
        {
            const std::uint32_t j = m_sweep[m];
            if (m_aabbMin[j].x > maxX)
                break;
            const RigidBody& b = m_bodies[j];
            if (a.type == BodyType::Static && b.type == BodyType::Static)
                continue;
            // Two resting bodies (or a resting body on the ground) cost nothing,
            // unless a trigger needs to keep reporting the overlap.
            if (!IsLive(a) && !IsLive(b) && !a.isTrigger && !b.isTrigger)
                continue;
            if (!LayersMatch(a, b))
                continue;
            if (m_aabbMin[i].y > m_aabbMax[j].y || m_aabbMin[j].y > m_aabbMax[i].y ||
                m_aabbMin[i].z > m_aabbMax[j].z || m_aabbMin[j].z > m_aabbMax[i].z)
                continue;
            m_pairs.emplace_back(std::min(i, j), std::max(i, j));
        }
    }

    // Same order as slot order, so results do not depend on sort ties.
    std::sort(m_pairs.begin(), m_pairs.end());
}

void PhysicsWorld::Narrowphase()
{
    // Bodies moved by hand wake the sleepers they touched last step.
    for (const Contact& c : m_contacts)
    {
        const std::int64_t sa = SlotOf(c.bodyA);
        const std::int64_t sb = SlotOf(c.bodyB);
        if (sa < 0 || sb < 0)
            continue;
        if (m_wakeTouching[static_cast<std::size_t>(sa)])
            WakeSlot(static_cast<std::uint32_t>(sb));
        if (m_wakeTouching[static_cast<std::size_t>(sb)])
            WakeSlot(static_cast<std::uint32_t>(sa));
    }

    m_contacts.clear();
    m_manifolds.clear();

    const float wakeLinearSq = 4.0f * m_config.sleepLinearSpeed * m_config.sleepLinearSpeed;
    const float wakeAngularSq = 4.0f * m_config.sleepAngularSpeed * m_config.sleepAngularSpeed;
    auto disturbs = [&](std::uint32_t slot)
    {
        const RigidBody& b = m_bodies[slot];
        if (m_wakeTouching[slot])
            return true;
        if (b.type == BodyType::Static || b.asleep)
            return false;
        return b.velocity.LengthSq() > wakeLinearSq || b.angularVelocity.LengthSq() > wakeAngularSq;
    };

    for (const auto& [i, j] : m_pairs)
    {
        RigidBody& a = m_bodies[i];
        RigidBody& b = m_bodies[j];
        Detail::ContactResult result;
        if (!Detail::Collide(ShapeOf(a), ShapeOf(b), result) || result.count == 0)
            continue;

        std::uint32_t deepest = 0;
        for (std::uint32_t p = 1; p < result.count; ++p)
            if (result.points[p].depth > result.points[deepest].depth)
                deepest = p;

        Contact contact{};
        contact.bodyA = a.id;
        contact.bodyB = b.id;
        contact.point = result.points[deepest].position;
        contact.normal = result.normal;
        contact.depth = result.points[deepest].depth;
        const auto contactIndex = static_cast<std::uint32_t>(m_contacts.size());
        m_contacts.push_back(contact);

        if (a.isTrigger || b.isTrigger)
            continue;

        if (a.type == BodyType::Dynamic && a.asleep && disturbs(j))
            WakeSlot(i);
        if (b.type == BodyType::Dynamic && b.asleep && disturbs(i))
            WakeSlot(j);

        const bool aMoves = a.type == BodyType::Dynamic && !a.asleep;
        const bool bMoves = b.type == BodyType::Dynamic && !b.asleep;
        if (!aMoves && !bMoves)
            continue;

        Manifold m{};
        m.slotA = i;
        m.slotB = j;
        m.contactIndex = contactIndex;
        m.normal = result.normal;
        TangentBasis(m.normal, m.tangents[0], m.tangents[1]);
        m.friction = (a.friction + b.friction) * 0.5f;
        m.restitution = std::min(a.restitution, b.restitution);
        m.pointCount = result.count;
        for (std::uint32_t p = 0; p < result.count; ++p)
        {
            m.points[p] = result.points[p].position;
            m.depths[p] = result.points[p].depth;
        }
        m_manifolds.push_back(m);
    }
}

void PhysicsWorld::SolveContacts(float dt)
{
    const float invDt = 1.0f / dt;
    const Mat3 zero{};

    auto invMassOf = [this](std::uint32_t s)
    {
        const RigidBody& b = m_bodies[s];
        return (b.type == BodyType::Dynamic && !b.asleep) ? b.invMass : 0.0f;
    };
    auto inertiaOf = [this, &zero](std::uint32_t s) -> const Mat3&
    {
        const RigidBody& b = m_bodies[s];
        return (b.type == BodyType::Dynamic && !b.asleep) ? m_invInertiaWorld[s] : zero;
    };
    auto relativeVelocity = [this](const Manifold& m, std::uint32_t p)
    {
        const RigidBody& a = m_bodies[m.slotA];
        const RigidBody& b = m_bodies[m.slotB];
        return (b.velocity + b.angularVelocity.Cross(m.rB[p])) -
               (a.velocity + a.angularVelocity.Cross(m.rA[p]));
    };
    auto applyImpulse = [&](const Manifold& m, std::uint32_t p, const Vec3& impulse)
    {
        RigidBody& a = m_bodies[m.slotA];
        RigidBody& b = m_bodies[m.slotB];
        const float ma = invMassOf(m.slotA);
        const float mb = invMassOf(m.slotB);
        if (ma > 0.0f)
        {
            a.velocity -= impulse * ma;
            a.angularVelocity -= Mul(inertiaOf(m.slotA), m.rA[p].Cross(impulse));
        }
        if (mb > 0.0f)
        {
            b.velocity += impulse * mb;
            b.angularVelocity += Mul(inertiaOf(m.slotB), m.rB[p].Cross(impulse));
        }
    };
    auto effectiveMass = [&](const Manifold& m, std::uint32_t p, const Vec3& axis)
    {
        const Vec3 ra = m.rA[p].Cross(axis);
        const Vec3 rb = m.rB[p].Cross(axis);
        const float k = invMassOf(m.slotA) + invMassOf(m.slotB) +
                        ra.Dot(Mul(inertiaOf(m.slotA), ra)) +
                        rb.Dot(Mul(inertiaOf(m.slotB), rb));
        return k > 1.0e-9f ? 1.0f / k : 0.0f;
    };

    // Prepare points and warm start from last step's impulses.
    for (Manifold& m : m_manifolds)
    {
        const RigidBody& a = m_bodies[m.slotA];
        const RigidBody& b = m_bodies[m.slotB];
        const auto cached = m_contactCache.find(PairKey(a.id, b.id));
        for (std::uint32_t p = 0; p < m.pointCount; ++p)
        {
            m.rA[p] = m.points[p] - a.position;
            m.rB[p] = m.points[p] - b.position;
            m.normalMass[p] = effectiveMass(m, p, m.normal);
            m.tangentMass[p][0] = effectiveMass(m, p, m.tangents[0]);
            m.tangentMass[p][1] = effectiveMass(m, p, m.tangents[1]);

            const float approach = relativeVelocity(m, p).Dot(m.normal);
            m.velocityBias[p] = std::min(m_config.maxCorrectionSpeed,
                                         m_config.baumgarte * invDt *
                                             std::max(0.0f, m.depths[p] - m_config.maxPenetration));
            if (approach < -kRestitutionThreshold)
                m.velocityBias[p] = std::max(m.velocityBias[p], -m.restitution * approach);

            m.normalImpulse[p] = 0.0f;
            m.tangentImpulse[p][0] = 0.0f;
            m.tangentImpulse[p][1] = 0.0f;
            if (cached != m_contactCache.end())
            {
                const CachedManifold& old = cached->second;
                for (std::uint32_t c = 0; c < old.count; ++c)
                {
                    if ((old.points[c].point - m.points[p]).LengthSq() < kWarmStartMatchSq)
                    {
                        m.normalImpulse[p] = old.points[c].normalImpulse;
                        m.tangentImpulse[p][0] = old.points[c].tangentImpulse[0];
                        m.tangentImpulse[p][1] = old.points[c].tangentImpulse[1];
                        break;
                    }
                }
            }
            applyImpulse(m, p, m.normal * m.normalImpulse[p] +
                                   m.tangents[0] * m.tangentImpulse[p][0] +
                                   m.tangents[1] * m.tangentImpulse[p][1]);
        }
    }

<<<<<<< ours
            // ── Velocity impulse ─────────────────────────────────────────────
            Math::Vec3 relVel = b->velocity - a->velocity;
            float velAlongNormal = relVel.Dot(c.normal);

            // Separating — don't resolve.
            if (velAlongNormal > 0.0f) continue;

            // Restitution: use the minimum of both bodies.
            float e = std::min(a->restitution, b->restitution);

            float j = -(1.0f + e) * velAlongNormal / invMassSum;

            Math::Vec3 impulse = c.normal * j;

            if (a->type == BodyType::Dynamic)
                a->velocity = a->velocity - impulse * a->invMass;
            if (b->type == BodyType::Dynamic)
                b->velocity = b->velocity + impulse * b->invMass;

            // ── Friction impulse (tangential) ────────────────────────────────
            relVel = b->velocity - a->velocity;
            Math::Vec3 tangent = relVel.Slide(c.normal);
            float tangentLen = tangent.Length();
            if (tangentLen > 1e-6f)
=======
    for (int iteration = 0; iteration < m_config.solverIterations; ++iteration)
    {
        for (Manifold& m : m_manifolds)
        {
            for (std::uint32_t p = 0; p < m.pointCount; ++p)
>>>>>>> theirs
            {
                // Friction first, limited by the current normal impulse.
                const float limit = m.friction * m.normalImpulse[p];
                for (int t = 0; t < 2; ++t)
                {
                    const float vt = relativeVelocity(m, p).Dot(m.tangents[t]);
                    const float old = m.tangentImpulse[p][t];
                    m.tangentImpulse[p][t] = std::clamp(old - vt * m.tangentMass[p][t], -limit, limit);
                    applyImpulse(m, p, m.tangents[t] * (m.tangentImpulse[p][t] - old));
                }

                const float vn = relativeVelocity(m, p).Dot(m.normal);
                const float old = m.normalImpulse[p];
                m.normalImpulse[p] = std::max(0.0f, old - (vn - m.velocityBias[p]) * m.normalMass[p]);
                applyImpulse(m, p, m.normal * (m.normalImpulse[p] - old));
            }
        }
    }

    // Report impulses and keep them for the next step.
    for (const Manifold& m : m_manifolds)
    {
        float total = 0.0f;
        CachedManifold& cache = m_contactCache[PairKey(m_bodies[m.slotA].id, m_bodies[m.slotB].id)];
        cache.count = m.pointCount;
        cache.stepIndex = m_stepIndex;
        for (std::uint32_t p = 0; p < m.pointCount; ++p)
        {
            total += m.normalImpulse[p];
            cache.points[p].point = m.points[p];
            cache.points[p].normalImpulse = m.normalImpulse[p];
            cache.points[p].tangentImpulse[0] = m.tangentImpulse[p][0];
            cache.points[p].tangentImpulse[1] = m.tangentImpulse[p][1];
        }
        m_contacts[m.contactIndex].impulse = total;
    }
    for (auto it = m_contactCache.begin(); it != m_contactCache.end();)
    {
        if (it->second.stepIndex != m_stepIndex)
            it = m_contactCache.erase(it);
        else
            ++it;
    }
}

void PhysicsWorld::IntegratePositions(float dt)
{
    for (RigidBody& b : m_bodies)
    {
        if (!b.active || b.type == BodyType::Static || b.asleep)
            continue;
        b.position += b.velocity * dt;

        if (b.fixedRotation)
            continue;
        Vec3 w = b.angularVelocity;
        const float angle = w.Length() * dt;
        if (angle < 1.0e-9f)
            continue;
        if (angle > kMaxRotationPerStep)
        {
            w *= kMaxRotationPerStep / angle;
            b.angularVelocity = w;
        }
        // q' = q + ½·(w, 0)·q·dt
        const Math::Quat spin{w.x, w.y, w.z, 0.0f};
        const Math::Quat dq = spin * b.rotation;
        const float h = 0.5f * dt;
        b.rotation = Math::Quat{b.rotation.x + dq.x * h, b.rotation.y + dq.y * h,
                                b.rotation.z + dq.z * h, b.rotation.w + dq.w * h}.Normalized();
    }
}

void PhysicsWorld::UpdateSleep(float dt)
{
<<<<<<< ours
    RaycastHit closest{};
    closest.distance = maxDistance;
    const auto unit = direction.TryNormalize(1e-8f);
    if (!unit || !origin.IsFinite()) return closest;
    const Math::Ray3 ray{origin, *unit};

    for (const auto& body : m_bodies)
    {
        if (!body.active) continue;
        const auto hit = RaycastBody(ray, body, closest.distance);
        if (hit && hit->t < closest.distance)
            closest = {body.id, hit->point, hit->normal, hit->t};
=======
    if (!m_config.enableSleeping)
        return;
    const float linearSq = m_config.sleepLinearSpeed * m_config.sleepLinearSpeed;
    const float angularSq = m_config.sleepAngularSpeed * m_config.sleepAngularSpeed;
    for (RigidBody& b : m_bodies)
    {
        if (!b.active || b.type != BodyType::Dynamic || b.asleep)
            continue;
        if (!b.allowSleep || b.velocity.LengthSq() > linearSq || b.angularVelocity.LengthSq() > angularSq)
        {
            b.sleepTimer = 0.0f;
            continue;
        }
        b.sleepTimer += dt;
        if (b.sleepTimer >= m_config.timeToSleep)
        {
            b.asleep = true;
            b.velocity = {0.0f, 0.0f, 0.0f};
            b.angularVelocity = {0.0f, 0.0f, 0.0f};
        }
    }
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
    const float lenSq = direction.LengthSq();
    if (lenSq < 1.0e-12f || maxDistance <= 0.0f)
        return closest;
    const Vec3 dir = direction * (1.0f / std::sqrt(lenSq));

    for (const RigidBody& b : m_bodies)
    {
        if (!b.active || b.id == filter.ignoreBody || (b.collisionLayer & filter.mask) == 0u)
            continue;
        if (b.isTrigger && !filter.includeTriggers)
            continue;
        float distance = 0.0f;
        Vec3 normal{};
        if (!Detail::RayCast(ShapeOf(b), origin, dir, closest.distance, distance, normal))
            continue;
        if (distance < 0.0f || distance > closest.distance || (closest.Hit() && distance == closest.distance))
            continue;
        closest.body = b.id;
        closest.distance = distance;
        closest.point = origin + dir * distance;
        closest.normal = normal;
>>>>>>> theirs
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
    const Detail::Aabb probeBox = Detail::ComputeAabb(probe);
    std::uint32_t added = 0;
    for (const RigidBody& b : m_bodies)
    {
        if (!b.active || b.id == filter.ignoreBody || (b.collisionLayer & filter.mask) == 0u)
            continue;
        if (b.isTrigger && !filter.includeTriggers)
            continue;
        const Detail::WorldShape shape = ShapeOf(b);
        if (!Detail::Overlaps(probeBox, Detail::ComputeAabb(shape)))
            continue;
        Detail::ContactResult result;
        if (!Detail::Collide(probe, shape, result))
            continue;
        out.push_back(b.id);
        ++added;
    }
    return added;
}

} // namespace SagaEngine::Physics
