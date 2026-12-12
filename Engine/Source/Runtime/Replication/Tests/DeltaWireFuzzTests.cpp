// SPDX-License-Identifier: MPL-2.0
/// @file DeltaWireFuzzTests.cpp
/// @brief Hostile-input tests for the delta snapshot decoder.
///
/// The decoder reads bytes straight off the network, so a server bug or a
/// malicious peer can hand it anything. Following the approach of OSS-Fuzz
/// style harnesses, these tests feed it every truncation and every single-byte
/// mutation of a valid snapshot plus seeded random noise, and check that it
/// either rejects the input or returns records that stay inside the buffer.

#include "SagaEngine/Client/Replication/DeltaSnapshotWire.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <vector>

namespace
{

using namespace SagaEngine::Client::Replication;

class WireWriter
{
public:
    void U16(std::uint16_t v) { Bytes(v, 2); }
    void U32(std::uint32_t v) { Bytes(v, 4); }
    void U64(std::uint64_t v) { Bytes(v, 8); }
    void Raw(const std::vector<std::uint8_t>& bytes) { m_Data.insert(m_Data.end(), bytes.begin(), bytes.end()); }
    std::vector<std::uint8_t>& Data() { return m_Data; }

private:
    void Bytes(std::uint64_t v, int count)
    {
        for (int i = 0; i < count; ++i)
            m_Data.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    }
    std::vector<std::uint8_t> m_Data;
};

struct TestComponent
{
    std::uint16_t typeId;
    std::vector<std::uint8_t> bytes;
};

struct TestEntity
{
    std::uint32_t id;
    bool tombstone = false;
    std::vector<TestComponent> components;
};

/// Encodes the wire format documented in DeltaSnapshotWire.h.
std::vector<std::uint8_t> Encode(const std::vector<TestEntity>& entities)
{
    WireWriter payload;
    for (const auto& entity : entities)
    {
        payload.U32(entity.id);
        if (entity.tombstone)
        {
            payload.U16(kWireTombstoneMarker);
            continue;
        }
        payload.U16(static_cast<std::uint16_t>(entity.components.size()));
        for (const auto& component : entity.components)
        {
            payload.U16(component.typeId);
            payload.U16(static_cast<std::uint16_t>(component.bytes.size()));
            payload.Raw(component.bytes);
        }
    }

    WireWriter packet;
    packet.U32(kDeltaWireVersion);
    packet.U64(120); // server tick
    packet.U64(7);   // sequence
    packet.U64(119); // ack sequence (baseline)
    packet.U32(static_cast<std::uint32_t>(entities.size()));
    packet.U32(static_cast<std::uint32_t>(payload.Data().size()));
    packet.Raw(payload.Data());
    return packet.Data();
}

std::vector<TestEntity> SampleEntities()
{
    return {
        {10, false, {{1, {1, 2, 3, 4}}, {2, std::vector<std::uint8_t>(12, 0x5A)}}},
        {11, true, {}},
        {12, false, {{3, {}}, {1, {9, 9, 9, 9}}}},
        {13, false, {{7, std::vector<std::uint8_t>(40, 0x11)}}},
    };
}

/// Whatever the decoder accepted must point inside its own payload copy.
void ExpectRecordsInBounds(const DeltaDecodeResult& result)
{
    if (!result.success)
        return;
    const auto* begin = result.decoded.payload.data();
    const auto* end = begin + result.decoded.payload.size();
    ASSERT_EQ(result.decoded.entities.size(), result.decoded.entityCount);
    for (const auto& entity : result.decoded.entities)
    {
        ASSERT_LE(entity.components.size(), kMaxComponentsPerEntity);
        for (const auto& component : entity.components)
        {
            if (component.dataLen == 0)
                continue;
            ASSERT_GE(component.data, begin);
            ASSERT_LE(component.data + component.dataLen, end);
        }
    }
}

} // namespace

TEST(DeltaWireFuzzTests, ValidSnapshotRoundTrips)
{
    const auto bytes = Encode(SampleEntities());
    const auto result = DecodeDeltaWire(bytes.data(), bytes.size());
    ASSERT_TRUE(result.success) << result.error;
    EXPECT_EQ(result.decoded.serverTick, 120u);
    EXPECT_EQ(result.decoded.baselineTick, 119u);
    ASSERT_EQ(result.decoded.entities.size(), 4u);
    EXPECT_TRUE(result.decoded.entities[1].isTombstone);
    const auto& first = result.decoded.entities[0];
    ASSERT_EQ(first.components.size(), 2u);
    EXPECT_EQ(first.components[0].typeId, 1u);
    ASSERT_EQ(first.components[0].dataLen, 4u);
    EXPECT_EQ(first.components[0].data[3], 4u);
    ExpectRecordsInBounds(result);
}

