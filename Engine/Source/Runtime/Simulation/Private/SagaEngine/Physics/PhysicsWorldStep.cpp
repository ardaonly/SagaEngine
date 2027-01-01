// SPDX-License-Identifier: MPL-2.0
/// @file PhysicsWorldStep.cpp
/// @brief The stages of a 3D physics step: velocities, broad and narrow phase,
///        the contact solver, continuous motion, positions and sleep.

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

using Mat3 = std::array<float, 9>;

[[nodiscard]] Vec3 Mul(const Mat3& m, const Vec3& v) noexcept
{
    return {m[0] * v.x + m[1] * v.y + m[2] * v.z,
            m[3] * v.x + m[4] * v.y + m[5] * v.z,
            m[6] * v.x + m[7] * v.y + m[8] * v.z};
}

/// A stable pair of tangents for a contact normal, so warm-started
/// friction impulses stay meaningful from one step to the next.
void TangentBasis(const Vec3& n, Vec3& t1, Vec3& t2) noexcept
{
    if (std::fabs(n.x) >= 0.57735f)
        t1 = Vec3{n.y, -n.x, 0.0f}.Normalized();
    else
        t1 = Vec3{0.0f, n.z, -n.y}.Normalized();
    t2 = n.Cross(t1);
}

bool Continuous(const RigidBody& b) noexcept
{
    return b.active && b.type == BodyType::Dynamic && b.continuous;
}

