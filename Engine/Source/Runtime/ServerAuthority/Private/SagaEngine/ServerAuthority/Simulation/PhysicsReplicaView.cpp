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

std::optional<ReplicaAssemblyRoot> PhysicsReplicaView::FixedRoot(ECS::EntityId id) const
{
    // A valid ancestry visits at most one copy of every visible entity.
    // Bound the traversal without recursion or per-query allocations.
    for (auto remaining = m_world.EntityCount(); remaining > 0; --remaining)
    {
        const auto entity = m_world.Resolve(id);
        const auto* body = m_world.GetComponent<ReplicatedBody>(entity);
        if (!body) return {};
        const auto* link = m_world.GetComponent<ReplicatedJoint>(entity);
        if (link && (link->childGeneration != body->generation || link->parent == id)) return {};
        if (!link || link->kind != Physics::JointKind::Fixed || link->broken)
            return ReplicaAssemblyRoot{{id, entity.version}, body->generation,
                                       body->type == Physics::BodyType::Static};

        // A parent can be culled or replaced independently of its child.
        const auto parent = m_world.Resolve(link->parent);
        if (!parent.IsValid() || parent.version != link->parentVersion) return {};
        const auto* next = m_world.GetComponent<ReplicatedBody>(parent);
        if (!next || next->generation != link->parentGeneration) return {};
        id = link->parent;
    }
    return {};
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
    m_breaks.clear();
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
    // Copy just the changed, previously visible links. Component pointers
    // cannot survive application of a snapshot to the ECS.
    for (const auto& entity : d.entities)
    {
        const auto id = entity.entityId;
        if (!m_world.HasComponent<ReplicatedJoint>(id)) continue;
        if (const auto link = Joint(id); link && !link->broken)
            m_breaks.push_back({{id, m_world.Resolve(id).version}, *link, 0});
    }
    const auto outcome = m_pipeline.SubmitDelta(
        {d.baselineTick, d.serverTick, d.entityCount, std::move(d.payload)});
    if (outcome != ApplyOutcome::Ok)
    {
        m_breaks.clear();
        return outcome;
    }
    for (const auto& entity : d.entities) Capture(entity.entityId);

    // An appearance, a recycled slot or a replacement body is not a break.
    std::size_t count = 0;
    for (const auto& prior : m_breaks)
    {
        const auto id = prior.child.id;
        const auto current = Joint(id);
        if (!current || !current->broken || m_world.Resolve(id).version != prior.child.version ||
            current->kind != prior.joint.kind || current->parent != prior.joint.parent ||
            current->parentVersion != prior.joint.parentVersion ||
            current->parentGeneration != prior.joint.parentGeneration ||
            current->childGeneration != prior.joint.childGeneration) continue;
        m_breaks[count++] = {prior.child, *current, LastTick()};
    }
    m_breaks.resize(count);
    return outcome;
}
} // namespace SagaEngine::ServerAuthority::Simulation
#endif
