// SPDX-License-Identifier: MPL-2.0
/// @file GpuProfileTimeline.h
/// @brief Hands GPU time measured by a graphics backend to the profiler.

#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace SagaEngine::Core
{

/// One measured stretch of GPU work, in the GPU's own timestamp ticks.
struct GpuProfileSpan
{
    std::string_view name;
    std::uint64_t beginTicks = 0;
    std::uint64_t endTicks = 0;
};

/// One GPU queue as the profiler sees it. With Tracy each timeline is a GPU
/// row under the CPU threads; without Tracy every call does nothing.
///
/// Spans arrive after the GPU has finished them, a few frames late, so the
/// timeline must first learn how GPU ticks line up with the CPU clock:
/// Calibrate with a timestamp the GPU wrote just before the call.
class GpuProfileTimeline final
{
public:
    GpuProfileTimeline() = default;
    GpuProfileTimeline(const GpuProfileTimeline&) = delete;
    GpuProfileTimeline& operator=(const GpuProfileTimeline&) = delete;

    /// Ties `gpuTicks` to the current CPU time. `ticksPerSecond` is the rate
    /// of the GPU's timestamps and `name` labels the row. Later calls are
    /// ignored; one timeline keeps one calibration.
    void Calibrate(std::string_view name,
                   std::uint64_t gpuTicks,
                   std::uint64_t ticksPerSecond) noexcept;

    /// Sends finished spans. Spans before Calibrate are dropped.
    void Publish(std::span<const GpuProfileSpan> spans) noexcept;

    [[nodiscard]] bool IsCalibrated() const noexcept { return m_calibrated; }

private:
    std::uint8_t m_context = 0;
    std::uint16_t m_nextQuery = 0;
    bool m_calibrated = false;
};

} // namespace SagaEngine::Core
