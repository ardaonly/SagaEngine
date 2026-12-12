// SPDX-License-Identifier: MPL-2.0
/// @file ComponentRegistry.h
/// @brief Deterministic component type ID registry for cross-binary ECS serialization.
///
/// Components use the same explicit ID in each binary. Register types before
/// creating worlds that store them.
///
/// ID ranges (never change an ID once it is used):
///   1 - 999     engine components, registered by
///               ECS::EnsureStandardComponentsRegistered() (StandardComponents.h):
///               1 TransformComponent, 2 EntityStateComponent, 3 TintComponent,
///               4 DirectionalLightComponent, 5 LocalLightComponent.
///   1000 and up everything else: tests, samples, sandbox scenarios and game
///               code. A component outside the engine must never take an ID
///               below 1000, so it can never collide with an engine component.
///
/// Usage pattern (one registration .cpp per project):
///   SAGA_REGISTER_COMPONENT(HealthComponent,    1001);
///   SAGA_REGISTER_COMPONENT(VelocityComponent,  1002);
///
/// Thread safety: Register() is mutex-protected for safe concurrent startup.
///               GetId() is read-only after startup — safe for concurrent reads.

#pragma once

#include "SagaEngine/ECS/Component.h"
#include "SagaEngine/Core/Log/Log.h"

#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <typeindex>
#include <unordered_map>
#include <utility>

namespace SagaEngine::ECS {

struct ComponentMetadata
{
    std::type_index type;
    std::size_t size;
    std::size_t alignment;
    std::string name;
    void (*writeDefault)(uint8_t*) = nullptr;
};

/// Deterministic, explicit component type ID registry.
///
/// All component types used in WorldState must be registered once at startup
/// via Register<T>() before any simulation begins. Attempting to retrieve the
/// ID of an unregistered type is a hard error — it surfaces the bug immediately
/// rather than silently producing a wrong ID.
class ComponentRegistry
{
public:
    /// Highest ID reserved for engine components; others start above it.
    static constexpr ComponentTypeId kLastEngineComponentId = 999;

    /// Return the process-wide singleton registry.
    [[nodiscard]] static ComponentRegistry& Instance() noexcept;

    ComponentRegistry(const ComponentRegistry&) = delete;
    ComponentRegistry& operator=(const ComponentRegistry&) = delete;

    // ─── Registration ─────────────────────────────────────────────────────────

    /// Register component type T with a stable, explicit ID.
    ///
    /// @tparam T    Component struct. Must be trivially copyable for serialization.
    /// @param  id   Stable ID, unique across all registered types.
    /// @param  name Human-readable name for logs and diagnostics.
    /// @throws std::logic_error on ID or type collision.
    template<typename T>
    void Register(ComponentTypeId id, std::string_view name);

    // ─── Lookup ───────────────────────────────────────────────────────────────

    /// Return the registered ID for component type T.
    ///
    /// @throws std::logic_error if T has not been registered.
    template<typename T>
    [[nodiscard]] ComponentTypeId GetId() const;

    /// Return the registered ID for a runtime type_index.
    ///
    /// @throws std::logic_error if the type has not been registered.
    [[nodiscard]] ComponentTypeId GetId(std::type_index type) const;

    /// Returns INVALID_COMPONENT_TYPE if T has no registration.
    template<typename T>
    [[nodiscard]] ComponentTypeId TryGetId() const noexcept
    {
        return TryGetId(typeid(T));
    }

    /// Metadata remains valid until test teardown calls Reset().
    [[nodiscard]] const ComponentMetadata* Find(ComponentTypeId id) const noexcept;

    /// Byte size of a registered component, or zero for an unknown ID.
    [[nodiscard]] std::size_t GetSize(ComponentTypeId id) const noexcept;

    /// Return the human-readable name for a type ID, or "<unknown>".
    [[nodiscard]] std::string_view GetName(ComponentTypeId id) const noexcept;

    // ─── Predicates ───────────────────────────────────────────────────────────

    /// Return true if type T has been registered.
    template<typename T>
    [[nodiscard]] bool IsRegistered() const noexcept;

    /// Return true if the given numeric ID is already taken.
    [[nodiscard]] bool IsIdTaken(ComponentTypeId id) const noexcept;

    // ─── Maintenance ──────────────────────────────────────────────────────────

    /// Remove all registrations. Intended for unit-test teardown only.
    void Reset() noexcept;

private:
    ComponentRegistry() = default;

    void RegisterType(ComponentTypeId id, ComponentMetadata metadata);
    [[nodiscard]] ComponentTypeId TryGetId(std::type_index type) const noexcept;

    mutable std::mutex m_mutex;
    std::unordered_map<std::type_index, ComponentTypeId> m_typeToId;
    std::unordered_map<ComponentTypeId, ComponentMetadata> m_components;
};

// ─── Template implementations ─────────────────────────────────────────────────

template<typename T>
void ComponentRegistry::Register(ComponentTypeId id, std::string_view name)
{
    static_assert(std::is_trivially_copyable_v<T>,
        "WorldState components must be trivially copyable for deterministic serialization.");

    ComponentMetadata info{typeid(T), sizeof(T), alignof(T), std::string(name)};
    if constexpr (std::is_default_constructible_v<T>)
    {
        info.writeDefault = [](uint8_t* out) {
            const T value{};
            std::memcpy(out, &value, sizeof(T));
        };
    }
    RegisterType(id, std::move(info));
}

template<typename T>
ComponentTypeId ComponentRegistry::GetId() const
{
    return GetId(typeid(T));
}

template<typename T>
bool ComponentRegistry::IsRegistered() const noexcept
{
    return TryGetId<T>() != INVALID_COMPONENT_TYPE;
}

} // namespace SagaEngine::ECS

// ─── Registration macro ───────────────────────────────────────────────────────

/// Register a component type with a stable ID.
///
/// Place calls in a dedicated ComponentRegistration.cpp, executed before
/// any WorldState is constructed.
///
/// Example:
///   SAGA_REGISTER_COMPONENT(HealthComponent,    1001);
///   SAGA_REGISTER_COMPONENT(VelocityComponent,  1002);
#define SAGA_REGISTER_COMPONENT(Type, Id) \
    ::SagaEngine::ECS::ComponentRegistry::Instance().Register<Type>((Id), #Type)
