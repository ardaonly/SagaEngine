// SPDX-License-Identifier: MPL-2.0
/// @file GraphicsGpuTiming.h
/// @brief GPU timing report a graphics backend hands to its callers.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace SagaEngine::Graphics
{

/// GPU time of one named timing scope.
struct GraphicsGpuScopeTiming
{
    std::string name;
    /// Average per frame over the report window. A frame without the scope
    /// counts as zero.
    double milliseconds = 0.0;
};

/// Where the GPU spent its time, averaged over about half a second. The
/// numbers trail the CPU by a few frames: a frame is read only after the GPU
/// has finished it, and the backend never waits for that.
struct GraphicsGpuTimingReport
{
    /// False when the device cannot write GPU timestamps. Everything else is
    /// then empty.
    bool supported = false;
    /// Frames averaged into this report; 0 until the first frame is read.
    std::uint32_t sampledFrames = 0;
    /// Whole frame, from BeginFrame to EndFrame.
    double frameMilliseconds = 0.0;
    /// Scopes in the order they first ran. A name used several times in a
    /// frame is summed.
    std::vector<GraphicsGpuScopeTiming> scopes;
};

} // namespace SagaEngine::Graphics