Vec3 Displacement(const RigidBody& b, float dt) noexcept
{
    return IsLive(b) ? b.velocity * dt : Vec3{};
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

        if (m_config.planar)
        {
            // Turning only around Z: the solver sees just that part of
            // the inertia, so contacts cannot tilt the body out of the plane.
            const float zz = inertia[8];
            inertia.fill(0.0f);
            inertia[8] = zz;
        }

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

void PhysicsWorld::Broadphase(float sweepTime)
{
    auto& pairs = sweepTime > 0 ? m_continuousPairs : m_pairs;
    pairs.clear();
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
        if (sweepTime > 0)
        {
            // Targets move too, including unflagged bodies and kinematic platforms.
            const auto travel = Displacement(m_bodies[i], sweepTime);
            m_aabbMin[i] += Math::Min(travel, Vec3{});
            m_aabbMax[i] += Math::Max(travel, Vec3{});
        }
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
            if (sweepTime > 0 && !Continuous(a) && !Continuous(b))
                continue;
            if (!LayersMatch(a, b))
                continue;
            if (m_aabbMin[i].y > m_aabbMax[j].y || m_aabbMin[j].y > m_aabbMax[i].y ||
                m_aabbMin[i].z > m_aabbMax[j].z || m_aabbMin[j].z > m_aabbMax[i].z)
                continue;
            pairs.emplace_back(std::min(i, j), std::max(i, j));
        }
    }

    // Same order as slot order, so results do not depend on sort ties.
    std::sort(pairs.begin(), pairs.end());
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

    for (int iteration = 0; iteration < m_config.solverIterations; ++iteration)
    {
        for (Manifold& m : m_manifolds)
        {
            for (std::uint32_t p = 0; p < m.pointCount; ++p)
            {
                // Both tangents share one Coulomb limit. Independent clamps
                // allow excessive friction along a diagonal.
                const Vec3 v = relativeVelocity(m, p);
                auto& jt = m.tangentImpulse[p];
                const Vec3 trial{jt[0] - v.Dot(m.tangents[0]) * m.tangentMass[p][0],
                                 jt[1] - v.Dot(m.tangents[1]) * m.tangentMass[p][1], 0.f};
                const Vec3 next = trial.ClampMagnitude(m.friction * m.normalImpulse[p]);
                applyImpulse(m, p, m.tangents[0] * (next.x - jt[0]) +
                                   m.tangents[1] * (next.y - jt[1]));
                jt[0] = next.x;
                jt[1] = next.y;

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

void PhysicsWorld::AdvanceContinuous(float dt)
{
    auto& hits = m_impacts;
    float remaining = dt;
    // Advance to the earliest solid impact, then recompute all trajectories.
    // A trigger behind a wall must not fire on the discarded part of the path.
    constexpr int maxPasses = 32;
    for (int pass = 0; remaining > 0; ++pass)
    {
        Broadphase(remaining);
        hits.clear();
        double earliest = 1;
        bool limited = false;
        for (const auto& [i, j] : m_continuousPairs)
        {
            const auto& a = m_bodies[i];
            const auto& b = m_bodies[j];
            const auto da = Displacement(a, remaining), db = Displacement(b, remaining);
            if (da == db) continue;
            const bool trigger = a.isTrigger || b.isTrigger;
            const auto hit = Detail::Sweep(ShapeOf(a), da, ShapeOf(b), db);
            if (!hit.Hit())
            {
                if (hit.status != Math::SweepStatus::Miss)
                {
                    m_continuousLimited = true;
                    if (!trigger) limited = true;
                }
                continue;
            }
            if (!trigger)
            {
                // The discrete solver already handled persistent contacts.
                // Only approaching surfaces require a new linear impulse.
                const float approach = (a.velocity - b.velocity).Dot(hit.normal);
                // Dot products after an oblique impact can leave a rounding-size
                // inward speed. Do not keep resolving the same sliding contact.
                const float speed = std::max(a.velocity.Length(), b.velocity.Length());
                const float roundoff = 4 * std::numeric_limits<float>::epsilon() * speed;
                if (approach <= roundoff || a.invMass + b.invMass <= 0) continue;
                earliest = std::min(earliest, hit.fraction);
                if (pass >= maxPasses) limited = true;
            }
            hits.push_back({i, j, hit});
        }

        if (limited)
        {
            // Stop unresolved pairs at their last safe positions. Unrelated
            // bodies still finish their step, even in a trapped bounce loop.
            m_continuousLimited = true;
            auto& hold = m_held;
            hold.assign(m_bodies.size(), false);
            for (const auto& [i, j] : m_continuousPairs)
                if (!m_bodies[i].isTrigger && !m_bodies[j].isTrigger)
                    hold[i] = hold[j] = true;
            for (auto i : m_sweep)
                if (!hold[i]) m_bodies[i].position += Displacement(m_bodies[i], remaining);
            return;
        }

        const float elapsed = float(earliest * remaining);
        for (auto i : m_sweep)
            m_bodies[i].position += Displacement(m_bodies[i], elapsed);

        for (const auto& [i, j, hit] : hits)
        {
            if (hit.fraction > earliest) continue;
            auto& a = m_bodies[i];
            auto& b = m_bodies[j];
            float impulse = 0;
            if (!a.isTrigger && !b.isTrigger)
            {
                const float approach = (a.velocity - b.velocity).Dot(hit.normal);
                if (approach <= 0) continue;
                const float bounce = approach > kRestitutionThreshold ?
                    std::min(a.restitution, b.restitution) : 0.f;
                impulse = (1 + bounce) * approach / (a.invMass + b.invMass);
                if (a.invMass > 0) WakeSlot(i);
                if (b.invMass > 0) WakeSlot(j);
                a.velocity -= hit.normal * (impulse * a.invMass);
                b.velocity += hit.normal * (impulse * b.invMass);
            }
            // A pair can meet more than once. Retain one summary per step.
            const auto existing = std::find_if(m_contacts.begin(), m_contacts.end(),
                [&](const Contact& c) { return c.bodyA == a.id && c.bodyB == b.id; });
            if (existing != m_contacts.end())
                existing->impulse += impulse;
            else
                m_contacts.push_back({a.id, b.id, (hit.pointA + hit.pointB) * 0.5f,
                                      hit.normal, 0.f, impulse});
        }
        remaining -= elapsed;
    }
}

void PhysicsWorld::IntegratePositions(float dt)
{
    const bool sweep = std::any_of(m_bodies.begin(), m_bodies.end(), Continuous);
    if (sweep) AdvanceContinuous(dt);
    for (RigidBody& b : m_bodies)
    {
        if (!b.active || b.type == BodyType::Static || b.asleep)
            continue;
        if (!sweep) b.position += b.velocity * dt;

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

void PhysicsWorld::KeepOnPlane() noexcept
{
    for (RigidBody& b : m_bodies)
    {
        if (!b.active || b.type != BodyType::Dynamic)
            continue;
        b.velocity.z = 0.0f;
        b.angularVelocity.x = 0.0f;
        b.angularVelocity.y = 0.0f;
        // Only the turn around Z stays.
        const float length = std::sqrt(b.rotation.z * b.rotation.z + b.rotation.w * b.rotation.w);
        b.rotation = length > 1.0e-6f
            ? Math::Quat{0.0f, 0.0f, b.rotation.z / length, b.rotation.w / length}
            : Math::Quat::Identity();
    }
}

void PhysicsWorld::UpdateSleep(float dt)
{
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

} // namespace SagaEngine::Physics
