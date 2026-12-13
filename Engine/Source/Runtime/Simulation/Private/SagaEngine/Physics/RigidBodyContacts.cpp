// SPDX-License-Identifier: MPL-2.0
#include "RigidBodyContacts.h"
#include "SagaEngine/Physics/RigidBodyWorld.h"

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Collision/EstimateCollisionResponse.h>

#include <algorithm>
#include <cmath>
#include <tuple>

namespace SagaEngine::Physics::Detail
{
namespace
{
ContactBody Snapshot(const JPH::Body& body)
{
    const auto data = body.GetUserData();
    return {BodyId(std::uint32_t(data)), std::uint32_t(data >> 32),
            LayerFilter::Read(body.GetCollisionGroup()), body.IsSensor()};
}

std::uint64_t Key(const CollisionEvent& e)
{
    return (std::uint64_t(e.a.id) << 32) | std::uint32_t(e.b.id);
}

Math::Vec3 ToSaga(const auto& point)
{
    return {float(point.GetX()), float(point.GetY()), float(point.GetZ())};
}
} // namespace

void RigidBodyContacts::OnContactAdded(const JPH::Body& a, const JPH::Body& b,
                                      const JPH::ContactManifold& manifold,
                                      JPH::ContactSettings& settings)
{
    if (manifold.mRelativeContactPointsOn1.empty()) return;
    CollisionEvent event;
    if (manifold.mPenetrationDepth < 0)
    {
        // Jolt can bounce a body before the surfaces overlap. Match its
        // closing-speed test, excluding near misses and speculative sensors.
        if (settings.mIsSensor) return;
        for (JPH::uint i = 0; i < manifold.mRelativeContactPointsOn1.size(); ++i)
        {
            const auto p = manifold.GetWorldSpaceContactPointOn1(i);
            const auto q = manifold.GetWorldSpaceContactPointOn2(i);
            const auto closing = a.GetPointVelocity(p) - b.GetPointVelocity(q);
            const float gap = JPH::Vec3(q - p).Dot(manifold.mWorldSpaceNormal);
            if (closing.Dot(manifold.mWorldSpaceNormal) * float(RigidBodyWorld::FixedSeconds) > gap)
            {
                event.speculative = true;
                break;
            }
        }
        if (!event.speculative) return;
    }

    event.a = Snapshot(a);
    event.b = Snapshot(b);
    event.normal = ToSaga(manifold.mWorldSpaceNormal);
    if (event.b.id < event.a.id)
    {
        std::swap(event.a, event.b);
        event.normal = -event.normal;
    }
    event.depth = std::max(0.f, manifold.mPenetrationDepth);
    event.pointCount = std::min(std::uint32_t(event.points.size()),
                                std::uint32_t(manifold.mRelativeContactPointsOn1.size()));
    for (std::uint32_t i = 0; i < event.pointCount; ++i)
    {
        const auto mid = (manifold.mRelativeContactPointsOn1[i] +
                          manifold.mRelativeContactPointsOn2[i]) * 0.5f;
        event.points[i] = ToSaga(manifold.mBaseOffset + mid);
    }

    if (!settings.mIsSensor && (a.IsDynamic() || b.IsDynamic()))
    {
        JPH::CollisionEstimationResult estimate;
        JPH::EstimateCollisionResponse(a, b, manifold, estimate, settings.mCombinedFriction,
                                       settings.mCombinedRestitution);
        for (float impulse : estimate.mContactImpulse)
            if (std::isfinite(impulse) && impulse > 0) event.estimatedNormalImpulse += impulse;
    }

    // Jolt can invoke this concurrently. Copy only values, never call game code
    // or acquire a Jolt body lock on a physics worker.
    const auto hash = std::uint32_t(event.a.id) * 0x9e3779b9u + std::uint32_t(event.b.id);
    auto& bucket = m_buckets[(hash ^ (hash >> 16)) % m_buckets.size()];
    std::lock_guard lock(bucket.mutex);
    bucket.contacts.push_back(event);
}

void RigidBodyContacts::OnContactPersisted(const JPH::Body& a, const JPH::Body& b,
                                          const JPH::ContactManifold& manifold,
                                          JPH::ContactSettings& settings)
{
    OnContactAdded(a, b, manifold, settings);
}

void RigidBodyContacts::Discard()
{
    for (auto& bucket : m_buckets) bucket.contacts.clear();
}

void RigidBodyContacts::Finish(std::uint64_t step, const std::function<bool(BodyId)>& dormant,
                               std::vector<CollisionEvent>& output)
{
    m_current.clear();
    for (auto& bucket : m_buckets)
    {
        m_current.insert(m_current.end(), bucket.contacts.begin(), bucket.contacts.end());
        bucket.contacts.clear();
    }

    // CCD can report the same pair twice. Keep its deepest manifold.
    std::sort(m_current.begin(), m_current.end(), [](const auto& a, const auto& b) {
        return std::tuple{Key(a), a.speculative, -a.depth, -a.estimatedNormalImpulse} <
               std::tuple{Key(b), b.speculative, -b.depth, -b.estimatedNormalImpulse};
    });
    m_current.erase(std::unique(m_current.begin(), m_current.end(),
        [](const auto& a, const auto& b) { return Key(a) == Key(b); }), m_current.end());

    const auto begin = output.size();
    const auto emit = [&](CollisionEvent event, ContactPhase phase) {
        event.step = step;
        event.phase = phase;
        if (phase == ContactPhase::Exit) event.estimatedNormalImpulse = 0;
        output.push_back(event);
    };
    auto old = m_previous.begin();
    auto now = m_current.begin();
    while (old != m_previous.end() || now != m_current.end())
    {
        if (old == m_previous.end() || (now != m_current.end() && Key(*now) < Key(*old)))
            emit(*now++, ContactPhase::Enter);
        else if (now == m_current.end() || Key(*old) < Key(*now))
        {
            if (dormant(old->a.id) && dormant(old->b.id))
            {
                old->estimatedNormalImpulse = 0;
                emit(*old, ContactPhase::Stay);
            }
            else emit(*old, ContactPhase::Exit);
            ++old;
        }
        else
        {
            if (old->IsTrigger() != now->IsTrigger())
            {
                emit(*old, ContactPhase::Exit);
                emit(*now, ContactPhase::Enter);
            }
            else emit(*now, ContactPhase::Stay);
            ++old;
            ++now;
        }
    }

    m_previous.clear();
    for (auto i = begin; i < output.size(); ++i)
        if (output[i].phase != ContactPhase::Exit) m_previous.push_back(output[i]);
}
} // namespace SagaEngine::Physics::Detail
