// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace SagaRuntimeApp
{
/// A bounded preview frame. Never passed to scripts or the network.
struct WebcamFrame
{
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> rgba;
    bool FromYuy2(std::span<const std::uint8_t> bytes, std::uint32_t columns,
                  std::uint32_t rows, std::uint32_t stride);
};

/// One local video input. Only the game window may arrange to open it,
/// after asking the player. No audio input is requested.
class WebcamDevice
{
public:
    enum class Status { Waiting, Frame, Lost };
    virtual ~WebcamDevice() = default;
    [[nodiscard]] static std::unique_ptr<WebcamDevice> Open();
    /// Never wait for the next frame on the render thread.
    virtual Status Read(WebcamFrame& out) = 0;
};
} // namespace SagaRuntimeApp
