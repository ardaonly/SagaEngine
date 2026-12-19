// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Physics/PhysicsJoint.h"
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Constraints/TwoBodyConstraint.h>
#include <map>
#include <optional>
#include <set>
#include <vector>

namespace JPH { class PhysicsSystem; }
namespace SagaEngine::Physics::Detail
{
class RigidBodyJoints final
{
public:
    explicit RigidBodyJoints(JPH::PhysicsSystem& system) : world(system) {}
    ~RigidBodyJoints();
    JointId Add(JointState state, JPH::BodyID a, JPH::BodyID b, const DistanceJoint& desc);
    JointId Add(JointState state, JPH::BodyID a, JPH::BodyID b, const HingeJoint& desc);
    JointId Add(JointState state, JPH::BodyID a, JPH::BodyID b, const SwingTwistJoint& desc);
    JointId Add(JointState state, JPH::BodyID a, JPH::BodyID b, const FixedJoint& desc);
    bool Motor(JointId id, HingeMotor motor);
    std::optional<JointState> Read(JointId id) const;
    bool Remove(JointId id);
    void Detach(BodyId body);
    bool Connected(BodyId body) const;
    void Moved(BodyId body);
    bool SetAwake(BodyId id, JPH::BodyID body, bool awake);
    void Finish(std::uint64_t step, float dt);
    std::vector<JointBreak> breaks;

private:
    struct Link
    {
        JPH::Ref<JPH::TwoBodyConstraint> native;
        JointState state;
        float force{}, torque{};
    };
    static JointState Sample(const Link& link);
    JointId Insert(Link link);
    JPH::PhysicsSystem& world;
    std::map<JointId, Link> links;
    std::map<BodyId, std::set<JointId>> incident;
};
} // namespace SagaEngine::Physics::Detail
