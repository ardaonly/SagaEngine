// SPDX-License-Identifier: MPL-2.0
/// @file FragmentAssemblerTests.cpp
/// @brief Reassembly of oversize messages under real network conditions:
///        fragments that arrive out of order, twice, never, or forged.

#include "SagaEngine/Networking/FragmentAssembler.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <numeric>
#include <random>
#include <vector>

namespace
{

using SagaEngine::Networking::Fragment;
using SagaEngine::Networking::FragmentAssembler;
using SagaEngine::Networking::FragmentHeader;
using SagaEngine::Networking::kFragmentHeaderSize;
using Result = FragmentAssembler::FeedResult;

std::vector<std::uint8_t> MakePayload(std::size_t size, std::uint32_t seed = 7)
{
    std::vector<std::uint8_t> payload(size);
    std::mt19937 rng(seed);
    for (auto& byte : payload)
        byte = static_cast<std::uint8_t>(rng());
    return payload;
}

std::vector<Fragment> Split(std::uint32_t id, const std::vector<std::uint8_t>& payload,
                            std::size_t maxBody)
{
    return FragmentAssembler::Fragmentize(id, payload.data(), payload.size(), maxBody);
}

Result Feed(FragmentAssembler& assembler, const Fragment& fragment, std::uint64_t nowMs,
            std::vector<std::uint8_t>& out)
{
    return assembler.Feed(fragment.data.data(), fragment.data.size(), nowMs, out);
}

std::vector<std::uint8_t> MakeRaw(std::uint32_t id, std::uint16_t index, std::uint16_t count,
                                  std::uint32_t totalSize, std::size_t bodySize)
{
    FragmentHeader header{id, index, count, totalSize};
    std::vector<std::uint8_t> raw(kFragmentHeaderSize + bodySize, 0xAB);
    std::memcpy(raw.data(), &header, kFragmentHeaderSize);
    return raw;
}

} // namespace

TEST(FragmentAssemblerTests, InOrderFragmentsRebuildThePayload)
{
    const auto payload = MakePayload(4096);
    const auto fragments = Split(1, payload, 1024);
    ASSERT_EQ(fragments.size(), 4u);

    FragmentAssembler assembler;
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i + 1 < fragments.size(); ++i)
        EXPECT_EQ(Feed(assembler, fragments[i], 0, out), Result::Stored);
    EXPECT_EQ(Feed(assembler, fragments.back(), 0, out), Result::Complete);
    EXPECT_EQ(out, payload);
    EXPECT_EQ(assembler.ActiveAssemblyCount(), 0u);
}

// Payload sizes that are not a multiple of the fragment budget, as almost
// every real snapshot is. The receiver must recompute the same offsets the
// sender used.
TEST(FragmentAssemblerTests, UnevenPayloadSizesRoundTrip)
{
    for (const std::size_t size : {1u, 999u, 1000u, 1001u, 1399u, 4097u, 32768u, 65535u})
    {
        for (const std::size_t maxBody : {1u, 3u, 400u, 1024u, 1388u})
        {
            const auto payload = MakePayload(size, static_cast<std::uint32_t>(size + maxBody));
            const auto fragments = Split(42, payload, maxBody);
            if (fragments.empty())
                continue; // Over kMaxFragmentCount; the sender refuses it.
            for (const auto& fragment : fragments)
                ASSERT_LE(fragment.data.size() - kFragmentHeaderSize, maxBody);

            FragmentAssembler assembler;
            std::vector<std::uint8_t> out;
            Result last = Result::Invalid;
            for (const auto& fragment : fragments)
                last = Feed(assembler, fragment, 0, out);
            ASSERT_EQ(last, Result::Complete) << "size=" << size << " maxBody=" << maxBody;
            ASSERT_EQ(out, payload) << "size=" << size << " maxBody=" << maxBody;
        }
    }
}

TEST(FragmentAssemblerTests, ShuffledArrivalOrderRebuildsThePayload)
{
    const auto payload = MakePayload(20000);
    auto fragments = Split(9, payload, 1388);
    std::mt19937 rng(1234);
    for (int round = 0; round < 50; ++round)
    {
        std::shuffle(fragments.begin(), fragments.end(), rng);
        FragmentAssembler assembler;
        std::vector<std::uint8_t> out;
        Result last = Result::Invalid;
        for (const auto& fragment : fragments)
            last = Feed(assembler, fragment, 0, out);
        ASSERT_EQ(last, Result::Complete);
        ASSERT_EQ(out, payload);
    }
}

