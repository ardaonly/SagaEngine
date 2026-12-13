// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Replication/WorldSnapshotWire.h"

namespace SagaEngine::Replication {

std::uint32_t ComputeCRC32(const std::uint8_t* data, std::size_t size) noexcept
{
    static constexpr std::uint32_t kCrcTable[16] = {
        0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC,
        0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
        0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C,
        0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C,
    };

    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < size; ++i)
    {
        crc ^= static_cast<std::uint32_t>(data[i]);
        crc = (crc >> 4) ^ kCrcTable[crc & 0xF];
        crc = (crc >> 4) ^ kCrcTable[crc & 0xF];
    }
    return crc ^ 0xFFFFFFFFu;
}

} // namespace SagaEngine::Replication
