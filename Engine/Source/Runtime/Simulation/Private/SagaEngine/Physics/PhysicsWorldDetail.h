// SPDX-License-Identifier: MPL-2.0
/// @file PhysicsWorldDetail.h
/// @brief The maths and limits the PhysicsWorld*.cpp files share. Private to
///        them.

#pragma once

#include "SagaEngine/Physics/PhysicsWorld.h"
#include "PhysicsCollision.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace SagaEngine::Physics
{

using Math::Vec3;

} // namespace SagaEngine::Physics

namespace SagaEngine::Physics::PhysicsWorldDetail
{

[[nodiscard]] inline Detail::WorldShape ShapeOf(const RigidBody& body) noexcept
{
    return Detail::MakeWorldShape(body.shape, body.position, body.rotation);
}

[[nodiscard]] inline bool IsLive(const RigidBody& b) noexcept
{
    return b.type == BodyType::Kinematic || (b.type == BodyType::Dynamic && !b.asleep);
}

} // namespace SagaEngine::Physics::PhysicsWorldDetail
