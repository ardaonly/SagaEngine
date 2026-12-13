// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/ServerAuthority/Simulation/PhysicsReplication.h"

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
    PhysicsReplicaView(const PhysicsReplicaView&) = delete;
    PhysicsReplicaView& operator=(const PhysicsReplicaView&) = delete;
    /// On MissingBaseline, request a fresh full image via BeginEcsReplication.
    [[nodiscard]] Client::Replication::ApplyOutcome Receive(std::span<const std::uint8_t> frame);
    [[nodiscard]] const ECS::WorldState& World() const noexcept { return m_world; }
    [[nodiscard]] std::uint64_t LastTick() const noexcept { return m_pipeline.LastAppliedTick(); }

private:
    ECS::WorldState m_world;
    Client::Replication::AuthorityTable m_authority;
    Client::Replication::SnapshotApplyPipeline m_pipeline;
};
} // namespace SagaEngine::ServerAuthority::Simulation
#endif
