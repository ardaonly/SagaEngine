// SPDX-License-Identifier: MPL-2.0
/// @file GpuTimingAccumulator.h
/// @brief Private averaging of finished GPU frames into a timing report.

#pragma once

#include "SagaEngine/Graphics/Backend/GraphicsBackend.h"

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEngine::Graphics::Private
{

/// One timing scope of a finished frame, in GPU timestamp ticks.
struct GpuTimedScope
{
    std::uint32_t nameId = 0;
    std::uint64_t beginTicks = 0;
    std::uint64_t endTicks = 0;
};

/// A frame the GPU has finished, read back from its timestamps.
struct GpuTimedFrame
{
    std::uint64_t beginTicks = 0;
    std::uint64_t endTicks = 0;
    std::uint64_t ticksPerSecond = 0;
    std::vector<GpuTimedScope> scopes;
};

/// Turns finished frames into a GraphicsGpuTimingReport. Frames are summed
/// over a window and the report is replaced with their average when the
/// window ends, so the numbers hold still long enough to read. The first
/// frame is reported at once, so a report is never empty for a whole window.
class GpuTimingAccumulator final
{
public:
    using Clock = std::chrono::steady_clock;

    explicit GpuTimingAccumulator(Clock::duration window = std::chrono::milliseconds(500));

    /// Stable id for a scope name; ids follow first use.
    [[nodiscard]] std::uint32_t InternName(std::string_view name);
    [[nodiscard]] std::string_view Name(std::uint32_t id) const noexcept;

    void SetSupported(bool supported) noexcept;
    void AddFrame(const GpuTimedFrame& frame, Clock::time_point now);
    /// Forgets the frames of the open window and the last report, but keeps
    /// the names and whether timing is supported.
    void Reset() noexcept;

    [[nodiscard]] const GraphicsGpuTimingReport& Report() const noexcept;

private:
    void Publish();

    Clock::duration m_window;
    std::vector<std::string> m_names;
    std::vector<double> m_scopeTotals;
    std::vector<bool> m_scopeSeen;
    double m_frameTotal = 0.0;
    std::uint32_t m_frames = 0;
    bool m_windowOpen = false;
    Clock::time_point m_windowStart{};
    GraphicsGpuTimingReport m_report{};
};

[[nodiscard]] double GpuTicksToMilliseconds(std::uint64_t beginTicks,
                                            std::uint64_t endTicks,
                                            std::uint64_t ticksPerSecond) noexcept;

} // namespace SagaEngine::Graphics::Private
