// SPDX-License-Identifier: MPL-2.0
/// @file DiligentGraphicsRuntimeTests.cpp
/// @brief Private Diligent runtime frame and upload tests.

#include "SagaEngine/Graphics/Backends/Diligent/Runtime/DiligentGraphicsRuntime.h"

#include <gtest/gtest.h>

namespace
{

namespace Runtime = SagaEngine::Graphics::Backends::Diligent::Runtime;

} // namespace

TEST(DiligentGraphicsRuntime, BeginFrameRequiresInitializedNativeRuntime)
{
    Runtime::DiligentGraphicsRuntime runtime(2u);

    auto frame0 = runtime.BeginFrame(0u);

    EXPECT_FALSE(frame0.token.IsValid());
    EXPECT_EQ(frame0.token.frameIndex, 0u);
    EXPECT_EQ(frame0.token.submissionSerial, 0u);
}

TEST(DiligentGraphicsRuntime, UploadArenaAlignsSlicesAndAllocatesSecondaryChunks)
{
    Runtime::DiligentFrameUploadArena arena(1u, 64u, 64u, 16u);
    Runtime::FrameToken token{};
    token.frameSlot = 0u;
    token.frameSlotGeneration = 1u;
    token.submissionSerial = 1u;
    arena.BeginFrame(token);

    const auto first = arena.AllocateUniform(12u);
    const auto second = arena.AllocateUniform(12u);
    const auto overflow = arena.AllocateUniform(80u);

    ASSERT_TRUE(first.IsValid());
    ASSERT_TRUE(second.IsValid());
    ASSERT_TRUE(overflow.IsValid());
    EXPECT_EQ(first.byteOffset % 16u, 0u);
    EXPECT_EQ(second.byteOffset % 16u, 0u);
    EXPECT_EQ(overflow.byteOffset % 16u, 0u);
    EXPECT_EQ(overflow.chunkIndex, 1u);

    const auto diagnostics = arena.Diagnostics();
    EXPECT_EQ(diagnostics.uniformOverflowCount, 1u);
    EXPECT_EQ(diagnostics.secondaryChunkCount, 1u);
    EXPECT_EQ(diagnostics.largestUniformAllocation, 80u);
}

