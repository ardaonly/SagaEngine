// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "RuntimeGraphicsSettings.h"
#include "RuntimeHost.h"
#include "RuntimeNetOptions.h"

#include <filesystem>

namespace SagaRuntimeApp
{
[[nodiscard]] RuntimeHostResult RunRuntimeFrameLoop(
    const std::filesystem::path& playEnvelope,
    bool headless,
    bool smokeInteractions,
    bool legacyGenericMode, const RuntimeInputOptions& inputOptions = {},
    const RuntimeNetOptions& net = {}, const RuntimeGraphicsOptions& graphics = {},
    const std::string& exportRunId = {});
} // namespace SagaRuntimeApp
