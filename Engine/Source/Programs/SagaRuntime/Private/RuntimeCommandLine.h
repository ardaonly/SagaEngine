// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeCommandLine.h
/// @brief App-local command line state shared by SagaRuntime command handlers.

#pragma once

#include <SagaRuntime/RuntimeStartupSession.hpp>

#include "RuntimeHost.h"
#include "RuntimeNetOptions.h"

#include <filesystem>

namespace SagaRuntimeApp
{

struct RuntimeCommandLine
{
    SagaRuntime::RuntimeLaunchOptions launchOptions;
    std::filesystem::path playEnvelope;
    RuntimeInputOptions input;
    bool smokeInteractions = false;
    bool showHelp = false;
    RuntimeNetOptions net; ///< Offline unless --net-server or --net-join is given.
};

} // namespace SagaRuntimeApp
