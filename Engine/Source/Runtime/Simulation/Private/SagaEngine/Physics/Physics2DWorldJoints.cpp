// SPDX-License-Identifier: MPL-2.0
/// @file Physics2DWorldJoints.cpp
/// @brief Joints in the 2D physics world: adding, reading, driving and breaking
///        them.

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

} // namespace SagaEngine::Physics
