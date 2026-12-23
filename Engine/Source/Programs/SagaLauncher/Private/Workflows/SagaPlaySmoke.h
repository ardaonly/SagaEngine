// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <chrono>
#include <filesystem>
#include <string>

namespace SagaProduct
{
/// Presses Play once in a project, the way the editor's Play button does, but
/// without a window: the toolchain is found from this Saga's own folder, the
/// game runs headless for a moment, then Stop. Used to check that Play works
/// in a downloaded or installed Saga, not only in a build tree.
struct SagaPlaySmokeRequest
{
    std::filesystem::path executablePath;
    std::filesystem::path projectManifestPath;
    std::filesystem::path reportPath;
    std::chrono::seconds startupLimit{240};
};

struct SagaPlaySmokeResult
{
    bool ok = false;
    /// Idle, Preparing, Starting, Running, Stopping, Completed or Failed.
    std::string state;
    /// The first problem, as the editor would show it; empty when ok.
    std::string problem;
};

[[nodiscard]] SagaPlaySmokeResult RunPlaySmoke(const SagaPlaySmokeRequest& request);
} // namespace SagaProduct
