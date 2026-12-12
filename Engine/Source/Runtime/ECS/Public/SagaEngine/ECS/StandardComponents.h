// SPDX-License-Identifier: MPL-2.0
/// @file StandardComponents.h
/// @brief Registers the engine's standard WorldState components.

#pragma once

namespace SagaEngine::ECS {

/// Registers every standard engine component (TransformComponent,
/// EntityStateComponent, TintComponent and the light components) with its
/// fixed type id. Components that are already registered are left as they
/// are, so calling it more than once, or after a test registered one of
/// them, is safe. Call it before creating entities that use them.
void EnsureStandardComponentsRegistered();

} // namespace SagaEngine::ECS
