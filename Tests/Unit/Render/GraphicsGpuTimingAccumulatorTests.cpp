// SPDX-License-Identifier: MPL-2.0
/// @file GraphicsGpuTimingAccumulatorTests.cpp
/// @brief How finished GPU frames become the half-second timing report.

#include "SagaEngine/Graphics/Frame/GpuTimingAccumulator.h"

#include <gtest/gtest.h>

#include <chrono>

namespace
{

namespace Private = SagaEngine::Graphics::Private;
using Clock = Private::GpuTimingAccumulator::Clock;
using std::chrono::milliseconds;

/// A frame on a 1 MHz clock: one tick is one microsecond.
Private::GpuTimedFrame Frame(std::uint64_t frameTicks)
{
    Private::GpuTimedFrame frame;
    frame.beginTicks = 1000u;
    frame.endTicks = 1000u + frameTicks;
    frame.ticksPerSecond = 1'000'000u;
    return frame;
}

} // namespace

TEST(GraphicsGpuTimingAccumulator, TicksBecomeMilliseconds)
{
    EXPECT_DOUBLE_EQ(Private::GpuTicksToMilliseconds(0u, 2'000u, 1'000'000u), 2.0);
    EXPECT_DOUBLE_EQ(Private::GpuTicksToMilliseconds(0u, 5u, 1'000u), 5.0);
    EXPECT_DOUBLE_EQ(Private::GpuTicksToMilliseconds(10u, 5u, 1'000u), 0.0);
    EXPECT_DOUBLE_EQ(Private::GpuTicksToMilliseconds(0u, 5u, 0u), 0.0);
}

TEST(GraphicsGpuTimingAccumulator, ReportsNothingUntilSupportedAndMeasured)
{
    Private::GpuTimingAccumulator timings;
    timings.AddFrame(Frame(1'000u), Clock::now());
    EXPECT_FALSE(timings.Report().supported);
    EXPECT_EQ(timings.Report().sampledFrames, 0u);

    timings.SetSupported(true);
    EXPECT_TRUE(timings.Report().supported);
    EXPECT_EQ(timings.Report().sampledFrames, 0u);
    EXPECT_TRUE(timings.Report().scopes.empty());
}

TEST(GraphicsGpuTimingAccumulator, FirstFrameShowsAtOnceThenAveragesPerWindow)
{
    Private::GpuTimingAccumulator timings(milliseconds(500));
    timings.SetSupported(true);
    const auto shadow = timings.InternName("Shadow");
    const auto opaque = timings.InternName("Opaque");
    const auto start = Clock::now();

    auto first = Frame(4'000u);
    first.scopes = {{shadow, 1000u, 2000u}, {opaque, 2000u, 4000u}};
    timings.AddFrame(first, start);
    ASSERT_EQ(timings.Report().sampledFrames, 1u);
    EXPECT_DOUBLE_EQ(timings.Report().frameMilliseconds, 4.0);
    ASSERT_EQ(timings.Report().scopes.size(), 2u);
    EXPECT_EQ(timings.Report().scopes[0].name, "Shadow");
    EXPECT_DOUBLE_EQ(timings.Report().scopes[0].milliseconds, 1.0);
    EXPECT_EQ(timings.Report().scopes[1].name, "Opaque");
    EXPECT_DOUBLE_EQ(timings.Report().scopes[1].milliseconds, 2.0);

    // Inside the window nothing changes on screen.
    auto second = Frame(2'000u);
    second.scopes = {{opaque, 1000u, 2000u}};
    timings.AddFrame(second, start + milliseconds(100));
    EXPECT_EQ(timings.Report().sampledFrames, 1u);
    EXPECT_DOUBLE_EQ(timings.Report().frameMilliseconds, 4.0);

    // When it closes, the two frames since the last report are averaged;
    // a frame without a scope counts as zero for it.
    auto third = Frame(6'000u);
    third.scopes = {{opaque, 1000u, 4000u}};
    timings.AddFrame(third, start + milliseconds(600));
    ASSERT_EQ(timings.Report().sampledFrames, 2u);
    EXPECT_DOUBLE_EQ(timings.Report().frameMilliseconds, 4.0);
    ASSERT_EQ(timings.Report().scopes.size(), 1u);
    EXPECT_EQ(timings.Report().scopes[0].name, "Opaque");
    EXPECT_DOUBLE_EQ(timings.Report().scopes[0].milliseconds, 2.0);
}

TEST(GraphicsGpuTimingAccumulator, AScopeUsedTwiceInAFrameIsSummed)
{
    Private::GpuTimingAccumulator timings;
    timings.SetSupported(true);
    const auto opaque = timings.InternName("Opaque");
    EXPECT_EQ(timings.InternName("Opaque"), opaque);
    EXPECT_EQ(timings.Name(opaque), "Opaque");
    EXPECT_TRUE(timings.Name(42u).empty());

    auto frame = Frame(5'000u);
    frame.scopes = {{opaque, 1000u, 2000u}, {opaque, 3000u, 5000u}};
    timings.AddFrame(frame, Clock::now());
    ASSERT_EQ(timings.Report().scopes.size(), 1u);
    EXPECT_DOUBLE_EQ(timings.Report().scopes[0].milliseconds, 3.0);
}

TEST(GraphicsGpuTimingAccumulator, ResetForgetsFramesButKeepsSupport)
{
    Private::GpuTimingAccumulator timings;
    timings.SetSupported(true);
    timings.AddFrame(Frame(1'000u), Clock::now());
    ASSERT_EQ(timings.Report().sampledFrames, 1u);

    timings.Reset();
    EXPECT_TRUE(timings.Report().supported);
    EXPECT_EQ(timings.Report().sampledFrames, 0u);
    EXPECT_DOUBLE_EQ(timings.Report().frameMilliseconds, 0.0);

    timings.AddFrame(Frame(3'000u), Clock::now());
    EXPECT_EQ(timings.Report().sampledFrames, 1u);
    EXPECT_DOUBLE_EQ(timings.Report().frameMilliseconds, 3.0);
}
