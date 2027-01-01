// SPDX-License-Identifier: MPL-2.0
/// @file Physics2DWorldDetail.h
/// @brief The Box2D conversions and the world's state the Physics2DWorld*.cpp
///        files share. Private to them.

#pragma once

#include "SagaEngine/Physics/Physics2DWorld.h"
#include <box2d/box2d.h>
#include <box2d/collision.h>
#include <box2d/math_functions.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <unordered_map>

namespace SagaEngine::Physics::Physics2DWorldDetail
{
// Box2D filters with 64 bits; layers use the low 32. Two more bits keep
// triggers and one-way platforms apart, so queries can leave them out.
constexpr std::uint64_t kOneWayBit = std::uint64_t{1} << 32;
constexpr std::uint64_t kTriggerBit = std::uint64_t{1} << 33;

[[nodiscard]] inline bool Finite(float value) noexcept { return std::isfinite(value); }
[[nodiscard]] inline bool Finite(Vec2f value) noexcept { return Finite(value.x) && Finite(value.y); }

[[nodiscard]] inline b2Vec2 ToB2(Vec2f value) noexcept { return {value.x, value.y}; }
[[nodiscard]] inline b2Pos ToPos(Vec2f value) noexcept { return {value.x, value.y}; }
[[nodiscard]] inline Vec2f FromB2(b2Vec2 value) noexcept { return {value.x, value.y}; }
[[nodiscard]] inline Vec2f FromPos(b2Pos value) noexcept
{
    return {static_cast<float>(value.x), static_cast<float>(value.y)};
}

[[nodiscard]] inline float AngleOf(b2Rot rotation) noexcept { return std::atan2(rotation.s, rotation.c); }

[[nodiscard]] inline b2BodyType ToB2(Body2DType type) noexcept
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

[[nodiscard]] inline Entry* EntryOf(b2ShapeId shape) noexcept
{
    return static_cast<Entry*>(b2Shape_GetUserData(shape));
}

/// The body's own up, its local +Y in the world.
[[nodiscard]] inline b2Vec2 UpOf(b2BodyId body) noexcept
{
    const b2Rot rotation = b2Body_GetRotation(body);
    return {-rotation.s, rotation.c};
}

} // namespace SagaEngine::Physics::Physics2DWorldDetail

namespace SagaEngine::Physics
{
using namespace Physics2DWorldDetail;

struct JointEntry
{
    b2JointId joint = b2_nullJointId;
    Joint2DType type = Joint2DType::Hinge;
    Body2DId bodyA = Body2DId::kInvalid;
    Body2DId bodyB = Body2DId::kInvalid;
};

[[nodiscard]] inline bool Finite(const Joint2DDesc& desc) noexcept
{
    return Finite(desc.anchor) && Finite(desc.anchorB) && Finite(desc.axis) && Finite(desc.lower) &&
           Finite(desc.upper) && Finite(desc.motorSpeed) && Finite(desc.maxMotorForce) &&
           Finite(desc.springHertz) && Finite(desc.springDamping) && Finite(desc.breakForce) &&
           Finite(desc.breakTorque);
}

/// How far body B's joint frame has turned against body A's.
[[nodiscard]] inline float FrameAngle(b2JointId joint) noexcept
{
    const b2Rot frameA = b2MulRot(b2Body_GetRotation(b2Joint_GetBodyA(joint)), b2Joint_GetLocalFrameA(joint).q);
    const b2Rot frameB = b2MulRot(b2Body_GetRotation(b2Joint_GetBodyB(joint)), b2Joint_GetLocalFrameB(joint).q);
    return AngleOf(b2InvMulRot(frameA, frameB));
}

/// How far body B's joint point has moved from body A's along A's frame axis.
[[nodiscard]] inline float FrameTranslation(b2JointId joint) noexcept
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

} // namespace SagaEngine::Physics