TEST(DeltaWireFuzzTests, UnknownComponentTypesAreSkipped)
{
    const auto bytes = Encode(SampleEntities());
    const auto result = DecodeDeltaWire(bytes.data(), bytes.size(), /*maxTypeId*/ 2);
    ASSERT_TRUE(result.success) << result.error;
    EXPECT_EQ(result.decoded.entities[3].components.size(), 0u); // typeId 7 dropped
    EXPECT_EQ(result.decoded.entities[2].components.size(), 1u); // typeId 3 dropped
}

TEST(DeltaWireFuzzTests, EveryTruncationIsRejected)
{
    const auto bytes = Encode(SampleEntities());
    for (std::size_t length = 0; length < bytes.size(); ++length)
    {
        const auto result = DecodeDeltaWire(length == 0 ? nullptr : bytes.data(), length);
        EXPECT_FALSE(result.success) << "accepted a packet cut to " << length << " bytes";
    }
}

TEST(DeltaWireFuzzTests, EverySingleByteMutationStaysInBounds)
{
    const auto original = Encode(SampleEntities());
    for (std::size_t position = 0; position < original.size(); ++position)
    {
        for (const std::uint8_t value : {std::uint8_t{0x00}, std::uint8_t{0x01}, std::uint8_t{0x7F},
                                          std::uint8_t{0x80}, std::uint8_t{0xFE}, std::uint8_t{0xFF}})
        {
            auto mutated = original;
            mutated[position] = value;
            SCOPED_TRACE(testing::Message() << "byte " << position << " = " << int(value));
            ExpectRecordsInBounds(DecodeDeltaWire(mutated.data(), mutated.size()));
        }
    }
}

TEST(DeltaWireFuzzTests, ForgedCountsAreRejected)
{
    auto bytes = Encode(SampleEntities());
    auto withEntityCount = [&](std::uint32_t count) {
        auto copy = bytes;
        for (int i = 0; i < 4; ++i)
            copy[28 + i] = static_cast<std::uint8_t>(count >> (8 * i));
        return copy;
    };
    for (const std::uint32_t count : {0u, 3u, 5u, kMaxDeltaEntities, kMaxDeltaEntities + 1, 0xFFFFFFFFu})
    {
        const auto forged = withEntityCount(count);
        EXPECT_FALSE(DecodeDeltaWire(forged.data(), forged.size()).success) << "entityCount=" << count;
    }

    // A component that claims more bytes than the packet holds.
    WireWriter payload;
    payload.U32(1);
    payload.U16(1);
    payload.U16(1);
    payload.U16(0xFFFF);
    WireWriter packet;
    packet.U32(kDeltaWireVersion);
    packet.U64(1);
    packet.U64(1);
    packet.U64(0);
    packet.U32(1);
    packet.U32(static_cast<std::uint32_t>(payload.Data().size()));
    packet.Raw(payload.Data());
    EXPECT_FALSE(DecodeDeltaWire(packet.Data().data(), packet.Data().size()).success);
}

TEST(DeltaWireFuzzTests, RandomNoiseNeverEscapesTheBuffer)
{
    std::mt19937 rng(0xD317Au);
    const auto valid = Encode(SampleEntities());
    for (int iteration = 0; iteration < 20000; ++iteration)
    {
        std::vector<std::uint8_t> input;
        if (iteration % 2 == 0)
        {
            // Pure noise behind a valid version so it gets past the first check.
            input.resize(36 + rng() % 200);
            for (auto& byte : input)
                byte = static_cast<std::uint8_t>(rng());
            input[0] = static_cast<std::uint8_t>(kDeltaWireVersion);
            input[1] = input[2] = input[3] = 0;
        }
        else
        {
            // A valid snapshot with a few random bytes overwritten.
            input = valid;
            const int flips = 1 + static_cast<int>(rng() % 4);
            for (int i = 0; i < flips; ++i)
                input[rng() % input.size()] = static_cast<std::uint8_t>(rng());
        }
        ExpectRecordsInBounds(DecodeDeltaWire(input.data(), input.size()));
    }
}
