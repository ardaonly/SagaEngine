// SPDX-License-Identifier: MPL-2.0
/// @file ServerPacketNormalizationTests.cpp
/// @brief Tests for ServerConnection frame normalization.

#include "SagaEngine/Networking/ServerPacketNormalizer.h"

#include <gtest/gtest.h>

#include <cstring>
#include <random>
#include <vector>

namespace
{

using SagaEngine::Networking::ClientId;
using SagaEngine::Networking::PacketType;
using SagaEngine::Networking::NormalizeServerPacketFrame;
using SagaEngine::Networking::ServerPacketNormalizationStatus;

std::vector<std::uint8_t> MakeFrame(PacketType packetType,
                                    const std::vector<std::uint8_t>& payload)
{
    std::vector<std::uint8_t> frame(
        SagaEngine::Networking::kServerPacketFrameHeaderSize + payload.size());

    const std::uint16_t magic =
        SagaEngine::Networking::kServerPacketFrameMagic;
    const std::uint32_t bodyLength =
        static_cast<std::uint32_t>(payload.size());

    std::memcpy(frame.data(), &magic, sizeof(magic));
    frame[2] = static_cast<std::uint8_t>(packetType);
    frame[3] = 0;
    std::memcpy(frame.data() + 4, &bodyLength, sizeof(bodyLength));
    if (!payload.empty())
    {
        std::memcpy(
            frame.data() + SagaEngine::Networking::kServerPacketFrameHeaderSize,
            payload.data(),
            payload.size());
    }
    return frame;
}

} // namespace

TEST(ServerPacketNormalizationTests, ValidInputCommandFrameNormalizesPayload)
{
    const ClientId clientId = 42;
    const std::vector<std::uint8_t> payload{0x10, 0x20, 0x30, 0x40};
    const auto frame = MakeFrame(PacketType::InputCommand, payload);

    const auto result =
        NormalizeServerPacketFrame(clientId, frame.data(), frame.size());

    ASSERT_TRUE(result.Succeeded());
    EXPECT_EQ(result.status, ServerPacketNormalizationStatus::Success);
    EXPECT_EQ(result.packet.clientId, clientId);
    EXPECT_EQ(result.packet.packetType, PacketType::InputCommand);
    ASSERT_EQ(result.packet.payloadSize, payload.size());
    EXPECT_EQ(result.packet.payload, frame.data() + 8);
    EXPECT_EQ(std::memcmp(result.packet.payload, payload.data(), payload.size()), 0);
}

TEST(ServerPacketNormalizationTests, ValidNonInputFrameStillNormalizes)
{
    const auto frame = MakeFrame(PacketType::KeepAlive, {0x01, 0x02});

    const auto result = NormalizeServerPacketFrame(7, frame.data(), frame.size());

    ASSERT_TRUE(result.Succeeded());
    EXPECT_EQ(result.packet.clientId, 7u);
    EXPECT_EQ(result.packet.packetType, PacketType::KeepAlive);
    EXPECT_EQ(result.packet.payloadSize, 2u);
}

TEST(ServerPacketNormalizationTests, ShortFrameRejects)
{
    const std::vector<std::uint8_t> frame(7, 0);

    const auto result = NormalizeServerPacketFrame(1, frame.data(), frame.size());

    EXPECT_FALSE(result.Succeeded());
    EXPECT_EQ(result.status, ServerPacketNormalizationStatus::ShortFrame);
}

TEST(ServerPacketNormalizationTests, NullDataRejects)
{
    const auto result = NormalizeServerPacketFrame(1, nullptr, 8);

    EXPECT_FALSE(result.Succeeded());
    EXPECT_EQ(result.status, ServerPacketNormalizationStatus::NullData);
}

TEST(ServerPacketNormalizationTests, BadMagicRejects)
{
    auto frame = MakeFrame(PacketType::InputCommand, {0x01});
    frame[0] ^= 0xFF;

    const auto result = NormalizeServerPacketFrame(1, frame.data(), frame.size());

    EXPECT_FALSE(result.Succeeded());
    EXPECT_EQ(result.status, ServerPacketNormalizationStatus::BadMagic);
}

