// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/DeterministicVectors.h"
#include <type_traits>

namespace SagaEngine::Simulation
{
/// Opt-in kinematic state shared by prediction and authoritative replay.
/// Copy all fields into rollback snapshots, including the nonnegative sub-tick
/// remainder. This is a value type, not a network serialization format.
struct FixedMotion
{
    Math::Deterministic::FixedPosition3 position{};
    std::array<std::uint32_t, 3> remainder{};
    std::uint32_t tickRate{};

    constexpr bool operator==(const FixedMotion&) const noexcept = default;

    /// One tick with Q16.16 axis inputs and metres/second. First success
    /// binds the rate. Invalid state or coordinate overflow leaves it intact.
    [[nodiscard]] constexpr bool Step(Math::Deterministic::FixedVec3 input,
                                      Math::Deterministic::Fixed16 speed,
                                      std::uint32_t hz) noexcept
    {
        if (!hz || speed < 0 || (tickRate && tickRate != hz)) return false;
        const auto direction = input.ClampToUnit();
        const std::int64_t divisor = hz;
        auto carry = remainder;
        for (auto r : carry)
            if (r >= hz || (!tickRate && r)) return false;

        // Multiply before dividing: the Q16.16 product already has the
        // Q32.32 position scale. Never quantize 1/hz to a fixed timestep.
        const auto axis = [&](std::int32_t value, std::uint32_t& r) {
            const std::int64_t total = std::int64_t(value) * speed + r;
            // Euclidean division makes opposite steps exactly reversible.
            auto quotient = total / divisor;
            auto residual = total % divisor;
            if (residual < 0) { residual += divisor; --quotient; }
            r = static_cast<std::uint32_t>(residual);
            return Math::Deterministic::Fixed32{quotient};
        };
        const auto next = position.TryAdd({axis(direction.x, carry[0]),
                                           axis(direction.y, carry[1]),
                                           axis(direction.z, carry[2])});
        if (!next) return false;
        position = *next;
        remainder = carry;
        tickRate = hz;
        return true;
    }
};
// WorldState hashes component bytes. Padding would make equal states diverge.
static_assert(sizeof(FixedMotion) == 40 && std::has_unique_object_representations_v<FixedMotion>);
} // namespace SagaEngine::Simulation
