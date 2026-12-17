// SPDX-License-Identifier: MPL-2.0
/// @file SystemCommandBuffer.h
/// @brief Declared component access and deferred edits for a single system invocation.

#pragma once

#include "SagaEngine/ECS/WorldState.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace SagaEngine::ECS {

class SystemAccess
{
public:
    template<typename... Ts>
    SystemAccess& Reads()
    {
        (reads_.push_back(GetComponentTypeId<Ts>()), ...);
        return *this;
    }

    /// Write access includes reading the same component.
    template<typename... Ts>
    SystemAccess& Writes()
    {
        (writes_.push_back(GetComponentTypeId<Ts>()), ...);
        return *this;
    }

    /// Creation, destruction and hierarchy edits require an exclusive batch.
    SystemAccess& Structural() noexcept { structural_ = true; return *this; }

    [[nodiscard]] bool ConflictsWith(const SystemAccess& other) const noexcept;

private:
    friend class SystemCommandBuffer;
    bool structural_{};
    std::vector<ComponentTypeId> reads_;
    std::vector<ComponentTypeId> writes_;

    [[nodiscard]] bool Allows(ComponentTypeId type, bool write) const noexcept;
};

/// Reads see the world at batch start. Commands are applied in issue order on the simulation thread.
class SystemCommandBuffer final
{
public:
    SystemCommandBuffer(const SystemCommandBuffer&) = delete;
    SystemCommandBuffer& operator=(const SystemCommandBuffer&) = delete;

    template<typename T>
    [[nodiscard]] const T* Get(EntityHandle entity) const
    {
        Require<T>(false);
        return world_.GetComponent<T>(entity);
    }

    template<typename... Ts>
    [[nodiscard]] std::vector<EntityHandle> Query() const
    {
        (Require<Ts>(false), ...);
        return world_.Query<Ts...>();
    }

    /// Set adds a missing component or replaces its current value.
    template<typename T>
    void Set(EntityHandle entity, T value)
    {
        Require<T>(true);
        Check(entity);
        commands_.emplace_back([entity, value](WorldState& draft, Replacements* writes) {
            if (writes)
            {
                if constexpr (std::is_empty_v<T>) return draft.HasTag<T>(entity);
                return draft.PrepareReplacement(entity, GetComponentTypeId<T>(),
                    {reinterpret_cast<const uint8_t*>(std::addressof(value)), sizeof(T)}, *writes);
            }
            const auto target = Resolve(draft, entity);
            if (!target.IsValid()) return false;
            Put(draft, target, value);
            return true;
        });
    }

    template<typename T>
    void Remove(EntityHandle entity)
    {
        Require<T>(true);
        Check(entity);
        QueueEdit([entity](WorldState& draft) {
            const auto target = Resolve(draft, entity);
            if (!draft.HasComponent<T>(target)) return false;
            draft.RemoveComponent<T>(target);
            return true;
        });
    }

    template<typename... Ts>
    void Create(Ts... components)
    {
        RequireStructural();
        QueueEdit([components...](WorldState& draft) {
            const auto entity = draft.CreateEntity();
            (Put(draft, entity, components), ...);
            return true;
        });
    }

    void Destroy(EntityHandle entity);
    void DestroySubtree(EntityHandle root);
    void SetParent(EntityHandle child, EntityHandle parent, ReparentMode mode = ReparentMode::KeepLocal);
    void ClearParent(EntityHandle child, ReparentMode mode = ReparentMode::KeepLocal);

private:
    friend class ParallelSystemExecutor;
    // a non-null list only collects spans into the recorded commands
    // the executor keeps those commands alive until the batch is published
    using Replacements = std::vector<WorldState::Replacement>;
    using Command = std::function<bool(WorldState&, Replacements*)>;

    template<typename Edit>
    void QueueEdit(Edit edit)
    {
        commands_.emplace_back([edit = std::move(edit)](WorldState& draft, Replacements* writes) {
            return !writes && edit(draft);
        });
    }

    SystemCommandBuffer(const WorldState& world, const SystemAccess& access, std::vector<Command>& commands)
        : world_(world), access_(access), commands_(commands) {}

    template<typename T>
    void Require(bool write) const
    {
        if (!access_.Allows(GetComponentTypeId<T>(), write))
            throw std::logic_error("Undeclared system component access");
    }

    template<typename T>
    static void Put(WorldState& world, EntityHandle entity, const T& value)
    {
        if constexpr (std::is_empty_v<T>)
        {
            if (!world.HasTag<T>(entity) && !world.AddTag<T>(entity))
                throw std::logic_error("Invalid tag");
        }
        else world.AddComponent<T>(entity, value);
    }

    void RequireStructural() const;
    void Check(EntityHandle entity) const;
    static EntityHandle Resolve(const WorldState& draft, EntityHandle entity);

    const WorldState& world_;
    const SystemAccess& access_;
    std::vector<Command>& commands_;
};

} // namespace SagaEngine::ECS
