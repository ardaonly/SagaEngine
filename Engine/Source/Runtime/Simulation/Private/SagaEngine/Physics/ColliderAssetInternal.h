// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Physics/ColliderAsset.h"
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <vector>

namespace SagaEngine::Physics::Detail
{
void EnsureJolt();
JPH::RefConst<JPH::Shape> MakePrimitive(const CollisionShape& shape);

struct ColliderData
{
    ColliderVersion version;
    JPH::RefConst<JPH::Shape> shape;
    std::vector<ColliderPart> parts;
    std::vector<float> gridX, gridZ;
    bool Fits(Math::Vec3 position) const;
};
} // namespace SagaEngine::Physics::Detail
