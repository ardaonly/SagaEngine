// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplicaView.h"
#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
#include "SagaEngine/Client/Replication/DeltaSnapshotWire.h"
#include "SagaEngine/Client/Replication/WorldSnapshotWire.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/Networking/Packet.h"

#include <algorithm>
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
    table.Register(ReplicatedJoint::kTypeId, ReplicationAuthority::ServerOwned);
}

PhysicsReplicaView::PhysicsReplicaView() : PhysicsReplicaView(PresentationConfig{}) {}

PhysicsReplicaView::PhysicsReplicaView(PresentationConfig config)
    : m_presentation(config), m_timeoutTicks(std::max(1u, config.tickRateHz / 4)),
      m_retryTicks(std::max(1u, config.tickRateHz / 2))
{
    RegisterPhysicsAuthority(m_authority);
    if (!m_pipeline.Configure(&m_world, MakeFullSnapshotApplyFn(m_authority),
                              MakeDeltaSnapshotApplyFn(m_authority)))
        throw std::logic_error("Cannot configure the physics replica");
}

std::optional<ReplicatedJoint> PhysicsReplicaView::Joint(ECS::EntityId child) const
{
    const auto entity = m_world.Resolve(child);
    if (!entity.IsValid()) return {};
    const auto* link = m_world.GetComponent<ReplicatedJoint>(entity);
    const auto* b = m_world.GetComponent<ReplicatedBody>(entity);
    if (!link || !b || b->generation != link->childGeneration || link->parent == child) return {};
    const auto parent = m_world.Resolve(link->parent);
    if (!parent.IsValid() || parent.version != link->parentVersion) return {};
    const auto* a = m_world.GetComponent<ReplicatedBody>(parent);
    if (!a || a->generation != link->parentGeneration) return {};
    return *link;
}

void PhysicsReplicaView::Capture(ECS::EntityId id)
{
    const auto handle = m_world.Resolve(id);
    const auto* pose = m_world.GetComponent<ECS::TransformComponent>(handle);
    const auto* body = m_world.GetComponent<ReplicatedBody>(handle);
    const auto* motion = m_world.GetComponent<ReplicatedMotion>(handle);
    if (!pose || !body || !motion ||
        !m_presentation.Push({id, handle.version}, LastTick(), pose->transform, *body, *motion))
        m_presentation.Remove(id);
}

bool PhysicsReplicaView::PollResync(std::uint64_t localTick, std::uint64_t advertisedTick)
{
    m_advertised = std::max(m_advertised, advertisedTick);
    if (LastTick() != m_lastProgress)
    {
        m_lastProgress = LastTick();
        m_waitSince = localTick;
    }
    const bool gap = m_missingThrough > LastTick();
    if (!gap && m_advertised <= LastTick())
    {
        m_waitSince.reset();
        return false;
    }
    if (!m_waitSince) m_waitSince = localTick;
    if (!gap && (localTick < *m_waitSince || localTick - *m_waitSince < m_timeoutTicks))
        return false;
    if (m_lastRequest && (localTick < *m_lastRequest || localTick - *m_lastRequest < m_retryTicks))
        return false;
    m_lastRequest = localTick;
    return true;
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
        const auto outcome = m_pipeline.SubmitFull(
            {d.serverTick, d.entityCount, std::move(d.payload), d.payloadCRC32});
        if (outcome == ApplyOutcome::Ok)
        {
            // A full image replaces the entire visible set. Keep the history
            // of surviving bodies so a repair can converge without a pop.
            m_presentation.Retain([&](ECS::EntityId id) {
                return m_world.HasComponent<ReplicatedBody>(id);
            });
            for (const auto& entity : d.entities) Capture(entity.entityId);
        }
        return outcome;
    }
    if (packet.GetType() != PacketType::DeltaSnapshot) return ApplyOutcome::InternalError;
    auto result = Client::Replication::DecodeDeltaWire(payload.data(), payload.size());
    auto& d = result.decoded;
    if (!result.success || !d.baselineTick || d.serverTick <= d.baselineTick)
        return ApplyOutcome::InternalError;
    if (d.serverTick < LastTick()) return ApplyOutcome::DroppedOld;
    if (d.serverTick == LastTick()) return ApplyOutcome::DroppedDuplicate;
    if (d.baselineTick != LastTick())
    {
        m_missingThrough = std::max(m_missingThrough, static_cast<std::uint64_t>(d.serverTick));
        return ApplyOutcome::MissingBaseline;
    }
    const auto outcome = m_pipeline.SubmitDelta(
        {d.baselineTick, d.serverTick, d.entityCount, std::move(d.payload)});
    if (outcome == ApplyOutcome::Ok)
        for (const auto& entity : d.entities) Capture(entity.entityId);
    return outcome;
}
} // namespace SagaEngine::ServerAuthority::Simulation
#endif
