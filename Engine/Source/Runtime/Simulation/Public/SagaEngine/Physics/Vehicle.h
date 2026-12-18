// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Physics/PhysicsTypes.h"
#include <array>

namespace SagaEngine::Physics
{
/// Metres, radians and Nm. +Y up, +Z forward. Defaults suit a 1200 kg chassis
/// with half extents (.85, .25, 1.8) spawned about a metre above the road.
struct VehicleConfig
{
    float wheelbase{2.6f}, track{1.65f}, mountHeight{-.1f};
    float radius{.34f}, width{.22f};
    float minTravel{.12f}, maxTravel{.42f};
    float frequency{2.2f}, damping{.7f}, antiRoll{2200};
    float steerLimit{.52f}, engineTorque{400}, brakeTorque{1800};
    [[nodiscard]] bool Valid() const noexcept;
};

struct VehicleInput
{
    float throttle{}, steering{}; // [-1, 1], negative throttle selects reverse.
    float brake{}, handbrake{}; // [0, 1]
    [[nodiscard]] bool Valid() const noexcept;
    bool operator==(const VehicleInput&) const = default;
};

struct WheelState
{
    Math::Vec3 centre{}, axle{}, spoke{}, contactPoint{}, normal{};
    float suspension{}, steer{}, angularSpeed{};
    bool grounded{};
};

struct VehicleState
{
    // Front left/right, then rear left/right. Axle and spoke are world directions.
    std::array<WheelState, 4> wheels{};
    VehicleInput input{};
    float rpm{};
    int gear{};
};
} // namespace SagaEngine::Physics
