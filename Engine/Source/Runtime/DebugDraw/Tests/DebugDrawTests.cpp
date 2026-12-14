// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/DebugDraw/DebugDraw.h"
#include <gtest/gtest.h>
#include <limits>
#include <thread>

namespace SagaEngine::DebugDraw
{
TEST(DebugDraw, OwnsSnapshotsAcrossFramesAndRecorderDestruction)
{
    Snapshot first;
    {
        Recorder draw;
        EXPECT_FALSE(draw.BeginFrame(-1));
        ASSERT_TRUE(draw.BeginFrame(0));
        EXPECT_FALSE(draw.BeginFrame(.1f));
        EXPECT_TRUE(draw.Line2D({0,0},{10,20}));
        EXPECT_TRUE(draw.Sphere({},1,{.seconds = .5f}));
        first = draw.Seal();
        ASSERT_TRUE(first);
        EXPECT_FALSE(draw.Line({},{}));
        ASSERT_TRUE(draw.BeginFrame(.25f));
        const auto second = draw.Seal();
        ASSERT_TRUE(second);
        EXPECT_EQ(second->commands.size(),1u);
        ASSERT_TRUE(draw.BeginFrame(.25f));
        EXPECT_FALSE(draw.Seal());
    }
    ASSERT_EQ(first->commands.size(),2u);
    EXPECT_FLOAT_EQ(first->commands.back().style.seconds,.5f);
}

TEST(DebugDraw, FiltersBeforeBudgetAndRejectsInvalidGeometry)
{
    Recorder draw(1);
    draw.SetMask(static_cast<std::uint32_t>(Category::General));
    ASSERT_TRUE(draw.BeginFrame(0));
    EXPECT_FALSE(draw.Line({}, {}, {.category=Category::Audio}));
    EXPECT_FALSE(draw.Line({std::numeric_limits<float>::infinity(),0,0},{}));
    EXPECT_FALSE(draw.Aabb({},{-1,1,1}));
    EXPECT_TRUE(draw.Ray({}, {2,0,0}, 5));
    EXPECT_FALSE(draw.Circle2D({},1));
    const auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->dropped,3u);
    ASSERT_EQ(frame->commands.size(),1u);
    EXPECT_EQ(frame->commands.front().b.x,5.f);
    draw.SetEnabled(false);
    EXPECT_FALSE(draw.BeginFrame(0));
}

TEST(DebugDraw, ConcurrentProducersShareOneBudget)
{
    Recorder draw(300);
    ASSERT_TRUE(draw.BeginFrame(0));
    const auto record = [&] {
        for (int i=0; i<200; ++i) draw.Line({}, {float(i),1,0});
    };
    std::thread worker(record);
    record();
    worker.join();
    const auto frame = draw.Seal();
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->commands.size(),300u);
    EXPECT_EQ(frame->dropped,100u);
}
} // namespace SagaEngine::DebugDraw
