// SPDX-License-Identifier: MPL-2.0
/// @file ZoneTestSocket.h
/// @brief Client frame helpers for local zone integration tests.

#pragma once

#include "SagaEngine/Networking/ServerPacketNormalizer.h"

#include <asio.hpp>
#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

namespace SagaEngine::ServerAuthority::Test {

inline std::vector<std::uint8_t> MakeFrame(Networking::PacketType packetType,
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

inline bool ReceiveFrame(asio::ip::tcp::socket& client, std::vector<uint8_t>& bytes,
                         std::chrono::steady_clock::time_point deadline)
{
    using namespace std::chrono_literals;
    using namespace SagaEngine::Networking;
    const auto read = [&](size_t offset, size_t length) {
        if (!length) return true;
        while (client.available() < length)
        {
            if (std::chrono::steady_clock::now() >= deadline) return false;
            std::this_thread::sleep_for(1ms);
        }
        return asio::read(client, asio::buffer(bytes.data() + offset, length)) == length;
    };
    bytes.resize(PACKET_HEADER_SIZE);
    if (!read(0, PACKET_HEADER_SIZE)) return false;
    constexpr auto field = offsetof(PacketHeader, payloadSize);
    const size_t size = (size_t(bytes[field]) << 8) | bytes[field + 1];
    if (size > MAX_PAYLOAD_SIZE) return false;
    bytes.resize(PACKET_HEADER_SIZE + size);
    return read(PACKET_HEADER_SIZE, size);
}

} // namespace SagaEngine::ServerAuthority::Test
