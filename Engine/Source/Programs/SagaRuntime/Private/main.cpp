// SPDX-License-Identifier: MPL-2.0
/// @file main.cpp
/// @brief Provides the thin SagaRuntime process entry point.

#include "RuntimeApplication.h"

#include "SagaEngine/Core/Platform/ProductProcess.h"

int main(int argc, char* argv[])
{
    SagaEngine::Core::PrepareProductProcess("saga-runtime");
    return SagaRuntimeApp::RunRuntimeApplication(argc, argv);
}
