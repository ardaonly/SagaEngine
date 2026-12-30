// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace SagaEngine::Resources
{
/// Decode canonical base64 into at most limit bytes.
bool DecodeBuffer(std::string_view text, std::size_t limit, std::vector<std::uint8_t>& bytes);
} // namespace SagaEngine::Resources
