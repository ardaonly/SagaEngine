// SPDX-License-Identifier: MPL-2.0
/// @file ReplicationManager.cpp
/// @brief Server-side replication manager implementation.

#include "SagaEngine/Replication/ReplicationManager.h"
#include "SagaEngine/Replication/Interest/InterestArea.h"
#include "SagaEngine/Simulation/Authority.h"
#include "SagaEngine/Simulation/WorldState.h"
#include "SagaEngine/Core/Log/Log.h"

#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/Replication/DeltaSnapshot.h"
#include "SagaEngine/Replication/EcsSnapshotCodec.h"
#include "SagaShared/Replication/SnapshotContracts.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <tuple>

namespace SagaEngine::Replication
{

struct ReplicationManager::Impl
{
    std::unordered_map<ClientId, std::unique_ptr<ClientReplicationState>> clientStates;
    std::unordered_map<uint32_t, RPCDefinition>                           rpcRegistry;
    std::unordered_map<EntityId, std::vector<ComponentTypeId>>            dirtyComponents;
    std::vector<EntityId>                                                 registeredEntities;

    IWorldSnapshot*                    worldSnapshot{nullptr};
    Simulation::AuthorityManager*      authorityManager{nullptr};
    Simulation::WorldState*            worldState{nullptr};
    Interest::InterestManager*         interestManager{nullptr};
    uint64_t                           serverTick{0};
    bool                               isShutdown{false};

    struct View
    {
        ECS::EntityHandle observer;
        std::unordered_map<EntityId, EntityDelta> baseline;
        ComponentTypeId requiredType{};
        float tolerance{};
        uint32_t maxTicks{};
    };
    std::unordered_map<ClientId, View> views;
    std::unordered_map<EntityId, ECS::EntityHandle> published;
    std::vector<Interest::InterestManager::PositionUpdate> positions;
    bool SendView(ClientReplicationState& state, View& view,
                  const std::function<bool(const uint8_t*, size_t)>& enqueue);

