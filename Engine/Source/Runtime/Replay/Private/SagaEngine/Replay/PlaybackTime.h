// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <chrono>
#include <cstdint>

namespace SagaEngine::Replay::Detail
{
inline constexpr std::uint64_t TickPrecision = 1'000'000'000;

struct TickTime
{
    std::uint64_t whole;
    std::uint64_t fraction;
};

// Non-negative time, recording rates up to 1000 Hz. Split before multiplying
// to keep even the largest nanosecond duration within uint64_t.
[[nodiscard]] constexpr TickTime ToTicks(std::chrono::nanoseconds elapsed, std::uint32_t rate,
                                         std::uint64_t carry = 0) noexcept
{
    const auto ns = static_cast<std::uint64_t>(elapsed.count());
    const auto partial = (ns % TickPrecision) * rate + carry;
    return {(ns / TickPrecision) * rate + partial / TickPrecision, partial % TickPrecision};
}
} // namespace SagaEngine::Replay::Detail