TEST(FragmentAssemblerTests, DuplicatedFragmentsAreIgnored)
{
    const auto payload = MakePayload(3000);
    const auto fragments = Split(5, payload, 1000);
    FragmentAssembler assembler;
    std::vector<std::uint8_t> out;

    EXPECT_EQ(Feed(assembler, fragments[0], 0, out), Result::Stored);
    EXPECT_EQ(Feed(assembler, fragments[0], 1, out), Result::Duplicate);
    EXPECT_EQ(Feed(assembler, fragments[1], 2, out), Result::Stored);
    EXPECT_EQ(Feed(assembler, fragments[1], 3, out), Result::Duplicate);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(Feed(assembler, fragments[2], 4, out), Result::Complete);
    EXPECT_EQ(out, payload);
}

TEST(FragmentAssemblerTests, InterleavedMessagesStaySeparate)
{
    const auto first = MakePayload(5000, 1);
    const auto second = MakePayload(5000, 2);
    const auto a = Split(100, first, 1388);
    const auto b = Split(101, second, 1388);
    ASSERT_EQ(a.size(), b.size());

    FragmentAssembler assembler;
    std::vector<std::uint8_t> outA;
    std::vector<std::uint8_t> outB;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        const Result ra = Feed(assembler, a[i], 0, outA);
        const Result rb = Feed(assembler, b[a.size() - 1 - i], 0, outB);
        if (i + 1 < a.size())
        {
            EXPECT_EQ(ra, Result::Stored);
            EXPECT_EQ(rb, Result::Stored);
        }
    }
    EXPECT_EQ(outA, first);
    EXPECT_EQ(outB, second);
}

TEST(FragmentAssemblerTests, LostFragmentNeverCompletesAndExpires)
{
    const auto payload = MakePayload(3000);
    const auto fragments = Split(77, payload, 1000);
    FragmentAssembler assembler;
    std::vector<std::uint8_t> out;

    EXPECT_EQ(Feed(assembler, fragments[0], 100, out), Result::Stored);
    EXPECT_EQ(Feed(assembler, fragments[2], 200, out), Result::Stored);
    EXPECT_EQ(assembler.ActiveAssemblyCount(), 1u);

    assembler.EvictExpired(200 + FragmentAssembler::kAssemblyTimeoutMs - 1);
    EXPECT_EQ(assembler.ActiveAssemblyCount(), 1u);
    assembler.EvictExpired(200 + FragmentAssembler::kAssemblyTimeoutMs);
    EXPECT_EQ(assembler.ActiveAssemblyCount(), 0u);

    // The late fragment starts a fresh, incomplete assembly instead of
    // completing a message with a hole in it.
    EXPECT_EQ(Feed(assembler, fragments[1], 10000, out), Result::Stored);
    EXPECT_TRUE(out.empty());
}

TEST(FragmentAssemblerTests, ForgedHeadersAreRejected)
{
    FragmentAssembler assembler;
    std::vector<std::uint8_t> out;
    const auto feedRaw = [&](const std::vector<std::uint8_t>& raw) {
        return assembler.Feed(raw.data(), raw.size(), 0, out);
    };

    EXPECT_EQ(assembler.Feed(nullptr, 0, 0, out), Result::Invalid);
    EXPECT_EQ(feedRaw(std::vector<std::uint8_t>(kFragmentHeaderSize - 1)), Result::Invalid);
    EXPECT_EQ(feedRaw(MakeRaw(1, 0, 0, 10, 10)), Result::Invalid);           // zero fragments
    EXPECT_EQ(feedRaw(MakeRaw(1, 3, 3, 30, 10)), Result::Invalid);           // index past count
    EXPECT_EQ(feedRaw(MakeRaw(1, 0, 1, 0, 0)), Result::Invalid);             // empty message
    EXPECT_EQ(feedRaw(MakeRaw(1, 0, 2, FragmentAssembler::kMaxAssembledSize + 1, 10)),
              Result::Invalid);                                               // over size cap
    EXPECT_EQ(feedRaw(MakeRaw(1, 0, static_cast<std::uint16_t>(
                                        FragmentAssembler::kMaxFragmentCount + 1),
                              1000, 1)),
              Result::Invalid);                                               // too many fragments
    EXPECT_EQ(feedRaw(MakeRaw(1, 0, 2, 20, 9)), Result::Invalid);            // body shorter than claimed
    EXPECT_EQ(feedRaw(MakeRaw(1, 0, 2, 20, 11)), Result::Invalid);           // body longer than claimed
    EXPECT_TRUE(out.empty());
}