    ComponentData ReadComponent(EntityId id, ComponentTypeId type) const;

};

ComponentData ReplicationManager::Impl::ReadComponent(EntityId id, ComponentTypeId type) const
{
    ComponentData result{type, {}};
    if (type > std::numeric_limits<uint16_t>::max())
        return result;

    const auto* block = worldState ? worldState->GetBlock(type) : nullptr;
    const uint8_t* source = nullptr;
    if (block && block->stride <= kMaxSnapshotBytes)
    {
        auto slot = block->entityToSlot.find(id);
        if (slot != block->entityToSlot.end())
            source = block->data.data() + slot->second * block->stride;
    }
    if (type != ECS::TransformComponent::kTypeId)
    {
        if (source) result.bytes.assign(source, source + block->stride);
        return result;
    }

    Interest::Vector3 pos;
    if (!interestManager->GetEntityPosition(id, pos))
        return result;
    ECS::TransformComponent transform{};
    if (source && block->stride == sizeof(transform))
        std::memcpy(&transform, source, sizeof(transform));
    transform.transform.position = {pos.x, pos.y, pos.z};
    transform.dirty.Clear();
    transform.MarkPositionDirty();
    // The ECS apply contract uses block stride. Leave alignment bytes and
    // unused fields initialized rather than copying native padding.
    result.bytes.resize(sizeof(transform));
    std::memcpy(result.bytes.data() + offsetof(ECS::TransformComponent, dirty), &transform.dirty,
                sizeof(transform.dirty));
    const auto& value = transform.transform;
    constexpr size_t offset = offsetof(ECS::TransformComponent, transform);
    static_assert(sizeof(value.position) == 3 * sizeof(float));
    static_assert(sizeof(value.rotation) == 4 * sizeof(float));
    std::memcpy(result.bytes.data() + offset + offsetof(Math::Transform, position), &value.position, sizeof(value.position));
    std::memcpy(result.bytes.data() + offset + offsetof(Math::Transform, rotation), &value.rotation, sizeof(value.rotation));
    std::memcpy(result.bytes.data() + offset + offsetof(Math::Transform, scale), &value.scale, sizeof(value.scale));
    return result;
}

ReplicationManager::ReplicationManager()
    : _pimpl(std::make_unique<Impl>())
{
}

ReplicationManager::~ReplicationManager()
{
    Shutdown();
}

void ReplicationManager::Initialize(uint32_t maxClients)
{
    std::lock_guard<std::mutex> lock(_stateMutex);
    _pimpl->isShutdown = false;
    _pimpl->serverTick = 0;
    _accumulator = 0.f;
    _pimpl->clientStates.reserve(maxClients);
    LOG_INFO("Replication", "Initialized (maxClients=%u)", maxClients);
}

void ReplicationManager::Shutdown()
{
    std::lock_guard<std::mutex> lock(_stateMutex);
    _pimpl->isShutdown = true;
    _pimpl->clientStates.clear();
    _pimpl->views.clear();
    _pimpl->published.clear();
    _pimpl->dirtyComponents.clear();
    _pimpl->registeredEntities.clear();
    {
        std::lock_guard<std::mutex> rpcLock(_rpcMutex);
        _pimpl->rpcRegistry.clear();
    }
    LOG_INFO("Replication", "Shutdown complete");
}

void ReplicationManager::AddClient(ClientId clientId)
{
    std::lock_guard<std::mutex> lock(_stateMutex);

    if (_pimpl->clientStates.count(clientId))
    {
        LOG_WARN("Replication", "Client %llu already registered",
                 static_cast<unsigned long long>(clientId));
        return;
    }

    auto state = std::make_unique<ClientReplicationState>();
    state->clientId = clientId;

    for (EntityId entityId : _pimpl->registeredEntities)
        state->priorities[entityId] = {};

    _pimpl->clientStates[clientId] = std::move(state);
    LOG_INFO("Replication", "Client %llu added",
             static_cast<unsigned long long>(clientId));
}

void ReplicationManager::RemoveClient(ClientId clientId)
{
    std::lock_guard<std::mutex> lock(_stateMutex);
    _pimpl->views.erase(clientId);
    _pimpl->clientStates.erase(clientId);
    LOG_INFO("Replication", "Client %llu removed",
             static_cast<unsigned long long>(clientId));
}

bool ReplicationManager::HasClient(ClientId clientId) const
{
    std::lock_guard<std::mutex> lock(_stateMutex);
    return _pimpl->clientStates.count(clientId) > 0;
}

void ReplicationManager::SetWorldState(Simulation::WorldState* world)
{
    _pimpl->worldState = world;
}

void ReplicationManager::SetWorldSnapshot(IWorldSnapshot* snapshot)
{
    _pimpl->worldSnapshot = snapshot;
}

void ReplicationManager::SetAuthorityManager(Simulation::AuthorityManager* auth)
{
    _pimpl->authorityManager = auth;
}

void ReplicationManager::SetInterestManager(Interest::InterestManager* interest)
{
    _pimpl->interestManager = interest;
}

void ReplicationManager::SetReplicationFrequency(float hz)
{
    _replicationHz = hz;
}

void ReplicationManager::RegisterEntityForReplication(EntityId entityId)
{
    std::lock_guard<std::mutex> lock(_stateMutex);

    const auto it = std::find(_pimpl->registeredEntities.begin(),
                              _pimpl->registeredEntities.end(),
                              entityId);
    if (it != _pimpl->registeredEntities.end())
        return;

    _pimpl->registeredEntities.push_back(entityId);

    for (auto& [cid, statePtr] : _pimpl->clientStates)
    {
        if (statePtr)
            statePtr->priorities[entityId] = {};
    }
}

void ReplicationManager::RegisterEcsEntity(ECS::EntityHandle entity)
{
    if (!entity.IsValid()) return;
    RegisterEntityForReplication(entity.id);
    std::lock_guard lock(_stateMutex);
    _pimpl->published[entity.id] = entity;
}

bool ReplicationManager::BeginEcsReplication(ClientId clientId, ECS::EntityHandle actor)
{
    std::lock_guard lock(_stateMutex);
    const auto client = _pimpl->clientStates.find(clientId);
    const auto entity = _pimpl->published.find(actor.id);
    if (client == _pimpl->clientStates.end() || entity == _pimpl->published.end() ||
        entity->second != actor || !_pimpl->worldState || !_pimpl->worldState->IsValid(actor)) return false;
    _pimpl->views.insert_or_assign(clientId, Impl::View{actor, {}});
    client->second->lastSentTick = 0;
    client->second->pendingComponents.clear();
    return true;
}

bool ReplicationManager::SetPositionTolerance(ClientId clientId, ComponentTypeId requiredType,
                                             float distance, uint32_t maxTicks)
{
    if (!std::isfinite(distance) || distance < 0 || (distance > 0 && !maxTicks)) return false;
    std::lock_guard lock(_stateMutex);
    const auto it = _pimpl->views.find(clientId);
    if (it == _pimpl->views.end()) return false;
    it->second.requiredType = requiredType;
    it->second.tolerance = distance;
    it->second.maxTicks = maxTicks;
    return true;
}

void ReplicationManager::EndEcsReplication(ClientId clientId)
{
    std::lock_guard lock(_stateMutex);
    _pimpl->views.erase(clientId);
}

void ReplicationManager::UnregisterEntity(EntityId entityId)
{
    std::lock_guard<std::mutex> lock(_stateMutex);

    auto& reg = _pimpl->registeredEntities;
    reg.erase(std::remove(reg.begin(), reg.end(), entityId), reg.end());
    _pimpl->dirtyComponents.erase(entityId);
    _pimpl->published.erase(entityId);

    for (auto& [cid, statePtr] : _pimpl->clientStates)
    {
        if (!statePtr)
            continue;

        statePtr->sentComponents.erase(entityId);
        statePtr->pendingComponents.erase(entityId);
        statePtr->priorities.erase(entityId);
    }
}

void ReplicationManager::MarkComponentDirty(EntityId entityId, ComponentTypeId componentId)
{
    std::lock_guard<std::mutex> lock(_stateMutex);

    auto& components = _pimpl->dirtyComponents[entityId];
    if (std::find(components.begin(), components.end(), componentId) == components.end())
        components.push_back(componentId);
}

void ReplicationManager::GatherZoneUpdates(float dt, uint64_t serverTick)
{
    {
        std::lock_guard<std::mutex> lock(_stateMutex);
        _pimpl->serverTick = serverTick;
        if (!_pimpl->views.empty() && _pimpl->worldState && _pimpl->interestManager)
        {
            const auto& world = *_pimpl->worldState;
            auto& positions = _pimpl->positions;
            positions.clear();
            positions.reserve(_pimpl->published.size());
            const auto* transforms = world.GetBlock(
                ECS::ComponentRegistry::Instance().TryGetId<ECS::TransformComponent>());
            for (const auto& [id, handle] : _pimpl->published)
            {
                const auto* pose = transforms && world.IsValid(handle)
                    ? transforms->Find<ECS::TransformComponent>(id) : nullptr;
                if (!pose)
                {
                    positions.push_back({id, std::nullopt});
                    continue;
                }
                // Root physics poses are already in world space. For children
                // always resolve ancestry, including motion of a parent alone.
                const auto position = world.Parent(handle).IsValid()
                    ? world.WorldTransform(handle)->position : pose->transform.position;
                positions.push_back({id, Interest::Vector3{position.x, position.y, position.z}});
            }
            _pimpl->interestManager->UpdateEntityPositions(positions);
        }
    }
    GatherDirtyEntities(dt);
}

void ReplicationManager::GatherDirtyEntities(float dt, bool force)
{
    if (!force)
    {
        _accumulator += dt;
        if (_accumulator < (1.0f / _replicationHz))
            return;
        _accumulator = 0.0f;
    }

    std::lock_guard<std::mutex> lock(_stateMutex);

    for (const auto& [entityId, componentTypes] : _pimpl->dirtyComponents)
    {
        if (componentTypes.empty())
            continue;

        for (auto& [clientId, statePtr] : _pimpl->clientStates)
        {
            if (!statePtr)
                continue;

            auto& state = *statePtr;

            // Zone delivery selects visibility once per client at send time.
            if (!_pimpl->serverTick)
                ProcessEntityDelta(state, entityId);
            else if (!state.priorities.contains(entityId))
                continue;

            auto& pending = state.pendingComponents[entityId];
            for (ComponentTypeId compType : componentTypes)
            {
                if (std::find(pending.begin(), pending.end(), compType) == pending.end())
                    pending.push_back(compType);
            }

            state.isDirty = true;
        }
    }

    _pimpl->dirtyComponents.clear();
}

std::vector<ReplicationManager::PendingUpdate>
ReplicationManager::CollectPendingUpdates(ClientId clientId, std::size_t budget)
{
    std::vector<PendingUpdate> work;

    auto it = _pimpl->clientStates.find(clientId);
    if (it == _pimpl->clientStates.end() || !it->second || !it->second->isDirty)
        return work;

    ClientReplicationState& state = *it->second;

    // ── Build candidate set ──────────────────────────────────────────────────
    //
    // When an interest manager is wired in we honour its culling, otherwise we
    // fall back to every entity that currently has pending components. The
    // scoring stage below reorders the candidate list so critical updates win
    // when bandwidth runs short.

    std::vector<EntityId> targetEntities;

    if (_pimpl->interestManager)
    {
        targetEntities = _pimpl->interestManager->GetVisibleEntities(clientId);
    }
    else
    {
        targetEntities.reserve(state.pendingComponents.size());
        for (const auto& [eid, comps] : state.pendingComponents)
        {
            if (!comps.empty())
                targetEntities.push_back(eid);
        }
    }

    // ── Priority ordering ────────────────────────────────────────────────────
    //
    // Use ReplicationPriority::CalculateScore() to sort candidates descending.
    // Entities without a stored priority slot default to zero so they sink to
    // the bottom of the queue.

    std::sort(targetEntities.begin(), targetEntities.end(),
              [&state](EntityId a, EntityId b)
              {
                  const auto itA = state.priorities.find(a);
                  const auto itB = state.priorities.find(b);

                  const float scoreA = (itA != state.priorities.end())
                                       ? itA->second.CalculateScore() : 0.0f;
                  const float scoreB = (itB != state.priorities.end())
                                       ? itB->second.CalculateScore() : 0.0f;

                  return scoreA == scoreB ? a < b : scoreA > scoreB;
              });

    for (EntityId entityId : targetEntities)
    {
        auto pendingIt = state.pendingComponents.find(entityId);
        if (pendingIt == state.pendingComponents.end() || pendingIt->second.empty())
            continue;

        constexpr size_t header = sizeof(EntityId) + sizeof(uint16_t);
        if (budget < header + sizeof(ComponentTypeId)) break;
        auto& pending = pendingIt->second;
        const size_t count = std::min(pending.size(), (budget - header) / sizeof(ComponentTypeId));
        auto end = pending.begin() + count;
        work.push_back({entityId, {pending.begin(), end}});
        pending.erase(pending.begin(), end);
        budget -= header + count * sizeof(ComponentTypeId);
        if (pending.empty()) state.pendingComponents.erase(pendingIt);
    }

    state.isDirty = !state.pendingComponents.empty();
    return work;
}

bool ReplicationManager::Impl::SendView(ClientReplicationState& state, View& view,
    const std::function<bool(const uint8_t*, size_t)>& enqueue)
{
    using namespace Networking;
    if (!worldState || !worldState->HasComponent<ECS::TransformComponent>(view.observer) ||
        state.lastSentTick >= serverTick) return false;
    const bool full = state.lastSentTick == 0;
    auto visible = interestManager->GetVisibleEntities(state.clientId);
    std::unordered_set<EntityId> interested(visible.begin(), visible.end());
    for (const auto& [id, image] : view.baseline)
        if (!interested.contains(id)) visible.push_back(id);

    // the player needs their own actor first then give unsent entities the next tick
    std::sort(visible.begin(), visible.end(), [&](EntityId a, EntityId b) {
        const auto rank = [&](EntityId id) {
            const auto it = state.priorities.find(id);
            return std::tuple{full && id != view.observer.id,
                              it == state.priorities.end() ? 0ull : it->second.lastReplicatedTick, id};
        };
        return rank(a) < rank(b);
    });
    DeltaSnapshotBuilder builder;
    builder.BeginSnapshot(state.clientId, serverTick, serverTick, state.lastSentTick);
    builder.SetSchemaVersion(1);
    size_t used = PACKET_HEADER_SIZE + (full ? SagaShared::Replication::kFullHeaderBytes
                                            : DeltaSnapshotBuilder::kVersionedHeaderSize);
    std::vector<EntityDelta> accepted;
    for (const auto id : visible)
    {
        const auto before = view.baseline.find(id);
        const auto* old = before == view.baseline.end() ? nullptr : &before->second;
        const auto binding = published.find(id);
        EntityDelta image;
        image.entityId = id;
        if (binding == published.end() || !worldState->IsValid(binding->second))
        {
            if (!old) continue;
            image.isTombstone = true;
            image.generation = old->generation;
        }
        else if (!interested.contains(id))
        {
            if (!old || old->components.empty()) continue;
            image.isNew = true;
            image.generation = old->generation;
        }
        else if (!CaptureEntity(*worldState, binding->second, image))
            return false;

        const auto change = image.isTombstone ? image : CompareImage(image, old);
        if (!change.isNew && !change.isTombstone && change.components.empty()) continue;
        // Compare against the last enqueued image, never the last simulation
        // tick. Slow motion must accumulate. Sleep, teleports, rotation and
        // lifetime changes bypass the tolerance via their component deltas.
        if (old && view.tolerance > 0 && id != view.observer.id)
        {
            const auto it = state.priorities.find(id);
            if (it != state.priorities.end() &&
                serverTick - it->second.lastReplicatedTick < view.maxTicks &&
                IsSmallTranslation(change, *old, view.requiredType, view.tolerance)) continue;
        }
        if (change.EstimatedWireBytes() + PACKET_HEADER_SIZE + DeltaSnapshotBuilder::kVersionedHeaderSize >
            kMaxSnapshotBytes)
        {
            LOG_ERROR("Replication", "Entity %u exceeds the gameplay packet budget", id);
            return false;
        }
        if (used + change.EstimatedWireBytes() > kMaxSnapshotBytes) continue;
        used += change.EstimatedWireBytes();
        builder.AddEntity(change);
        accepted.push_back(std::move(image));
    }
    if (accepted.empty() || (full && accepted.front().entityId != view.observer.id)) return false;
    std::vector<uint8_t> payload;
    if (full) payload = builder.FinalizeFull();
    else
    {
        auto packets = builder.Finalize();
        if (packets.size() != 1) return false;
        payload = std::move(packets.front());
    }
    Packet packet(full ? PacketType::Snapshot : PacketType::DeltaSnapshot);
    packet.SetSequence(static_cast<uint32_t>(serverTick));
    if (payload.empty() || !packet.WriteBytes(payload.data(), payload.size())) return false;
    const auto frame = packet.GetSerializedData();
    if (!enqueue(frame.data(), frame.size())) return false;

    // a failed enqueue must leave the previous baseline intact
    for (auto& image : accepted)
    {
        const auto id = image.entityId;
        if (image.isTombstone) view.baseline.erase(id);
        else view.baseline.insert_or_assign(id, std::move(image));
        if (auto it = state.priorities.find(id); it != state.priorities.end())
            it->second.lastReplicatedTick = serverTick;
    }
    state.lastSentTick = serverTick;
    state.pendingComponents.clear();
    state.isDirty = false;
    return true;
}

bool ReplicationManager::SendZoneUpdates(ClientId clientId,
    const std::function<bool(const uint8_t*, size_t)>& tryEnqueue)
{
    using namespace Networking;
    std::lock_guard<std::mutex> lock(_stateMutex);
    auto client = _pimpl->clientStates.find(clientId);
    if (!tryEnqueue || _pimpl->isShutdown || !_pimpl->interestManager ||
        client == _pimpl->clientStates.end())
        return false;
    auto& state = *client->second;
    if (auto view = _pimpl->views.find(clientId); view != _pimpl->views.end())
        return _pimpl->SendView(state, view->second, tryEnqueue);
    if (!state.isDirty || state.lastSentTick >= _pimpl->serverTick)
        return false;

    auto visible = _pimpl->interestManager->GetVisibleEntities(state.clientId);
    std::erase_if(visible, [&](EntityId id) { return !state.pendingComponents.contains(id); });
    std::sort(visible.begin(), visible.end(), [&](EntityId a, EntityId b) {
        auto rank = [&](EntityId id) { return std::pair{state.priorities.at(id).lastReplicatedTick, id}; };
        return rank(a) < rank(b);
    });

    DeltaSnapshotBuilder builder;
    builder.BeginSnapshot(state.clientId, _pimpl->serverTick, _pimpl->serverTick, state.lastSentTick);
    builder.SetSchemaVersion(1);
    size_t bytes = DeltaSnapshotBuilder::kVersionedHeaderSize + PACKET_HEADER_SIZE;
    std::vector<std::pair<EntityId, ComponentTypeId>> encoded;
    for (EntityId id : visible)
    {
        EntityDelta delta;
        delta.entityId = id;
        for (ComponentTypeId type : state.pendingComponents.at(id))
        {
            auto component = _pimpl->ReadComponent(id, type);
            const size_t size = component.bytes.size();
            if (!size) continue;
            const size_t cost = (delta.components.empty() ? 6u : 0u) + 4u + size;
            if (cost > kMaxSnapshotBytes - bytes) continue;
            delta.components.push_back(std::move(component));
            encoded.emplace_back(id, type);
            bytes += cost;
        }
        if (!delta.components.empty())
            builder.AddEntity(delta);
    }
    if (encoded.empty()) return false;

    const auto chunks = builder.Finalize();
    const auto& payload = chunks.front();
    Packet packet(PacketType::DeltaSnapshot);
    packet.SetSequence(static_cast<uint32_t>(_pimpl->serverTick));
    if (!packet.WriteBytes(payload.data(), payload.size())) return false;
    const auto frame = packet.GetSerializedData();
    if (!tryEnqueue(frame.data(), frame.size())) return false;

    for (auto [id, type] : encoded)
    {
        auto& pending = state.pendingComponents.at(id);
        std::erase(pending, type);
        if (pending.empty()) state.pendingComponents.erase(id);
        state.priorities.at(id).lastReplicatedTick = _pimpl->serverTick;
        state.sentComponents[id].insert(type);
    }
    state.lastSentTick = _pimpl->serverTick;
    state.isDirty = !state.pendingComponents.empty();
    return true;
}

void ReplicationManager::SendUpdates(
    ClientId clientId,
    std::function<void(const uint8_t*, size_t)> sendCallback)
{
    if (!sendCallback) return;
    std::vector<PendingUpdate> work;
    std::vector<uint8_t> trailer;
    uint32_t trailerCount = 0;
    bool hasTrailer = false;
    {
        std::lock_guard<std::mutex> lock(_stateMutex);

        auto it = _pimpl->clientStates.find(clientId);
        if (it == _pimpl->clientStates.end())
        {
            LOG_DEBUG("Replication", "SendUpdates: unknown client %llu",
                      static_cast<unsigned long long>(clientId));
            return;
        }

        if (!it->second || !it->second->isDirty)
            return;

        if (_pimpl->isShutdown) return;
        size_t budget = kMaxSnapshotBytes - Networking::PACKET_HEADER_SIZE - sizeof(uint32_t);
        hasTrailer = _pimpl->worldState || _pimpl->worldSnapshot;
        if (hasTrailer)
        {
            budget -= sizeof(trailerCount);
            // A trailer is optional. Never advertise bytes that did not fit, or
            // attach an unfiltered world to a client's interest-filtered update.
            if (!_pimpl->interestManager && _pimpl->worldState)
            {
                trailer = _pimpl->worldState->Serialize();
                trailerCount = static_cast<uint32_t>(trailer.size());
            }
            else if (!_pimpl->interestManager && _pimpl->worldSnapshot)
            {
                auto ids = _pimpl->worldSnapshot->GetAllEntities();
                if (ids.size() <= budget / sizeof(EntityId))
                {
                    trailerCount = static_cast<uint32_t>(ids.size());
                    trailer.resize(ids.size() * sizeof(EntityId));
                    if (!ids.empty()) std::memcpy(trailer.data(), ids.data(), trailer.size());
                }
            }
            constexpr size_t minimumRecord = sizeof(EntityId) + sizeof(uint16_t) + sizeof(ComponentTypeId);
            if (trailer.size() > budget - minimumRecord)
            {
                trailer.clear();
                trailerCount = 0;
            }
            budget -= trailer.size();
        }
        work = CollectPendingUpdates(clientId, budget);
    }

    if (work.empty())
        return;

    ::SagaEngine::Networking::Packet updatePacket(
        ::SagaEngine::Networking::PacketType::DeltaSnapshot);
    updatePacket.Write(static_cast<uint32_t>(work.size()));

    for (const auto& upd : work)
    {
        updatePacket.Write(upd.entityId);
        updatePacket.Write(static_cast<uint16_t>(upd.components.size()));

        for (ComponentTypeId compType : upd.components)
            updatePacket.Write(compType);
    }

    if (hasTrailer)
    {
        updatePacket.Write(trailerCount);
        if (!trailer.empty()) updatePacket.WriteBytes(trailer.data(), trailer.size());
    }

    const auto data = updatePacket.GetSerializedData();
    sendCallback(data.data(), data.size());

    {
        std::lock_guard<std::mutex> lock(_stateMutex);
        auto stateIt = _pimpl->clientStates.find(clientId);
        if (stateIt != _pimpl->clientStates.end() && stateIt->second)
        {
            for (const auto& upd : work)
            {
                auto& sent = stateIt->second->sentComponents[upd.entityId];
                for (ComponentTypeId compType : upd.components)
                    sent.insert(compType);
            }
        }
    }

    LOG_DEBUG("Replication", "Sent %zu entities to client %llu (%zu bytes)",
              work.size(),
              static_cast<unsigned long long>(clientId),
              data.size());
}

void ReplicationManager::ReceiveRPC(ClientId       clientId,
                                    uint32_t       rpcId,
                                    EntityId       targetEntity,
                                    const uint8_t* payload,
                                    size_t         size)
{
    RPCDefinition def;
    {
        std::lock_guard<std::mutex> lock(_rpcMutex);

        auto it = _pimpl->rpcRegistry.find(rpcId);
        if (it == _pimpl->rpcRegistry.end())
        {
            LOG_WARN("RPC", "Unknown RPC %u from client %llu",
                     rpcId, static_cast<unsigned long long>(clientId));
            return;
        }

        def = it->second;
    }

    if (def.requiresEntityAuthority && !CheckEntityAuthority(clientId, targetEntity))
    {
        LOG_WARN("RPC", "Authority denied: client %llu, entity %u, RPC %u",
                 static_cast<unsigned long long>(clientId),
                 static_cast<unsigned int>(targetEntity),
                 rpcId);
        return;
    }

    try
    {
        def.serverHandler(clientId, targetEntity, payload, size);
    }
    catch (const std::exception& e)
    {
        LOG_ERROR("RPC", "Handler exception for RPC %u: %s", rpcId, e.what());
    }
}

void ReplicationManager::RegisterRPCInternal(const RPCDefinition& def)
{
    std::lock_guard<std::mutex> lock(_rpcMutex);
    _pimpl->rpcRegistry[def.id] = def;
    LOG_INFO("RPC", "Registered '%s' (id=%u, entityAuth=%s)",
             def.name.c_str(), def.id,
             def.requiresEntityAuthority ? "yes" : "no");
}

bool ReplicationManager::CheckEntityAuthority(ClientId clientId, EntityId entityId) const
{
    (void)clientId;

    if (!_pimpl->authorityManager)
        return true;

    return _pimpl->authorityManager->CanModify(static_cast<uint32_t>(entityId));
}

void ReplicationManager::ProcessEntityDelta(ClientReplicationState& clientState,
                                            EntityId entityId)
{
    // ── Visibility gate ───────────────────────────────────────────────────────
    //
    // If an InterestManager is wired in, an entity that has slipped out of the
    // client's view does not belong in its pending queue or in its sent record.
    // Dropping it here prevents stale deltas from accumulating while the entity
    // stays out of range and lets the tombstone path be driven by unregistration.

    bool isVisible = true;

    if (_pimpl->interestManager)
    {
        const Interest::AreaId ownerArea = _pimpl->interestManager->GetEntityArea(entityId);
        if (ownerArea == 0)
        {
            isVisible = false;
        }
        else
        {
            const auto subscribed =
                _pimpl->interestManager->GetClientSubscribedAreas(clientState.clientId);
            isVisible = std::find(subscribed.begin(), subscribed.end(), ownerArea)
                        != subscribed.end();
        }
    }

    if (!isVisible)
    {
        clientState.pendingComponents.erase(entityId);
        clientState.sentComponents.erase(entityId);
        clientState.priorities.erase(entityId);
        return;
    }

    // ── Priority bookkeeping ──────────────────────────────────────────────────
    //
    // Ensure a ReplicationPriority slot exists for this pair and refresh its
    // distance/importance scores. Distance is only meaningful when the world
    // state can expose an entity position — if it cannot we fall back to a
    // neutral score so CalculateScore() remains well-defined.

    ReplicationPriority& priority = clientState.priorities[entityId];

    if (priority.lastReplicatedTick == 0)
        priority.importanceScore = 1.0f;

    if (_pimpl->interestManager)
    {
        const auto visible = _pimpl->interestManager->GetVisibleEntities(clientState.clientId);
        const bool stillVisible =
            std::find(visible.begin(), visible.end(), entityId) != visible.end();

        if (!stillVisible)
        {
            priority.distanceScore = std::numeric_limits<float>::infinity();
        }
        else if (priority.distanceScore <= 0.0f)
        {
            priority.distanceScore = 1.0f;
        }
    }

    // ── Sent-set reconciliation ───────────────────────────────────────────────
    //
    // An entity that no longer appears in the global registry has been destroyed
    // on the authoritative side. Drop it from the client's sent record so the
    // next replication pass can emit a tombstone without tripping the dedup
    // logic further down the pipeline.

    const bool stillRegistered =
        std::find(_pimpl->registeredEntities.begin(),
                  _pimpl->registeredEntities.end(),
                  entityId) != _pimpl->registeredEntities.end();

    if (!stillRegistered)
    {
        clientState.sentComponents.erase(entityId);
        clientState.pendingComponents.erase(entityId);
        clientState.priorities.erase(entityId);
        return;
    }

    // ── Pending queue dedup ───────────────────────────────────────────────────
    //
    // Entries in pendingComponents that were never acknowledged but have since
    // been re-dirtied must not be duplicated. We sort and unique in place so the
    // caller can freely append without quadratic search later in the hot path.

    auto pendingIt = clientState.pendingComponents.find(entityId);
    if (pendingIt != clientState.pendingComponents.end())
    {
        auto& comps = pendingIt->second;
        std::sort(comps.begin(), comps.end());
        comps.erase(std::unique(comps.begin(), comps.end()), comps.end());
    }

    clientState.isDirty = true;
}

} // namespace SagaEngine::Replication