TEST(ServerPacketNormalizationTests, DeclaredBodyLengthMismatchRejects)
{
    auto frame = MakeFrame(PacketType::InputCommand, {0x01, 0x02});
    const std::uint32_t wrongBodyLength = 7;
    std::memcpy(frame.data() + 4, &wrongBodyLength, sizeof(wrongBodyLength));

    const auto result = NormalizeServerPacketFrame(1, frame.data(), frame.size());

    EXPECT_FALSE(result.Succeeded());
    EXPECT_EQ(result.status,
              ServerPacketNormalizationStatus::BodyLengthMismatch);
}

TEST(ServerPacketNormalizationTests, OversizedBodyLengthRejects)
{
    auto frame = MakeFrame(PacketType::InputCommand, {});
    const std::uint32_t oversized =
        SagaEngine::Networking::kServerPacketFrameMaxBodyBytes + 1;
    std::memcpy(frame.data() + 4, &oversized, sizeof(oversized));

    const auto result = NormalizeServerPacketFrame(1, frame.data(), frame.size());

    EXPECT_FALSE(result.Succeeded());
    EXPECT_EQ(result.status, ServerPacketNormalizationStatus::BodyTooLarge);
}

TEST(ServerPacketNormalizationTests, InvalidPacketTypeRejects)
{
    auto frame = MakeFrame(PacketType::InputCommand, {0x01});
    frame[2] = 99;

    const auto result = NormalizeServerPacketFrame(1, frame.data(), frame.size());

    EXPECT_FALSE(result.Succeeded());
    EXPECT_EQ(result.status, ServerPacketNormalizationStatus::InvalidPacketType);
}

// Random-input robustness: tens of thousands of malformed frames (random
// bytes, truncations, flipped header fields) must never be accepted unless
// they are well formed, and an accepted payload must stay inside the frame.
TEST(ServerPacketNormalizationTests, RandomFramesNeverEscapeTheBuffer)
{
    std::mt19937 rng(0x5A6Au);
    std::uniform_int_distribution<int> byte(0, 255);
    std::uniform_int_distribution<int> sizePick(0, 96);

    const std::vector<std::uint8_t> payload{1, 2, 3, 4, 5, 6, 7, 8};
    const std::vector<std::uint8_t> valid =
        MakeFrame(PacketType::InputCommand, payload);
    ASSERT_TRUE(NormalizeServerPacketFrame(ClientId{1}, valid.data(),
                                           valid.size()).Succeeded());

    for (int iteration = 0; iteration < 20000; ++iteration)
    {
        std::vector<std::uint8_t> frame;
        switch (iteration % 3)
        {
            case 0: // pure noise
                frame.resize(static_cast<std::size_t>(sizePick(rng)));
                for (auto& value : frame) value = static_cast<std::uint8_t>(byte(rng));
                break;
            case 1: // a valid frame with a few random bytes flipped
                frame = valid;
                for (int flips = 0; flips < 3; ++flips)
                    frame[static_cast<std::size_t>(byte(rng)) % frame.size()] =
                        static_cast<std::uint8_t>(byte(rng));
                break;
            default: // a valid frame cut short or padded
                frame = valid;
                frame.resize(static_cast<std::size_t>(sizePick(rng)) % (valid.size() + 8));
                break;
        }

        const auto result = NormalizeServerPacketFrame(
            ClientId{7}, frame.empty() ? nullptr : frame.data(), frame.size());
        if (!result.Succeeded())
            continue;

        ASSERT_GE(frame.size(), SagaEngine::Networking::kServerPacketFrameHeaderSize);
        ASSERT_EQ(result.packet.clientId, ClientId{7});
        ASSERT_TRUE(SagaEngine::Networking::IsKnownServerPacketType(result.packet.packetType));
        ASSERT_EQ(result.packet.payloadSize,
                  frame.size() - SagaEngine::Networking::kServerPacketFrameHeaderSize);
        if (result.packet.payloadSize > 0)
        {
            ASSERT_GE(result.packet.payload, frame.data());
            ASSERT_LE(result.packet.payload + result.packet.payloadSize,
                      frame.data() + frame.size());
        }
    }
}
