// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <cstddef>
#include <memory>
#include <span>

namespace SagaEngine::Audio
{
/// Mono input at the mixer's sample rate. The owner must obtain permission
/// before opening a device. Destroying it stops capture and joins the callback.
class Microphone
{
public:
    static constexpr unsigned SampleRate = 48000;
    static constexpr unsigned QueueFrames = SampleRate / 2;
    [[nodiscard]] static std::unique_ptr<Microphone> Open();
    virtual ~Microphone() = default;
    [[nodiscard]] virtual bool Running() const = 0;
    /// Pull available samples on the game thread, without waiting for more.
    virtual std::size_t Read(std::span<float> samples) = 0;
};
} // namespace SagaEngine::Audio
