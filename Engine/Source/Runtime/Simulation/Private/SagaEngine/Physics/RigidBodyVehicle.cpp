// SPDX-License-Identifier: MPL-2.0
#include "RigidBodyVehicle.h"
#include "RigidBodyContacts.h"

#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>
#include <cmath>

namespace SagaEngine::Physics
{
bool VehicleInput::Valid() const noexcept
{
    return std::abs(throttle) <= 1 && std::abs(steering) <= 1 &&
        brake >= 0 && brake <= 1 && handbrake >= 0 && handbrake <= 1;
}

bool VehicleConfig::Valid() const noexcept
{
    return radius > 0 && radius <= 5 && width > 0 && width <= 2 * radius &&
        track > width && track <= 20 && wheelbase > 2 * radius && wheelbase <= 30 &&
        std::abs(mountHeight) <= 5 && minTravel >= 0 && minTravel < maxTravel && maxTravel <= 5 &&
        frequency > 0 && frequency <= 30 && damping >= 0 && damping <= 5 &&
        antiRoll >= 0 && antiRoll <= 1.e6f && steerLimit > 0 && steerLimit < 1.57f &&
        engineTorque > 0 && engineTorque <= 1.e5f && brakeTorque > 0 && brakeTorque <= 1.e5f;
}

namespace Detail
{
RigidBodyVehicle::RigidBodyVehicle(JPH::PhysicsSystem& world, JPH::BodyID chassis,
    JPH::ObjectLayer layer, const VehicleConfig& c) : m_world(world)
{
    JPH::VehicleConstraintSettings settings;
    auto* controller = new JPH::WheeledVehicleControllerSettings();
    settings.mController = controller;
    controller->mEngine.mMaxTorque = c.engineTorque;
    controller->mDifferentials.resize(1);
    controller->mDifferentials[0].mLeftWheel = 2;
    controller->mDifferentials[0].mRightWheel = 3;
    for (int i = 0; i < 4; ++i)
    {
        auto* wheel = new JPH::WheelSettingsWV();
        settings.mWheels.push_back(wheel);
        const bool front = i < 2;
        wheel->mPosition = {(i % 2 ? .5f : -.5f) * c.track, c.mountHeight,
                            (front ? .5f : -.5f) * c.wheelbase};
        wheel->mRadius = c.radius;
        wheel->mWidth = c.width;
        wheel->mSuspensionMinLength = c.minTravel;
        wheel->mSuspensionMaxLength = c.maxTravel;
        wheel->mSuspensionSpring.mFrequency = c.frequency;
        wheel->mSuspensionSpring.mDamping = c.damping;
        wheel->mMaxSteerAngle = front ? c.steerLimit : 0;
        wheel->mMaxBrakeTorque = c.brakeTorque;
        wheel->mMaxHandBrakeTorque = front ? 0 : 2 * c.brakeTorque;
    }
    settings.mAntiRollBars.resize(2);
    for (int i = 0; i < 2; ++i)
    {
        auto& bar = settings.mAntiRollBars[i];
        bar.mLeftWheel = 2 * i;
        bar.mRightWheel = 2 * i + 1;
        bar.mStiffness = c.antiRoll;
    }
    {
        JPH::BodyLockWrite lock(world.GetBodyLockInterface(), chassis);
        m_vehicle = new JPH::VehicleConstraint(lock.GetBody(), settings);
    }
    auto* tester = new JPH::VehicleCollisionTesterCastSphere(layer, .5f * c.width);
    tester->SetBodyFilter(this);
    m_vehicle->SetVehicleCollisionTester(tester);
    world.AddConstraint(m_vehicle);
    world.AddStepListener(m_vehicle);
}

RigidBodyVehicle::~RigidBodyVehicle()
{
    m_world.RemoveStepListener(m_vehicle);
    m_world.RemoveConstraint(m_vehicle);
}

bool RigidBodyVehicle::ShouldCollide(const JPH::BodyID& id) const
{
    return id != m_vehicle->GetVehicleBody()->GetID();
}

bool RigidBodyVehicle::ShouldCollideLocked(const JPH::Body& body) const
{
    const auto* chassis = m_vehicle->GetVehicleBody();
    return &body != chassis && !body.IsSensor() &&
        LayerFilter::Read(chassis->GetCollisionGroup()).Allows(LayerFilter::Read(body.GetCollisionGroup()));
}

bool RigidBodyVehicle::Drive(VehicleInput input)
{
    auto* drive = static_cast<JPH::WheeledVehicleController*>(m_vehicle->GetController());
    drive->SetDriverInput(input.throttle, input.steering, input.brake, input.handbrake);
    const bool wake = input != m_input || input.throttle != 0;
    m_input = input;
    return wake;
}

VehicleState RigidBodyVehicle::Read() const
{
    const auto vec = [](const auto& v) { return Math::Vec3{float(v.GetX()), float(v.GetY()), float(v.GetZ())}; };
    const auto* drive = static_cast<const JPH::WheeledVehicleController*>(m_vehicle->GetController());
    VehicleState state;
    state.input = m_input;
    state.rpm = drive->GetEngine().GetCurrentRPM();
    state.gear = drive->GetTransmission().GetCurrentGear();
    for (unsigned i = 0; i < state.wheels.size(); ++i)
    {
        const auto* wheel = m_vehicle->GetWheel(i);
        const auto pose = m_vehicle->GetWheelWorldTransform(i, JPH::Vec3::sAxisX(), JPH::Vec3::sAxisY());
        auto& out = state.wheels[i];
        out.centre = vec(pose.GetTranslation());
        out.axle = vec(pose.GetAxisX());
        out.spoke = vec(pose.GetAxisY());
        out.suspension = wheel->GetSuspensionLength();
        out.steer = wheel->GetSteerAngle();
        out.angularSpeed = wheel->GetAngularVelocity();
        out.grounded = wheel->HasContact();
        if (out.grounded)
        {
            out.contactPoint = vec(wheel->GetContactPosition());
            out.normal = vec(wheel->GetContactNormal());
        }
    }
    return state;
}
} // namespace Detail
} // namespace SagaEngine::Physics
