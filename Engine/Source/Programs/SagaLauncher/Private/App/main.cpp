// SPDX-License-Identifier: MPL-2.0
/// @file main.cpp
/// @brief Saga product orchestration entry point.

#include "App/SagaApp.h"
#include "App/SagaAppConfig.h"

#include "SagaEngine/Core/Platform/ProductProcess.h"

#include <iostream>

int main(int argc, char* argv[])
{
    const SagaProduct::SagaConfigResult parsed =
        SagaProduct::ParseSagaAppConfig(argc, argv);
    if (!parsed.ok)
    {
        std::cerr << parsed.error << '\n';
        return 2;
    }
    if (parsed.config.showHelp)
    {
        std::cout << SagaProduct::SagaUsageText();
        return 0;
    }
    if (parsed.config.showVersion)
    {
        std::cout << "Saga " << SagaProduct::SagaBuildVersionString() << '\n';
        return 0;
    }

    SagaEngine::Core::PrepareProductProcess("saga");

    SagaProduct::SagaApp app;
    return app.Run(argc, argv, parsed.config, std::cout, std::cerr);
}
