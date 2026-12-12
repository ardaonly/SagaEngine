// SPDX-License-Identifier: MPL-2.0
/// @file LightComponents.h
/// @brief Live light values of an entity: a directional light and a point or spot light.

#pragma once

#include <array>
#include <cstdint>
#include <type_traits>

namespace SagaEngine::ECS {

/// Sun-like light shining along the entity's local -Y axis.
struct DirectionalLightComponent
{
    static constexpr std::uint16_t kTypeId = 4;

    std::array<float, 3> color{1.0F, 1.0F, 1.0F};
    float intensity = 1.0F;
    bool castsShadows = false;
};

/// Point or spot light. A spot shines along the entity's local -Y axis.
/// Cone angles are full angles in degrees.
struct LocalLightComponent
{
    static constexpr std::uint16_t kTypeId = 5;

    bool spot = false;
    std::array<float, 3> color{1.0F, 1.0F, 1.0F};
    float intensity = 1.0F;
    float range = 10.0F;
    float innerConeDegrees = 20.0F;  ///< Full cone angle at full brightness.
    float outerConeDegrees = 30.0F;  ///< Full cone angle where light reaches zero.
};

static_assert(std::is_trivially_copyable_v<DirectionalLightComponent>,
              "DirectionalLightComponent must be trivially copyable for serialization.");
static_assert(std::is_trivially_copyable_v<LocalLightComponent>,
              "LocalLightComponent must be trivially copyable for serialization.");

} // namespace SagaEngine::ECS
