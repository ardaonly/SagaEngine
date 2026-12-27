// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <bit>
#include <cstdint>

namespace SagaEngine::Resources
{
// Format readers validate the input span before reading an unaligned word.
[[nodiscard]] constexpr std::uint32_t ReadLe32(const std::uint8_t* p) noexcept
{
    return static_cast<std::uint32_t>(p[0])
         | (static_cast<std::uint32_t>(p[1]) << 8)
         | (static_cast<std::uint32_t>(p[2]) << 16)
         | (static_cast<std::uint32_t>(p[3]) << 24);
}

[[nodiscard]] constexpr float ReadLeFloat(const std::uint8_t* p) noexcept
{
    return std::bit_cast<float>(ReadLe32(p));
}
} // namespace SagaEngine::Resources
