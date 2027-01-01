// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <optional>
#include <string_view>

namespace SagaRuntime::Play
{
/// An optional visual override. In 2D only depth applies, in 3D only upright.
struct RuntimeFoldlight
{
    float depth = 0.0f;
    bool upright = false;
};

/// Validate the same component in the editor and the player.
[[nodiscard]] std::optional<RuntimeFoldlight> ParseFoldlight(std::string_view json, bool twoDimensional);
} // namespace SagaRuntime::Play
