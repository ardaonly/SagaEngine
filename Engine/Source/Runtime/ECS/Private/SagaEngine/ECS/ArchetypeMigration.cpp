// SPDX-License-Identifier: MPL-2.0
/// @file ArchetypeMigration.cpp
/// @brief Apply component changes through WorldState and report signature changes.

#include "SagaEngine/ECS/ArchetypeMigration.h"
#include "SagaEngine/Core/Profiling/ProfilerMacros.h"

#include <array>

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
        std::array<uint8_t, 128> local;
        std::vector<uint8_t> large;
        const auto size = info->size;
        if (size > local.size()) large.resize(size);
        auto* defaults = large.empty() ? local.data() : large.data();
        info->writeDefault(defaults);
        return Apply(entity, type, op, {defaults, size});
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

void ArchetypeMigrator::Enqueue(EntityHandle entity, ComponentTypeId type, std::span<const uint8_t> value)
{
    // offsets stay valid when the next value grows the batch
    const auto offset = m_values.size();
    m_values.insert(m_values.end(), value.begin(), value.end());
    try
    {
        m_deferred.push_back({entity, type, Operation::Add, offset, value.size()});
    }
    catch (...)
    {
        m_values.resize(offset);
        throw;
    }
}

void ArchetypeMigrator::EnqueueAdd(EntityHandle entity, ComponentTypeId type)
{
    m_deferred.push_back({entity, type, Operation::Add});
}

void ArchetypeMigrator::EnqueueRemove(EntityHandle entity, ComponentTypeId type)
{
    m_deferred.push_back({entity, type, Operation::Remove});
}

uint32_t ArchetypeMigrator::FlushDeferred()
{
    SAGA_PROFILE_BLOCK("ECS.Migration.Flush");
    if (m_deferred.empty()) return 0;
    std::vector<Request> batch;
    std::vector<uint8_t> values;
    batch.swap(m_deferred);
    values.swap(m_values);
    uint32_t applied = 0;
    for (const auto& request : batch)
    {
        const auto value = std::span<const uint8_t>(values).subspan(request.offset, request.size);
        if (Apply(request.entity, request.type, request.operation, value) == MigrationResult::Success)
            ++applied;
    }

    // an observer can already have queued the next batch
    if (m_deferred.empty())
    {
        batch.clear();
        values.clear();
        batch.swap(m_deferred);
        values.swap(m_values);
    }
    return applied;
}

} // namespace SagaEngine::ECS
