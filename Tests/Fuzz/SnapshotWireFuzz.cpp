// SPDX-License-Identifier: MPL-2.0
// Clients decode world and delta snapshots sent by the server; a damaged or
// hostile packet must be rejected, not crash the game.
#include "SagaEngine/Client/Replication/DeltaSnapshotWire.h"
#include "SagaEngine/Client/Replication/WorldSnapshotWire.h"
#include "SagaEngine/Replication/DeltaSnapshot.h"
#include "SagaEngine/Replication/WorldSnapshot.h"

#include <cstddef>
#include <cstdint>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    (void)SagaEngine::Client::Replication::DecodeSnapshotWire(data, size);
    (void)SagaEngine::Client::Replication::DecodeDeltaWire(data, size);
    (void)SagaEngine::Client::Replication::DecodeDeltaWire(data, size, 64);

    SagaEngine::Replication::DeltaSnapshotDecoder delta;
    (void)delta.Decode(data, size);

    SagaEngine::Replication::WorldSnapshotDecoder world;
    (void)world.Decode(data, size);
    return 0;
}
