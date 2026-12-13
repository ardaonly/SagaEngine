// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplicaView.h"
#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
#include "SagaEngine/Client/Replication/DeltaSnapshotWire.h"
#include "SagaEngine/Client/Replication/WorldSnapshotWire.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/Networking/Packet.h"

#include <stdexcept>
#include <utility>

namespace SagaEngine::ServerAuthority::Simulation
{
using Client::Replication::ApplyOutcome;

void RegisterPhysicsAuthority(Client::Replication::AuthorityTable& table)
{
    using Client::Replication::ReplicationAuthority;
    table.Register(ECS::TransformComponent::kTypeId, ReplicationAuthority::ServerOwned);
    table.Register(ReplicatedBody::kTypeId, ReplicationAuthority::ServerOwned);
    table.Register(ReplicatedMotion::kTypeId, ReplicationAuthority::ServerOwned);
}

PhysicsReplicaView::PhysicsReplicaView()
{
    RegisterPhysicsAuthority(m_authority);
    if (!m_pipeline.Configure(&m_world, MakeFullSnapshotApplyFn(m_authority),
                              MakeDeltaSnapshotApplyFn(m_authority)))
        throw std::logic_error("Cannot configure the physics replica");
}

ApplyOutcome PhysicsReplicaView::Receive(std::span<const std::uint8_t> frame)
{
    using namespace Networking;
    Packet packet;
    if (frame.size() < PACKET_HEADER_SIZE || frame.size() > MAX_PACKET_SIZE ||
        !Packet::Deserialize(frame.data(), frame.size(), packet) || !packet.IsValid())
        return ApplyOutcome::InternalError;

    const auto payload = frame.subspan(PACKET_HEADER_SIZE);
    if (packet.GetType() == PacketType::Snapshot)
    {
        auto result = Client::Replication::DecodeSnapshotWire(payload.data(), payload.size());
        auto& d = result.decoded;
        if (!result.success || !d.serverTick) return ApplyOutcome::InternalError;
        return m_pipeline.SubmitFull({d.serverTick, d.entityCount, std::move(d.payload), d.payloadCRC32});
    }
    if (packet.GetType() != PacketType::DeltaSnapshot) return ApplyOutcome::InternalError;
    auto result = Client::Replication::DecodeDeltaWire(payload.data(), payload.size());
    auto& d = result.decoded;
    if (!result.success || !d.baselineTick || d.serverTick <= d.baselineTick)
        return ApplyOutcome::InternalError;
    if (d.serverTick < LastTick()) return ApplyOutcome::DroppedOld;
    if (d.serverTick == LastTick()) return ApplyOutcome::DroppedDuplicate;
    if (d.baselineTick != LastTick()) return ApplyOutcome::MissingBaseline;
    return m_pipeline.SubmitDelta({d.baselineTick, d.serverTick, d.entityCount, std::move(d.payload)});
}
} // namespace SagaEngine::ServerAuthority::Simulation
#endif
