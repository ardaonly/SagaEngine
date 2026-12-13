// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaEngine/Input/Backends/IPlatformInputBackend.h>

namespace SagaEngine::Input { class InputManager; }

namespace SagaSandbox
{
/// Host-owned input for one active scenario. Only the host polls the platform.
struct SandboxInput
{
    std::unique_ptr<SagaEngine::Platform::IPlatformInputBackend> platform;
    SagaEngine::Input::RawInputFrame frame;
    bool mouseCaptured = false;
    bool keyboardCaptured = false;
    bool debugText = false;
    bool runtimeText = false;

    [[nodiscard]] bool InitializeGameplay(SagaEngine::Input::InputManager& manager) const;
    void Poll(std::uint32_t tick);
    void ConsumeGameplay(SagaEngine::Input::InputManager& manager);
};
} // namespace SagaSandbox