TEST(FragmentAssemblerTests, ShapeChangeMidMessageDropsTheAssembly)
{
    FragmentAssembler assembler;
    std::vector<std::uint8_t> out;
    const auto first = MakeRaw(8, 0, 2, 20, 10);
    ASSERT_EQ(assembler.Feed(first.data(), first.size(), 0, out), Result::Stored);

    const auto liar = MakeRaw(8, 1, 3, 30, 10);
    EXPECT_EQ(assembler.Feed(liar.data(), liar.size(), 0, out), Result::Invalid);
    EXPECT_EQ(assembler.ActiveAssemblyCount(), 0u);
}

// A peer that opens many messages and never finishes them must not grow
// memory without bound (the classic fragment-flood denial of service).
TEST(FragmentAssemblerTests, FragmentFloodIsCappedAndRecoversAfterTimeout)
{
    FragmentAssembler assembler;
    std::vector<std::uint8_t> out;
    for (std::uint32_t id = 0; id < FragmentAssembler::kMaxConcurrentAssemblies; ++id)
    {
        const auto raw = MakeRaw(id, 0, 2, 20, 10);
        ASSERT_EQ(assembler.Feed(raw.data(), raw.size(), 0, out), Result::Stored);
    }
    const auto overflow = MakeRaw(9999, 0, 2, 20, 10);
    EXPECT_EQ(assembler.Feed(overflow.data(), overflow.size(), 0, out), Result::Invalid);
    EXPECT_EQ(assembler.ActiveAssemblyCount(), FragmentAssembler::kMaxConcurrentAssemblies);

    // Once the stalled slots age out, honest traffic gets through again.
    EXPECT_EQ(assembler.Feed(overflow.data(), overflow.size(),
                             FragmentAssembler::kAssemblyTimeoutMs, out),
              Result::Stored);
    EXPECT_EQ(assembler.ActiveAssemblyCount(), 1u);
}

TEST(FragmentAssemblerTests, SenderRefusesWhatTheReceiverWouldReject)
{
    const auto payload = MakePayload(FragmentAssembler::kMaxFragmentCount * 10 + 1);
    EXPECT_TRUE(Split(1, payload, 10).empty());
    EXPECT_TRUE(FragmentAssembler::Fragmentize(1, nullptr, 10, 10).empty());
    EXPECT_TRUE(FragmentAssembler::Fragmentize(1, payload.data(), 0, 10).empty());
    EXPECT_TRUE(FragmentAssembler::Fragmentize(1, payload.data(), 10, 0).empty());
}

// Random bytes, truncations and bit flips of real fragments: the assembler
// may reject them but must never crash or hand back a wrong payload.
TEST(FragmentAssemblerTests, RandomInputNeverCompletesWithWrongBytes)
{
    const auto payload = MakePayload(6000);
    const auto fragments = Split(321, payload, 1388);
    std::mt19937 rng(0xF4A6u);
    std::uniform_int_distribution<int> byte(0, 255);

    FragmentAssembler assembler;
    std::uint64_t now = 0;
    for (int iteration = 0; iteration < 20000; ++iteration)
    {
        std::vector<std::uint8_t> frame = fragments[static_cast<std::size_t>(iteration) % fragments.size()].data;
        switch (iteration % 3)
        {
            case 0:
                for (int flips = 0; flips < 2; ++flips)
                    frame[static_cast<std::size_t>(rng()) % frame.size()] =
                        static_cast<std::uint8_t>(byte(rng));
                break;
            case 1:
                frame.resize(static_cast<std::size_t>(rng()) % (frame.size() + 1));
                break;
            default:
                frame.resize(static_cast<std::size_t>(rng()) % 64);
                for (auto& value : frame)
                    value = static_cast<std::uint8_t>(byte(rng));
                break;
        }
        std::vector<std::uint8_t> out;
        const Result result = assembler.Feed(frame.empty() ? nullptr : frame.data(),
                                             frame.size(), now, out);
        if (result == Result::Complete)
        {
            FragmentHeader header{};
            std::memcpy(&header, frame.data(), kFragmentHeaderSize);
            ASSERT_EQ(out.size(), +header.totalSize);
        }
        ASSERT_LE(assembler.ActiveAssemblyCount(), FragmentAssembler::kMaxConcurrentAssemblies);
        now += 1;
    }
}
