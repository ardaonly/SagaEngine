// SPDX-License-Identifier: MPL-2.0
/// @file ComponentObserver.h
/// @brief Event-driven component lifecycle observers for the ECS.
///
/// WorldState queues events until the simulation thread dispatches them.
/// Standalone registries can still notify ID-based observers immediately.
///
/// Threading: NOT inherently thread-safe.  If mutations happen from multiple
///            threads, external synchronisation or deferred dispatch is required.

#pragma once

#include "SagaEngine/ECS/Entity.h"
#include "SagaEngine/ECS/Component.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace SagaEngine::ECS
{

// ─── Observer Events ──────────────────────────────────────────────────────────

/// Event kind for component lifecycle transitions.
enum class ComponentEvent : uint8_t
{
    Added,    ///< Component was attached to an entity.
    Removed,  ///< Component was detached from an entity.
    Modified  ///< Component data was changed in-place.
};

/// Convert ComponentEvent to a log-friendly string.
[[nodiscard]] inline const char* ComponentEventToString(ComponentEvent ev) noexcept
{
    switch (ev)
    {
        case ComponentEvent::Added:    return "Added";
        case ComponentEvent::Removed:  return "Removed";
        case ComponentEvent::Modified: return "Modified";
        default:                       return "Unknown";
    }
}

// ─── Observer Callback ────────────────────────────────────────────────────────

/// Signature for component observer callbacks.
///
/// @param entityId      The entity affected.
/// @param componentType The component type ID.
/// @param event         What happened (Added / Removed / Modified).
using ComponentObserverFn = std::function<void(EntityId        entityId,
                                               ComponentTypeId componentType,
                                               ComponentEvent  event)>;

// ─── Observer Handle ──────────────────────────────────────────────────────────

/// Opaque handle returned on registration, used to unregister.
using ObserverHandle = uint32_t;

static constexpr ObserverHandle kInvalidObserverHandle = 0;

// ─── Component Observer Registry ──────────────────────────────────────────────

/// Central registry for component lifecycle observers.
///
/// Usage:
///   auto handle = registry.Register(GetComponentTypeId<Health>(),
///       ComponentEvent::Modified,
///       [](EntityId id, ComponentTypeId type, ComponentEvent ev) {
///           // react to Health being modified on entity id
///       });
///
///   // ... later ...
///   registry.Unregister(handle);
class ComponentObserverRegistry final
{
public:
    ComponentObserverRegistry()  = default;
    ~ComponentObserverRegistry() = default;
    ComponentObserverRegistry(ComponentObserverRegistry&&) noexcept = default;
    ComponentObserverRegistry& operator=(ComponentObserverRegistry&&) noexcept = default;

    ComponentObserverRegistry(const ComponentObserverRegistry&)            = delete;
    ComponentObserverRegistry& operator=(const ComponentObserverRegistry&) = delete;

    // ── Registration ──────────────────────────────────────────────────────────

    /// Register an observer for a specific component type and event.
    /// Returns a handle that can be used to unregister.
    [[nodiscard]] ObserverHandle Register(ComponentTypeId    typeId,
                                          ComponentEvent     event,
                                          ComponentObserverFn callback);

    /// Register an observer for ALL component types and a specific event.
    [[nodiscard]] ObserverHandle RegisterGlobal(ComponentEvent     event,
                                                ComponentObserverFn callback);

    /// Receives the original generation even when an entity is gone at dispatch.
    template<typename T>
    [[nodiscard]] ObserverHandle Observe(ComponentEvent event, std::function<void(EntityHandle)> callback)
    {
        if (!callback) return kInvalidObserverHandle;
        return Subscribe(GetComponentTypeId<T>(), event,
            [fn = std::move(callback)](EntityHandle entity, ComponentTypeId, ComponentEvent) {
                if (entity.IsValid()) fn(entity);
            });
    }

    /// Remove a previously registered observer.
    void Unregister(ObserverHandle handle);

    /// Remove all observers.
    void Clear();

    // ── Dispatch ──────────────────────────────────────────────────────────────

    /// Fire all matching observers for a component event.
    /// Called by the owner of the mutation after it succeeds.
    void Notify(EntityId        entityId,
                ComponentTypeId typeId,
                ComponentEvent  event) const;

    // ── Queries ───────────────────────────────────────────────────────────────

    /// Total number of registered observers.
    [[nodiscard]] std::size_t ObserverCount() const noexcept;

private:
    friend class WorldState;
    using Callback = std::function<void(EntityHandle, ComponentTypeId, ComponentEvent)>;
    struct Entry
    {
        ObserverHandle handle;
        ComponentTypeId type;
        ComponentEvent event;
        Callback callback;

        bool Matches(ComponentTypeId id, ComponentEvent kind) const noexcept
        {
            return event == kind && (type == INVALID_COMPONENT_TYPE || type == id);
        }
    };

    struct Delivery
    {
        EntityHandle entity;
        ComponentTypeId type;
        std::weak_ptr<Entry> observer;
    };

    ObserverHandle Subscribe(ComponentTypeId type, ComponentEvent event, Callback callback);
    void Queue(EntityHandle entity, ComponentTypeId type, ComponentEvent event);
    void BeginDraft(const ComponentObserverRegistry& source);
    void Publish(ComponentObserverRegistry& draft, uint64_t world);
    void Dispatch();

    ObserverHandle m_nextHandle{1};
    std::vector<std::shared_ptr<Entry>> m_observers;
    std::vector<Delivery> m_pending;
    bool m_isDraft{false};
    bool m_dispatching{false};
};

} // namespace SagaEngine::ECS
