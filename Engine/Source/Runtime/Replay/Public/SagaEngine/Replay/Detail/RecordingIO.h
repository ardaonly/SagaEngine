// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace SagaEngine::Replay::Detail
{
[[nodiscard]] constexpr bool ValidRate(std::uint32_t hz) noexcept { return hz > 0 && hz <= 1000; }

// Callers validate the envelope before reading fixed-width little-endian fields.
void Put32(std::span<std::uint8_t> out, std::size_t offset, std::uint32_t value);
[[nodiscard]] std::uint32_t Get32(std::span<const std::uint8_t> in, std::size_t offset);
[[nodiscard]] std::uint32_t Checksum(std::span<const std::uint8_t> bytes);

enum class ReadResult { Ok, TooLarge, IoError };
[[nodiscard]] ReadResult ReadRecording(const std::filesystem::path& file, std::size_t maxBytes,
                                       std::vector<std::uint8_t>& bytes);
[[nodiscard]] bool WriteRecording(const std::filesystem::path& file, std::span<const std::uint8_t> bytes,
                                  bool replace = true);
} // namespace SagaEngine::Replay::Detail
