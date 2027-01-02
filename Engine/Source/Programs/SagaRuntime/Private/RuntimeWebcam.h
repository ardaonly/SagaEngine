// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "RuntimeWebcamDevice.h"

#include <SagaEngine/Render/Backend/RenderBackendFactory.h>
#include <SagaEngine/Scripting/LowLevel/ISagaScriptHost.hpp>

#include <array>
#include <chrono>
#include <functional>

namespace SagaRuntimeApp
{
/// Session permission belongs to the player. Each scene must still request
/// capture, and each focus interval starts with a new motion baseline.
class RuntimeWebcam
{
public:
    using Clock = std::chrono::steady_clock;
    using Operation = SagaEngine::Scripting::ScriptGraphicsOperation;
    void SetInteractive(bool interactive);
    bool Command(Operation operation, const std::array<float, 4>& numbers, float& result);
    void Poll(bool focused, bool revoke, const std::function<bool()>& confirm,
              const std::function<std::unique_ptr<WebcamDevice>()>& open = WebcamDevice::Open,
              Clock::time_point now = Clock::now());
    void Reset();
    void Fail();
    [[nodiscard]] bool Active() const noexcept { return device_ != nullptr; }

private:
    friend class WebcamOverlay;
    void Suspend();
    void Measure();
    enum class Access { Ask, Allowed, Unavailable };
    Access access_ = Access::Ask;
    bool interactive_ = false, requested_ = false, ready_ = false;
    bool visible_ = false, mirrored_ = true;
    float x_ = 75, y_ = 5, width_ = 20;
    float brightness_ = 0, left_ = 0, right_ = 0;
    std::unique_ptr<WebcamDevice> device_;
    Clock::time_point lastFrame_{};
    WebcamFrame frame_;
    std::uint64_t serial_ = 0;
    std::vector<std::uint8_t> previous_;
};

/// Render resources belong to the window. The camera indicator is drawn
/// above the game's UI, even when a behavior hides the preview.
class WebcamOverlay
{
public:
    using Output = SagaEngine::Render::Backend::IRenderOverlaySubmission;
    bool Submit(Output& output, const RuntimeWebcam& webcam, float width, float height);
    void Release(Output& output);

private:
    SagaEngine::Render::Backend::RenderOverlayTextureHandle preview_{}, indicator_{};
    std::uint64_t serial_ = 0;
};
} // namespace SagaRuntimeApp
