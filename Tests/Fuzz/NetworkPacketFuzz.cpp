// SPDX-License-Identifier: MPL-2.0
// Network packets arrive from any client: decoding must never crash.
#include "SagaEngine/Networking/Packet.h"

#include <cstddef>
#include <cstdint>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    SagaEngine::Networking::Packet packet;
    (void)SagaEngine::Networking::Packet::Deserialize(data, size, packet);
    return 0;
}
