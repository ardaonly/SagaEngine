// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeCommandLine.h
/// @brief App-local command line state shared by SagaRuntime command handlers.

#pragma once

#include <SagaRuntime/RuntimeStartupSession.hpp>

#include "RuntimeHost.h"
#include "RuntimeNetOptions.h"

#include <filesystem>
#include <optional>

namespace SagaRuntimeApp
{

struct RuntimeCommandLine
{
    SagaRuntime::RuntimeLaunchOptions launchOptions;
    std::filesystem::path playEnvelope;
    std::string exportRunId;
    RuntimeInputOptions input;
    bool smokeInteractions = false;
    bool showHelp = false;
    std::filesystem::path netReplay;
    std::filesystem::path replayTest;
    std::optional<std::uint32_t> netTick;
    RuntimeNetOptions net; ///< Offline unless --net-server or --net-join is given.
    RuntimeGraphicsOptions graphics; ///< Changes to the saved graphics settings.
};

} // namespace SagaRuntimeApp
