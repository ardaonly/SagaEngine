// SPDX-License-Identifier: MPL-2.0
/// @file ComponentObserver.cpp
/// @brief Component observer registry implementation.

#include "SagaEngine/ECS/ComponentObserver.h"

#include <algorithm>

namespace SagaEngine::ECS
{

// ─── Registration ─────────────────────────────────────────────────────────────

ObserverHandle ComponentObserverRegistry::Subscribe(
    ComponentTypeId type, ComponentEvent event, Callback callback)
{
    if (m_nextHandle == kInvalidObserverHandle) return kInvalidObserverHandle;
    const auto handle = m_nextHandle++;
    m_observers.push_back(std::make_shared<Entry>(Entry{handle, type, event, std::move(callback)}));
    return handle;
}

ObserverHandle ComponentObserverRegistry::Register(
    ComponentTypeId type, ComponentEvent event, ComponentObserverFn callback)
{
    if (!callback) return kInvalidObserverHandle;
    return Subscribe(type, event,
        [fn = std::move(callback)](EntityHandle entity, ComponentTypeId id, ComponentEvent kind) {
            fn(entity.id, id, kind);
        });
}

ObserverHandle ComponentObserverRegistry::RegisterGlobal(ComponentEvent event, ComponentObserverFn callback)
{
    return Register(INVALID_COMPONENT_TYPE, event, std::move(callback));
}

void ComponentObserverRegistry::Unregister(ObserverHandle handle)
{
    std::erase_if(m_observers, [handle](const auto& entry) { return entry->handle == handle; });
}

void ComponentObserverRegistry::Clear()
{
    m_observers.clear();
    m_pending.clear();
}

void ComponentObserverRegistry::Notify(EntityId id, ComponentTypeId type, ComponentEvent event) const
{
    if (m_isDraft) return;
    const auto snapshot = m_observers;
    for (const auto& entry : snapshot)
        if (entry->Matches(type, event))
            entry->callback(EntityHandle{id}, type, event);
}

std::size_t ComponentObserverRegistry::ObserverCount() const noexcept
{
    return m_observers.size();
}

void ComponentObserverRegistry::Queue(EntityHandle entity, ComponentTypeId type, ComponentEvent event)
{
    for (const auto& entry : m_observers)
        if (entry->Matches(type, event))
            m_pending.push_back({entity, type, entry});
}

void ComponentObserverRegistry::BeginDraft(const ComponentObserverRegistry& source)
{
    m_isDraft = true;
    m_observers = source.m_observers;
    m_nextHandle = source.m_nextHandle;
}

void ComponentObserverRegistry::Publish(ComponentObserverRegistry& draft, uint64_t world)
{
    m_pending.reserve(m_pending.size() + draft.m_pending.size());
    for (auto& delivery : draft.m_pending)
    {
        delivery.entity.world = world;
        m_pending.push_back(std::move(delivery));
    }
}

void ComponentObserverRegistry::Dispatch()
{
    if (m_isDraft || m_dispatching || m_pending.empty()) return;
    // if the callback writes again leave that for the next tick
    std::vector<Delivery> batch;
    batch.swap(m_pending);
    m_dispatching = true;
    try
    {
        for (const auto& delivery : batch)
            if (const auto entry = delivery.observer.lock())
                entry->callback(delivery.entity, delivery.type, entry->event);
    }
    catch (...)
    {
        m_dispatching = false;
        throw;
    }
    m_dispatching = false;
}

} // namespace SagaEngine::ECS
