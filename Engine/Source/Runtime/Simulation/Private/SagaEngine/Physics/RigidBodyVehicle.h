// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Physics/Vehicle.h"
#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Vehicle/VehicleConstraint.h>

namespace SagaEngine::Physics::Detail
{
// The collision tester borrows this filter until the constraint is released.
class RigidBodyVehicle final : private JPH::BodyFilter
{
public:
    RigidBodyVehicle(JPH::PhysicsSystem&, JPH::BodyID, JPH::ObjectLayer, const VehicleConfig&);
    ~RigidBodyVehicle() override;
    RigidBodyVehicle(const RigidBodyVehicle&) = delete;
    bool Drive(VehicleInput);
    VehicleState Read() const;

private:
    bool ShouldCollide(const JPH::BodyID&) const override;
    bool ShouldCollideLocked(const JPH::Body&) const override;
    JPH::PhysicsSystem& m_world;
    JPH::Ref<JPH::VehicleConstraint> m_vehicle;
    VehicleInput m_input{};
};
} // namespace SagaEngine::Physics::Detail
