// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/ServerAuthority/Simulation/PhysicsPresentation.h"

// A legacy raw-component reader cannot interpret these versioned images.
#if __has_include("SagaEngine/Replication/EcsSnapshotCodec.h")
#include "SagaEngine/Client/Replication/EcsSnapshotApply.h"
#include "SagaEngine/ECS/WorldState.h"

#include <span>

namespace SagaEngine::ServerAuthority::Simulation
{
/// For a host with an existing snapshot pipeline, apply this only to a
/// server-authoritative view. Do not overwrite local prediction policies.
void RegisterPhysicsAuthority(Client::Replication::AuthorityTable& table);

/// Read-only client mirror for standalone viewers. One per connection.
/// Never advances a local solver. Pass only authenticated server datagrams.
class PhysicsReplicaView final
{
public:
    PhysicsReplicaView();
    explicit PhysicsReplicaView(PresentationConfig config);
    PhysicsReplicaView(const PhysicsReplicaView&) = delete;
    PhysicsReplicaView& operator=(const PhysicsReplicaView&) = delete;
    /// On MissingBaseline, request a fresh full image via BeginEcsReplication.
    [[nodiscard]] Client::Replication::ApplyOutcome Receive(std::span<const std::uint8_t> frame);
    /// Call after draining packets. True asks the host to request a new full
    /// image on its authenticated control channel, outside SendZoneUpdates.
    /// A heartbeat can advertise the latest ENQUEUED tick (zero if unknown).
    /// This detects a missing final packet without timing out sleeping bodies.
    [[nodiscard]] bool PollResync(std::uint64_t localTick, std::uint64_t advertisedTick = 0);
    [[nodiscard]] std::optional<PresentedPose> Sample(ECS::EntityId id, double serverTick)
    {
        return m_presentation.Sample(id, serverTick);
    }
    /// Hidden until both expected generations are present in this view.
    [[nodiscard]] std::optional<ReplicatedJoint> Joint(ECS::EntityId child) const;
    [[nodiscard]] const ECS::WorldState& World() const noexcept { return m_world; }
    [[nodiscard]] std::uint64_t LastTick() const noexcept { return m_pipeline.LastAppliedTick(); }

private:
    void Capture(ECS::EntityId id);
    PhysicsPresentation m_presentation;
    std::uint64_t m_missingThrough{}, m_advertised{}, m_lastProgress{};
    std::optional<std::uint64_t> m_waitSince, m_lastRequest;
    std::uint64_t m_timeoutTicks{}, m_retryTicks{};
    ECS::WorldState m_world;
    Client::Replication::AuthorityTable m_authority;
    Client::Replication::SnapshotApplyPipeline m_pipeline;
};
} // namespace SagaEngine::ServerAuthority::Simulation
#endif
