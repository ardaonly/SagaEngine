// SPDX-License-Identifier: MPL-2.0
#include "RigidBodyJoints.h"

#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>
#include <set>

namespace SagaEngine::Physics::Detail
{
namespace
{
JPH::Vec3 Native(Math::Vec3 p) { return {p.x, p.y, p.z}; }
Math::Vec3 Position(const auto& v) { return {float(v.GetX()), float(v.GetY()), float(v.GetZ())}; }
bool Nonnegative(float v) { return std::isfinite(v) && v >= 0; }

bool Valid(HingeMotor m, float lo, float hi)
{
    if (!std::isfinite(m.target) || !Nonnegative(m.maxTorque)) return false;
    if (m.mode == MotorMode::Off) return true;
    return m.maxTorque > 0 && (m.mode == MotorMode::Velocity ||
        (m.mode == MotorMode::Position && m.target >= lo && m.target <= hi));
}

// The motor acts about the pivot, often far from the body's centre of mass.
// Project the principal moments onto the axis and apply the parallel-axis term.
float InversePivotInertia(const JPH::Body& body, JPH::RVec3 pivot, JPH::Vec3 axis)
{
    if (!body.IsDynamic()) return 0;
    const auto& motion = *body.GetMotionProperties();
    const auto n = (body.GetRotation() * motion.GetInertiaRotation()).Conjugated() * axis;
    const auto inv = motion.GetInverseInertiaDiagonal();
    const auto arm = JPH::Vec3(pivot - body.GetCenterOfMassPosition()).Cross(axis);
    return 1.f / (n.Dot(n / inv) + arm.LengthSq() / motion.GetInverseMass());
}

void Drive(JPH::HingeConstraint& hinge, HingeMotor m)
{
    hinge.GetMotorSettings().SetTorqueLimit(m.maxTorque);
    hinge.SetTargetAngularVelocity(m.mode == MotorMode::Velocity ? m.target : 0);
    if (m.mode == MotorMode::Position) hinge.SetTargetAngle(m.target);
    hinge.SetMotorState(m.mode == MotorMode::Off ? JPH::EMotorState::Off :
        m.mode == MotorMode::Velocity ? JPH::EMotorState::Velocity : JPH::EMotorState::Position);
}
} // namespace

RigidBodyJoints::~RigidBodyJoints()
{
    for (auto& [id, link] : links) world.RemoveConstraint(link.native);
}

JointId RigidBodyJoints::Insert(Link link)
{
    if (!link.native) return JointId::Invalid;
    static std::atomic<std::uint64_t> next{1};
    const auto id = JointId(next.fetch_add(1, std::memory_order_relaxed));
    incident[link.state.a].insert(id);
    incident[link.state.b].insert(id);
    auto* native = links.emplace(id, std::move(link)).first->second.native.GetPtr();
    world.AddConstraint(native);
    world.GetBodyInterface().ActivateConstraint(native);
    return id;
}

JointId RigidBodyJoints::Add(JointState state, JPH::BodyID a, JPH::BodyID b, const DistanceJoint& d)
{
    if (!d.pointA.IsFinite() || !d.pointB.IsFinite() || !Nonnegative(d.minimum) ||
        !Nonnegative(d.maximum) || d.minimum > d.maximum || !Nonnegative(d.breakForce))
        return JointId::Invalid;
    JPH::DistanceConstraintSettings settings;
    settings.mPoint1 = JPH::RVec3(Native(d.pointA));
    settings.mPoint2 = JPH::RVec3(Native(d.pointB));
    settings.mMinDistance = state.minimum = d.minimum;
    settings.mMaxDistance = state.maximum = d.maximum;
    state.kind = JointKind::Distance;
    return Insert({world.GetBodyInterface().CreateConstraint(&settings, a, b), state, d.breakForce});
}

JointId RigidBodyJoints::Add(JointState state, JPH::BodyID a, JPH::BodyID b, const HingeJoint& d)
{
    const auto frame = Math::OrthonormalBasis(d.axis);
    constexpr float pi = std::numbers::pi_v<float>;
    if (!frame || !d.pivot.IsFinite() || !(d.minimum >= -pi && d.minimum <= 0 &&
        d.maximum >= 0 && d.maximum <= pi) || !Nonnegative(d.breakForce) ||
        !Nonnegative(d.breakTorque) || !Valid(d.motor, d.minimum, d.maximum)) return JointId::Invalid;
    JPH::HingeConstraintSettings settings;
    // Long offsets on small bodies couple the motor and pivot strongly.
    // Increase iterations only for islands containing a hinge.
    settings.mNumVelocityStepsOverride = 24;
    settings.mNumPositionStepsOverride = 8;
    settings.mPoint1 = settings.mPoint2 = JPH::RVec3(Native(d.pivot));
    settings.mHingeAxis1 = settings.mHingeAxis2 = Native(frame->normal);
    settings.mNormalAxis1 = settings.mNormalAxis2 = Native(frame->tangent);
    settings.mLimitsMin = state.minimum = d.minimum;
    settings.mLimitsMax = state.maximum = d.maximum;
    state.kind = JointKind::Hinge;
    state.motor = d.motor;
    auto* hinge = static_cast<JPH::HingeConstraint*>(world.GetBodyInterface().CreateConstraint(&settings, a, b));
    if (!hinge) return JointId::Invalid;
    const auto pivot = settings.mPoint1;
    const auto axis = settings.mHingeAxis1;
    const float inverse = InversePivotInertia(*hinge->GetBody1(), pivot, axis) +
                          InversePivotInertia(*hinge->GetBody2(), pivot, axis);
    if (inverse > 0 && std::isfinite(inverse))
    {
        constexpr float omega = 2 * pi * 2.f;
        hinge->GetMotorSettings().mSpringSettings = JPH::SpringSettings(
            JPH::ESpringMode::StiffnessAndDamping, omega * omega / inverse, 2 * omega / inverse);
    }
    Drive(*hinge, d.motor);
    return Insert({hinge, state, d.breakForce, d.breakTorque});
}

JointId RigidBodyJoints::Add(JointState state, JPH::BodyID a, JPH::BodyID b, const SwingTwistJoint& d)
{
    const auto frame = Math::OrthonormalBasis(d.axis);
    constexpr float pi = std::numbers::pi_v<float>;
    if (!frame || !d.pivot.IsFinite() || !(d.swing > 0 && d.swing < pi && d.twist >= 0 && d.twist < pi))
        return JointId::Invalid;
    JPH::SwingTwistConstraintSettings settings;
    settings.mPosition1 = settings.mPosition2 = JPH::RVec3(Native(d.pivot));
    settings.mTwistAxis1 = settings.mTwistAxis2 = Native(frame->normal);
    settings.mPlaneAxis1 = settings.mPlaneAxis2 = Native(frame->tangent);
    settings.mNormalHalfConeAngle = settings.mPlaneHalfConeAngle = d.swing;
    settings.mTwistMinAngle = -d.twist;
    settings.mTwistMaxAngle = d.twist;
    state.kind = JointKind::SwingTwist;
    state.maximum = d.swing;
    return Insert({world.GetBodyInterface().CreateConstraint(&settings, a, b), state});
}

JointId RigidBodyJoints::Add(JointState state, JPH::BodyID a, JPH::BodyID b, const FixedJoint& d)
{
    if (!d.pivot.IsFinite() || !Nonnegative(d.breakForce) || !Nonnegative(d.breakTorque))
        return JointId::Invalid;
    JPH::FixedConstraintSettings settings;
    settings.mAutoDetectPoint = false;
    settings.mPoint1 = settings.mPoint2 = JPH::RVec3(Native(d.pivot));
    // Off-centre loads couple the position and rotation solves.
    settings.mNumVelocityStepsOverride = 24;
    settings.mNumPositionStepsOverride = 8;
    state.kind = JointKind::Fixed;
    return Insert({world.GetBodyInterface().CreateConstraint(&settings, a, b),
                   state, d.breakForce, d.breakTorque});
}

bool RigidBodyJoints::Motor(JointId id, HingeMotor motor)
{
    const auto it = links.find(id);
    if (it == links.end()) return false;
    auto& link = it->second;
    auto& state = link.state;
    if (state.kind != JointKind::Hinge || !Valid(motor, state.minimum, state.maximum)) return false;
    if (state.motor == motor) return true;
    Drive(static_cast<JPH::HingeConstraint&>(*link.native), motor);
    state.motor = motor;
    link.native->ResetWarmStart();
    world.GetBodyInterface().ActivateConstraint(link.native);
    return true;
}

JointState RigidBodyJoints::Sample(const Link& link)
{
    auto state = link.state;
    const auto& c = *link.native;
    state.pointA = Position(c.GetBody1()->GetCenterOfMassTransform() * c.GetConstraintToBody1Matrix().GetTranslation());
    state.pointB = Position(c.GetBody2()->GetCenterOfMassTransform() * c.GetConstraintToBody2Matrix().GetTranslation());
    if (state.kind == JointKind::SwingTwist)
    {
        const auto q = static_cast<const JPH::SwingTwistConstraint&>(c).GetRotationInConstraintSpace();
        state.value = std::acos(std::clamp((q * JPH::Vec3::sAxisX()).GetX(), -1.f, 1.f));
    }
    else if (state.kind == JointKind::Hinge)
        state.value = static_cast<const JPH::HingeConstraint&>(c).GetCurrentAngle();
    else if (state.kind == JointKind::Distance)
        state.value = (state.pointB - state.pointA).Length();
    // A fixed link has no scalar degree of freedom. Keep the wire value zero.
    return state;
}

std::optional<JointState> RigidBodyJoints::Read(JointId id) const
{
    const auto it = links.find(id);
    if (it == links.end()) return {};
    return Sample(it->second);
}

bool RigidBodyJoints::Remove(JointId id)
{
    const auto it = links.find(id);
    if (it == links.end()) return false;
    world.RemoveConstraint(it->second.native);
    world.GetBodyInterface().ActivateConstraint(it->second.native);
    for (auto body : {it->second.state.a, it->second.state.b})
    {
        auto entry = incident.find(body);
        entry->second.erase(id);
        if (entry->second.empty()) incident.erase(entry);
    }
    links.erase(it);
    return true;
}

void RigidBodyJoints::Detach(BodyId body)
{
    while (Connected(body)) Remove(*incident.at(body).begin());
}

bool RigidBodyJoints::Connected(BodyId body) const
{
    return incident.contains(body);
}

void RigidBodyJoints::Moved(BodyId body)
{
    if (!Connected(body)) return;
    for (auto id : incident.at(body))
    {
        auto& link = links.at(id);
        link.native->ResetWarmStart();
        world.GetBodyInterface().ActivateConstraint(link.native);
    }
}

bool RigidBodyJoints::SetAwake(BodyId id, JPH::BodyID body, bool awake)
{
    // A shared static support must not connect otherwise independent islands.
    std::vector<JPH::BodyID> group{body};
    std::vector<BodyId> queue{id};
    std::set<BodyId> seen{id};
    for (std::size_t i = 0; i < queue.size(); ++i)
    {
        const auto current = queue[i];
        if (!Connected(current)) continue;
        for (auto joint : incident.at(current))
        {
            const auto& link = links.at(joint);
            const bool first = current == link.state.a;
            auto* other = first ? link.native->GetBody2() : link.native->GetBody1();
            const auto next = first ? link.state.b : link.state.a;
            if (!awake && (link.state.motor.mode != MotorMode::Off ||
                (other->IsKinematic() && other->IsActive()))) return false;
            if (other->IsDynamic() && seen.insert(next).second)
            {
                if (!awake && !other->GetAllowSleeping()) return false;
                queue.push_back(next);
                group.push_back(other->GetID());
            }
        }
    }
    if (awake) world.GetBodyInterface().ActivateBodies(group.data(), int(group.size()));
    else
    {
        for (auto member : group)
        {
            JPH::BodyLockWrite lock(world.GetBodyLockInterface(), member);
            lock.GetBody().ResetForce();
            lock.GetBody().ResetTorque();
        }
        world.GetBodyInterface().DeactivateBodies(group.data(), int(group.size()));
    }
    return true;
}

void RigidBodyJoints::Finish(std::uint64_t step, float dt)
{
    // Sample only after all solver jobs complete. Never remove a live constraint
    // from a Jolt callback, or compare cached impulses on a sleeping island.
    for (auto it = links.begin(); it != links.end();)
    {
        const auto& [id, link] = *it++;
        if ((!link.force && !link.torque) || !link.native->IsActive()) continue;
        float force{}, torque{};
        if (link.state.kind == JointKind::Hinge)
        {
            const auto& h = static_cast<const JPH::HingeConstraint&>(*link.native);
            force = h.GetTotalLambdaPosition().Length() / dt;
            torque = std::hypot(h.GetTotalLambdaRotation().Length(),
                h.GetTotalLambdaRotationLimits() + h.GetTotalLambdaMotor()) / dt;
        }
        else if (link.state.kind == JointKind::Fixed)
        {
            const auto& fixed = static_cast<const JPH::FixedConstraint&>(*link.native);
            force = fixed.GetTotalLambdaPosition().Length() / dt;
            torque = fixed.GetTotalLambdaRotation().Length() / dt;
        }
        else if (link.state.kind == JointKind::Distance)
        {
            const auto& d = static_cast<const JPH::DistanceConstraint&>(*link.native);
            force = std::abs(d.GetTotalLambdaPosition()) / dt;
        }
        if ((link.force && force > link.force) || (link.torque && torque > link.torque))
        {
            breaks.push_back({id, step, Sample(link), force, torque});
            Remove(id);
        }
    }
}
} // namespace SagaEngine::Physics::Detail
