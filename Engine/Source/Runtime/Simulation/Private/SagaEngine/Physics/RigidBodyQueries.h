// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "SagaEngine/Physics/PhysicsTypes.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <vector>

namespace SagaEngine::Physics::Detail
{
RaycastHit CastRay(const JPH::NarrowPhaseQuery&, Math::Vec3 origin, Math::Vec3 direction,
                   float distance, const QueryFilter&);
ShapeCastHit SweepProbe(const JPH::NarrowPhaseQuery&, const JPH::Shape&, Math::Vec3 position,
                        Math::Quat rotation, Math::Vec3 displacement, const QueryFilter&,
                        bool motion, BodyId support);
std::uint32_t SweepAll(const JPH::NarrowPhaseQuery&, const JPH::Shape&, Math::Vec3 position,
                       Math::Quat rotation, Math::Vec3 displacement, const QueryFilter&,
                       std::vector<ShapeCastHit>&);
std::uint32_t CollectOverlaps(const JPH::NarrowPhaseQuery&, const JPH::Shape&, Math::Vec3 position,
                              Math::Quat rotation, const QueryFilter&, std::vector<BodyId>&);
std::uint32_t CollectOverlaps(const JPH::NarrowPhaseQuery&, const JPH::Shape&, Math::Vec3 position,
                              Math::Quat rotation, const QueryFilter&, std::vector<Penetration>&);
} // namespace SagaEngine::Physics::Detail
