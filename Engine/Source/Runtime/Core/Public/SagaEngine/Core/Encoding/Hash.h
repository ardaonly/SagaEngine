// SPDX-License-Identifier: MPL-2.0
#pragma once

/// @file Hash.h
/// @brief The engine's one CRC-32 and FNV-1a implementation.
///
/// Every checksum or stable hash in the engine goes through these helpers, so
/// two modules can never disagree about how the same bytes hash.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace SagaEngine::Core::Hash
{

// ─── CRC-32 (IEEE 802.3, reflected 0xEDB88320) ───────────────────────────────

namespace Detail
{
[[nodiscard]] constexpr std::array<std::uint32_t, 256> MakeCrc32Table() noexcept
{
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i)
    {
        std::uint32_t crc = i;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        table[i] = crc;
    }
    return table;
}

inline constexpr auto kCrc32Table = MakeCrc32Table();
} // namespace Detail

/// Continues a CRC-32 over more bytes. Start from kCrc32Init and finish with
/// FinishCrc32, or use Crc32 for a single buffer.
inline constexpr std::uint32_t kCrc32Init = 0xFFFFFFFFu;

[[nodiscard]] constexpr std::uint32_t UpdateCrc32(std::uint32_t state, const std::uint8_t* data,
                                                  std::size_t size) noexcept
{
    for (std::size_t i = 0; i < size; ++i)
        state = (state >> 8) ^ Detail::kCrc32Table[(state ^ data[i]) & 0xFFu];
    return state;
}

[[nodiscard]] constexpr std::uint32_t FinishCrc32(std::uint32_t state) noexcept
{
    return state ^ 0xFFFFFFFFu;
}

/// Standard CRC-32 of a buffer (the zlib / PNG / Ethernet checksum).
[[nodiscard]] constexpr std::uint32_t Crc32(const std::uint8_t* data, std::size_t size) noexcept
{
    return FinishCrc32(UpdateCrc32(kCrc32Init, data, size));
}

// ─── FNV-1a 64-bit ───────────────────────────────────────────────────────────

inline constexpr std::uint64_t kFnv1a64Offset = 14695981039346656037ULL;
inline constexpr std::uint64_t kFnv1a64Prime = 1099511628211ULL;

[[nodiscard]] constexpr std::uint64_t Fnv1a64Byte(std::uint64_t hash, std::uint8_t byte) noexcept
{
    return (hash ^ byte) * kFnv1a64Prime;
}

[[nodiscard]] constexpr std::uint64_t Fnv1a64(const std::uint8_t* data, std::size_t size,
                                              std::uint64_t hash = kFnv1a64Offset) noexcept
{
    for (std::size_t i = 0; i < size; ++i)
        hash = Fnv1a64Byte(hash, data[i]);
    return hash;
}

[[nodiscard]] constexpr std::uint64_t Fnv1a64(std::string_view text,
                                              std::uint64_t hash = kFnv1a64Offset) noexcept
{
    for (const char c : text)
        hash = Fnv1a64Byte(hash, static_cast<std::uint8_t>(c));
    return hash;
}

} // namespace SagaEngine::Core::Hash
