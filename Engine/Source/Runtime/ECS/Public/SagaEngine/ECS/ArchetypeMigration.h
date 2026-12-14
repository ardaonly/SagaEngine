// SPDX-License-Identifier: MPL-2.0
/// @file ArchetypeMigration.h
/// @brief Immediate and deferred structural edits to a single WorldState.

#pragma once

#include "SagaEngine/ECS/WorldState.h"

#include <functional>
#include <type_traits>
#include <utility>

namespace SagaEngine::ECS
{

enum class MigrationResult : uint8_t
{
    Success,
    EntityNotFound,
    AlreadyHasComponent,
    DoesNotHaveComponent,
    InvalidComponent,
    MissingDefault
};

[[nodiscard]] inline const char* MigrationResultToString(MigrationResult result) noexcept
{
    switch (result)
    {
        case MigrationResult::Success:              return "Success";
        case MigrationResult::EntityNotFound:       return "EntityNotFound";
        case MigrationResult::AlreadyHasComponent:  return "AlreadyHasComponent";
        case MigrationResult::DoesNotHaveComponent: return "DoesNotHaveComponent";
        case MigrationResult::InvalidComponent:     return "InvalidComponent";
        case MigrationResult::MissingDefault:       return "MissingDefault";
    }
    return "Unknown";
}

/// Called after this migrator commits an edit. Signatures are valid during the call.
using OnMigrationFn = std::function<void(EntityId, const Archetype&, const Archetype&)>;

class ArchetypeMigrator final
{
public:
    explicit ArchetypeMigrator(WorldState& world) noexcept : m_world(world) {}

    ArchetypeMigrator(const ArchetypeMigrator&) = delete;
    ArchetypeMigrator& operator=(const ArchetypeMigrator&) = delete;

    /// Numeric adds use the registered component's C++ default value.
    [[nodiscard]] MigrationResult AddComponent(EntityHandle entity, ComponentTypeId type);
    [[nodiscard]] MigrationResult RemoveComponent(EntityHandle entity, ComponentTypeId type);

    template<typename T>
    [[nodiscard]] MigrationResult AddComponent(EntityHandle entity, const std::type_identity_t<T>& value)
    {
        return Apply(entity, ComponentRegistry::Instance().TryGetId<T>(), Operation::Add, Bytes(value));
    }

    void EnqueueAdd(EntityHandle entity, ComponentTypeId type);
    void EnqueueRemove(EntityHandle entity, ComponentTypeId type);

    template<typename T>
    void EnqueueAdd(EntityHandle entity, const std::type_identity_t<T>& value)
    {
        Enqueue(entity, ComponentRegistry::Instance().TryGetId<T>(), Bytes(value));
    }

    /// Apply the current batch in submission order. Observer requests wait for the next flush.
    [[nodiscard]] uint32_t FlushDeferred();
    void ClearDeferred() noexcept { m_deferred.clear(); m_values.clear(); }
    [[nodiscard]] std::size_t DeferredCount() const noexcept { return m_deferred.size(); }
    void SetOnMigration(OnMigrationFn fn) { m_onMigration = std::move(fn); }

private:
    enum class Operation : uint8_t { Add, Remove };
    struct Request
    {
        EntityHandle entity;
        ComponentTypeId type;
        Operation operation;
        std::size_t offset{};
        std::size_t size{};
    };

    template<typename T>
    static std::span<const uint8_t> Bytes(const T& value) noexcept
    {
        static_assert(std::is_trivially_copyable_v<T>);
        return {reinterpret_cast<const uint8_t*>(&value), sizeof(T)};
    }

    void Enqueue(EntityHandle entity, ComponentTypeId type, std::span<const uint8_t> value);
    MigrationResult Apply(EntityHandle entity, ComponentTypeId type, Operation op,
                          std::span<const uint8_t> value = {});

    WorldState& m_world;
    std::vector<Request> m_deferred;
    std::vector<uint8_t> m_values;
    OnMigrationFn m_onMigration;
};

} // namespace SagaEngine::ECS
