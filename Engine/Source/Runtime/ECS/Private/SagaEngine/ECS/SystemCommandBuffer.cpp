// SPDX-License-Identifier: MPL-2.0
/// @file SystemCommandBuffer.cpp
/// @brief Access conflicts and generation-safe structural commands.

#include "SagaEngine/ECS/SystemCommandBuffer.h"

namespace SagaEngine::ECS {

bool SystemAccess::Allows(ComponentTypeId type, bool write) const noexcept
{
    return structural_ || std::find(writes_.begin(), writes_.end(), type) != writes_.end() ||
           (!write && std::find(reads_.begin(), reads_.end(), type) != reads_.end());
}

bool SystemAccess::ConflictsWith(const SystemAccess& other) const noexcept
{
    if (structural_ || other.structural_) return true;
    for (auto type : writes_)
        if (other.Allows(type, false)) return true;
    for (auto type : reads_)
        if (other.Allows(type, true)) return true;
    return false;
}

void SystemCommandBuffer::RequireStructural() const
{
    if (!access_.structural_) throw std::logic_error("Structural system access required");
}

void SystemCommandBuffer::Check(EntityHandle entity) const
{
    if (!world_.IsValid(entity)) throw std::logic_error("Stale or foreign entity in system command");
}

EntityHandle SystemCommandBuffer::Resolve(const WorldState& draft, EntityHandle entity)
{
    // the draft has its own world id but dont follow a recycled slot
    const auto target = draft.Resolve(entity.id);
    return target.version == entity.version ? target : EntityHandle{};
}

void SystemCommandBuffer::Destroy(EntityHandle entity)
{
    RequireStructural();
    Check(entity);
    commands_.push_back([entity](WorldState& draft) {
        return draft.DestroyEntity(Resolve(draft, entity));
    });
}

void SystemCommandBuffer::DestroySubtree(EntityHandle root)
{
    RequireStructural();
    Check(root);
    commands_.push_back([root](WorldState& draft) {
        return draft.DestroySubtree(Resolve(draft, root));
    });
}

void SystemCommandBuffer::SetParent(EntityHandle child, EntityHandle parent, ReparentMode mode)
{
    RequireStructural();
    Check(child);
    Check(parent);
    commands_.push_back([=](WorldState& draft) {
        return draft.SetParent(Resolve(draft, child), Resolve(draft, parent), mode);
    });
}

void SystemCommandBuffer::ClearParent(EntityHandle child, ReparentMode mode)
{
    RequireStructural();
    Check(child);
    commands_.push_back([=](WorldState& draft) {
        return draft.ClearParent(Resolve(draft, child), mode);
    });
}

} // namespace SagaEngine::ECS
