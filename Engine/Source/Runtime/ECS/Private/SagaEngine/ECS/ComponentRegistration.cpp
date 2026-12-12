// SPDX-License-Identifier: MPL-2.0
/// @file ComponentRegistration.cpp
/// @brief Central registration for all standard ECS components.
///
/// Layer  : SagaEngine / ECS
/// Purpose: Every component type used in WorldState must be registered with an
///          explicit, hard-coded uint32_t before any WorldState is created.
///          This file ensures cross-binary determinism: client, server, and
///          sandbox all agree on the same type IDs.
///
/// Thread safety: Register() is mutex-protected for safe concurrent startup.
///
/// IMPORTANT: Never change an existing component ID.  Only add new entries at
///            the end.  Removing a component requires a migration plan for
///            saved WorldState snapshots.

#include "SagaEngine/ECS/StandardComponents.h"

#include "SagaEngine/ECS/ComponentRegistry.h"
#include "SagaEngine/ECS/Components/EntityStateComponent.h"
#include "SagaEngine/ECS/Components/LightComponents.h"
#include "SagaEngine/ECS/Components/TintComponent.h"
#include "SagaEngine/ECS/Components/TransformComponent.h"

#include <mutex>
#include <string_view>

namespace SagaEngine::ECS {

namespace {

template <typename T>
void RegisterOnce(ComponentRegistry& registry, std::string_view name)
{
    if (!registry.IsRegistered<T>()) registry.Register<T>(T::kTypeId, name);
}

} // namespace

void EnsureStandardComponentsRegistered()
{
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    auto& registry = ComponentRegistry::Instance();
    // Core spatial component — required for cell splitting,
    // visibility graph queries, and client interpolation.
    RegisterOnce<TransformComponent>(registry, "TransformComponent");
    // Live scene-entity state shared by gameplay, physics and drawing.
    RegisterOnce<EntityStateComponent>(registry, "EntityStateComponent");
    RegisterOnce<TintComponent>(registry, "TintComponent");
    RegisterOnce<DirectionalLightComponent>(registry, "DirectionalLightComponent");
    RegisterOnce<LocalLightComponent>(registry, "LocalLightComponent");
}

} // namespace SagaEngine::ECS

// Register standard engine components at startup via static initialization.
namespace {

struct StandardComponentRegistrar
{
    StandardComponentRegistrar() { SagaEngine::ECS::EnsureStandardComponentsRegistered(); }
} g_standardComponentRegistrar;

} // anonymous namespace
