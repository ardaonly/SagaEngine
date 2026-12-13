// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Physics/CollisionEvent.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/CollisionGroup.h>

#include <functional>
#include <mutex>
#include <vector>

namespace SagaEngine::Physics::Detail
{
// The two Jolt broadphase layers still separate moving from static bodies.
// Group and subgroup carry the two 32-bit Saga fields without truncation.
class LayerFilter final : public JPH::GroupFilter
{
public:
    static CollisionFilter Read(const JPH::CollisionGroup& group)
    {
        return {group.GetGroupID(), group.GetSubGroupID()};
    }

    bool CanCollide(const JPH::CollisionGroup& a, const JPH::CollisionGroup& b) const override
    {
        return Read(a).Allows(Read(b));
    }
};

class RigidBodyContacts final : public JPH::ContactListener
{
public:
    explicit RigidBodyContacts(float seconds) : m_seconds(seconds) {}
    void OnContactAdded(const JPH::Body&, const JPH::Body&, const JPH::ContactManifold&,
                        JPH::ContactSettings&) override;
    void OnContactPersisted(const JPH::Body&, const JPH::Body&, const JPH::ContactManifold&,
                            JPH::ContactSettings&) override;
    // Compare complete pair sets after Update. OnContactRemoved also fires
    // for sleeping contacts and is not safe for reading either body.
    void Finish(std::uint64_t step, const std::function<bool(BodyId)>& dormant,
                std::vector<CollisionEvent>& output);
    void Discard();

private:
    const float m_seconds;
    struct Bucket
    {
        std::mutex mutex;
        std::vector<CollisionEvent> contacts;
    };
    std::array<Bucket, 16> m_buckets;
    std::vector<CollisionEvent> m_previous, m_current;
};
} // namespace SagaEngine::Physics::Detail
