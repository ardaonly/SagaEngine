// SPDX-License-Identifier: MPL-2.0
/// @file TintComponent.h
/// @brief RGBA color multiplied with an entity's material color.

#pragma once

#include <array>
#include <cstdint>
#include <type_traits>

namespace SagaEngine::ECS {

/// Color multiplied with the material color when the entity is drawn. White
/// leaves the material unchanged.
struct TintComponent
{
    static constexpr std::uint16_t kTypeId = 3;

    std::array<float, 4> rgba{1.0F, 1.0F, 1.0F, 1.0F};
};

static_assert(std::is_trivially_copyable_v<TintComponent>,
              "TintComponent must be trivially copyable for serialization.");

} // namespace SagaEngine::ECS
