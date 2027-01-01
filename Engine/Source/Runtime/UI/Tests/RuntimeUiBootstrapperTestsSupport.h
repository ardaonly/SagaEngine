// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeUiBootstrapperTestsSupport.h
/// @brief The fixtures and helpers the tests split out of RuntimeUiBootstrapperTests.cpp share.

#pragma once

#include <gtest/gtest.h>
#include "SagaEngine/UI/RuntimeUiBootstrapper.h"
#include "SagaEngine/UI/UiBackendFactory.h"
#include "SagaEngine/Input/Mapping/DigitalActionMap.h"
#include <filesystem>
#include <fstream>

namespace RuntimeUiBootstrapperTestsSupport
{

namespace SagaUI = ::SagaEngine::UI;

[[nodiscard]] inline std::filesystem::path TestRoot(const char* name)
{
    return std::filesystem::temp_directory_path() / "SagaRuntimeUiTests" / name;
}

inline void WriteConnectScreen(const std::filesystem::path& root)
{
    std::filesystem::create_directories(root / "UI");
    std::ofstream document(root / "UI" / "connect_screen.rml");
    document << "<rml/>";
}

[[nodiscard]] inline SagaUI::UiRuntimeBootstrapRequest MakeRequest(
    std::filesystem::path contentRoot)
{
    SagaUI::UiRuntimeBootstrapRequest request;
    request.backend = std::make_unique<SagaUI::NullUiBackend>();
    request.viewport = SagaUI::UiViewport{640, 360, 1.0f};
    request.contextName = "RuntimeUiBootstrapperTest";
    request.contentRoot = std::move(contentRoot);
    return request;
}

} // namespace RuntimeUiBootstrapperTestsSupport
