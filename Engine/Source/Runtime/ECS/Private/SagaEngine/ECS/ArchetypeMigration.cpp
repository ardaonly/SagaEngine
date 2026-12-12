// SPDX-License-Identifier: MPL-2.0
/// @file ArchetypeMigration.cpp
/// @brief Apply component changes through WorldState and report signature changes.

#include "SagaEngine/ECS/ArchetypeMigration.h"

namespace SagaEngine::ECS
{

MigrationResult ArchetypeMigrator::AddComponent(EntityHandle entity, ComponentTypeId type)
{
    return Apply(entity, type, Operation::Add);
}

MigrationResult ArchetypeMigrator::RemoveComponent(EntityHandle entity, ComponentTypeId type)
{
    return Apply(entity, type, Operation::Remove);
}

MigrationResult ArchetypeMigrator::Apply(EntityHandle entity, ComponentTypeId type,
                                          Operation op, std::span<const uint8_t> value)
{
    // the id might already belong to someone else by the time we flush
    if (!m_world.IsValid(entity))
        return MigrationResult::EntityNotFound;
    const auto* info = ComponentRegistry::Instance().Find(type);
    const auto* block = m_world.GetBlock(type);
    if (!info || (block && !block->Matches(info)))
        return MigrationResult::InvalidComponent;

    const bool present = block && block->entityToSlot.contains(entity.id);
    if (op == Operation::Add && present)
        return MigrationResult::AlreadyHasComponent;
    if (op == Operation::Remove && !present)
        return MigrationResult::DoesNotHaveComponent;

    if (op == Operation::Add && value.empty())
    {
        if (!info->writeDefault)
            return MigrationResult::MissingDefault;
        std::vector<uint8_t> defaults(info->size);
        info->writeDefault(defaults.data());
        return Apply(entity, type, op, defaults);
    }

    const auto before = m_onMigration ? m_world.GetArchetype(entity) : std::nullopt;
    if (op == Operation::Add)
    {
        if (!m_world.WriteComponentRaw(entity.id, type, value))
            return MigrationResult::InvalidComponent;
    }
    else
    {
        m_world.RemoveComponentRaw(entity.id, type);
    }

    if (before)
    {
        const auto after = m_world.GetArchetype(entity);
        m_onMigration(entity.id, *before, *after);
    }
    return MigrationResult::Success;
}

void ArchetypeMigrator::EnqueueAdd(EntityHandle entity, ComponentTypeId type)
{
    m_deferred.push_back({entity, type, Operation::Add, {}});
}

void ArchetypeMigrator::EnqueueRemove(EntityHandle entity, ComponentTypeId type)
{
    m_deferred.push_back({entity, type, Operation::Remove, {}});
}

uint32_t ArchetypeMigrator::FlushDeferred()
{
    std::vector<Request> batch;
    batch.swap(m_deferred);

    uint32_t applied = 0;
    for (const auto& request : batch)
        if (Apply(request.entity, request.type, request.operation, request.value) == MigrationResult::Success)
            ++applied;
    return applied;
}

} // namespace SagaEngine::ECS
