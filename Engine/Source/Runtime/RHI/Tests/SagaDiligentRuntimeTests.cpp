// SPDX-License-Identifier: MPL-2.0
/// @file DiligentGraphicsRuntimeTests.cpp
/// @brief Private Diligent runtime frame and constant upload tests.

#include "SagaEngine/Graphics/Backends/Diligent/Runtime/DiligentGraphicsRuntime.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace
{

namespace Runtime = SagaEngine::Graphics::Backends::Diligent::Runtime;

[[nodiscard]] std::vector<std::byte> Bytes(std::uint64_t size)
{
    return std::vector<std::byte>(static_cast<std::size_t>(size), std::byte{0x5A});
}

} // namespace

TEST(DiligentGraphicsRuntime, BeginFrameRequiresInitializedNativeRuntime)
{
    Runtime::DiligentGraphicsRuntime runtime(2u);

    auto frame0 = runtime.BeginFrame(0u);

    EXPECT_FALSE(frame0.token.IsValid());
    EXPECT_EQ(frame0.token.frameIndex, 0u);
    EXPECT_EQ(frame0.token.submissionSerial, 0u);
}

TEST(DiligentConstantUploadRing, AlignsSlicesToTheDeviceAlignment)
{
    Runtime::DiligentConstantUploadRing ring;
    ring.Configure(1u, 256u);
    ring.BeginFrame(0u);

    const auto first = ring.Allocate(Bytes(16u));
    const auto second = ring.Allocate(Bytes(48u));

    ASSERT_TRUE(first.IsValid());
    ASSERT_TRUE(second.IsValid());
    EXPECT_EQ(first.chunk, 0u);
    EXPECT_EQ(first.byteOffset, 0u);
    EXPECT_EQ(first.byteSize, 16u);
    EXPECT_EQ(second.byteOffset, 256u);
    EXPECT_EQ(second.byteSize, 48u);
    EXPECT_EQ(ring.Diagnostics().frameBytes, 64u);
}

TEST(DiligentConstantUploadRing, KeepsAtLeastSixteenByteAlignment)
{
    Runtime::DiligentConstantUploadRing ring;
    ring.Configure(1u, 4u);
    ring.BeginFrame(0u);

    EXPECT_EQ(ring.Alignment(), 16u);
    (void)ring.Allocate(Bytes(16u));
    EXPECT_EQ(ring.Allocate(Bytes(16u)).byteOffset, 16u);
}

TEST(DiligentConstantUploadRing, RejectsEmptyAndOversizedSlices)
{
    Runtime::DiligentConstantUploadRing ring;
    ring.Configure(1u, 256u);
    ring.BeginFrame(0u);

    EXPECT_FALSE(ring.Allocate({}).IsValid());
    EXPECT_FALSE(
        ring.Allocate(Bytes(Runtime::DiligentConstantUploadRing::kChunkBytes + 1u))
            .IsValid());
}

TEST(DiligentConstantUploadRing, OpensTheNextChunkWhenOneIsFull)
{
    Runtime::DiligentConstantUploadRing ring;
    ring.Configure(1u, 256u);
    ring.BeginFrame(0u);
    const auto block = Bytes(4096u);
    constexpr auto perChunk =
        Runtime::DiligentConstantUploadRing::kChunkBytes / 4096u;

    for (std::uint64_t i = 0; i < perChunk; ++i)
    {
        ASSERT_EQ(ring.Allocate(block).chunk, 0u);
    }
    const auto spilled = ring.Allocate(block);

    ASSERT_TRUE(spilled.IsValid());
    EXPECT_EQ(spilled.chunk, 1u);
    EXPECT_EQ(spilled.byteOffset, 0u);
    EXPECT_EQ(ring.Diagnostics().secondaryChunkCount, 1u);
    EXPECT_EQ(ring.Diagnostics().overflowCount, 0u);
}

TEST(DiligentConstantUploadRing, RefusesSlicesPastTheLastChunk)
{
    Runtime::DiligentConstantUploadRing ring;
    ring.Configure(1u, 256u);
    ring.BeginFrame(0u);
    const auto block = Bytes(4096u);
    constexpr auto total = Runtime::DiligentConstantUploadRing::kChunkBytes *
                           Runtime::DiligentConstantUploadRing::kMaxChunks / 4096u;

    for (std::uint64_t i = 0; i < total; ++i)
    {
        ASSERT_TRUE(ring.Allocate(block).IsValid()) << i;
    }

    EXPECT_FALSE(ring.Allocate(block).IsValid());
    EXPECT_EQ(ring.Diagnostics().overflowCount, 1u);
    EXPECT_EQ(
        ring.Diagnostics().secondaryChunkCount,
        Runtime::DiligentConstantUploadRing::kMaxChunks - 1u);
}

TEST(DiligentConstantUploadRing, BeginFrameStartsTheSlotOver)
{
    Runtime::DiligentConstantUploadRing ring;
    ring.Configure(2u, 256u);
    ring.BeginFrame(0u);
    (void)ring.Allocate(Bytes(64u));
    (void)ring.Allocate(Bytes(64u));

    ring.BeginFrame(1u);
    EXPECT_EQ(ring.Diagnostics().frameBytes, 0u);
    EXPECT_EQ(ring.Allocate(Bytes(64u)).byteOffset, 0u);

    ring.BeginFrame(0u);
    EXPECT_EQ(ring.Allocate(Bytes(64u)).byteOffset, 0u);
    EXPECT_EQ(ring.Diagnostics().peakFrameBytes, 128u);
}

TEST(DiligentConstantUploadRing, RewindForgetsSlicesOfAFailedSubmit)
{
    Runtime::DiligentConstantUploadRing ring;
    ring.Configure(1u, 256u);
    ring.BeginFrame(0u);
    (void)ring.Allocate(Bytes(64u));
    const auto mark = ring.Position();

    (void)ring.Allocate(Bytes(64u));
    (void)ring.Allocate(Bytes(64u));
    ring.Rewind(mark);

    EXPECT_EQ(ring.Allocate(Bytes(64u)).byteOffset, 256u);
    EXPECT_EQ(ring.Diagnostics().frameBytes, 128u);
}

TEST(DiligentConstantUploadRing, HasNoBuffersBeforeUpload)
{
    Runtime::DiligentConstantUploadRing ring;
    ring.Configure(1u, 256u);
    ring.BeginFrame(0u);
    (void)ring.Allocate(Bytes(64u));

    EXPECT_EQ(ring.Buffer(0u), nullptr);
    EXPECT_EQ(ring.Buffer(7u), nullptr);
}
