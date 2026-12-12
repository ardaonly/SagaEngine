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
///
/// Engine components use IDs 1 to 999 (ComponentRegistry::kLastEngineComponentId);
/// a new one takes the next free ID here and in ComponentRegistration.cpp.
/// Components outside the engine (tests, samples, game code) use 1000 and up.
void EnsureStandardComponentsRegistered();

} // namespace SagaEngine::ECS
