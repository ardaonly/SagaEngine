// SPDX-License-Identifier: MPL-2.0
/// @file ProcessPaths.h
/// @brief Locations that belong to the running process.

#pragma once

#include <filesystem>

namespace SagaEngine::Core
{

/// Absolute path of the running executable, or an empty path when the
/// platform cannot report it. Product code anchors its installed layout
/// (bin/, runtime/dotnet, samples/) on this path.
[[nodiscard]] std::filesystem::path CurrentExecutablePath();

} // namespace SagaEngine::Core
