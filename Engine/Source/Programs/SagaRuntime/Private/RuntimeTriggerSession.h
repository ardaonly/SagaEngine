// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <SagaEngine/Physics/PhysicsWorld.h>

#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace SagaRuntimeApp
{
class RuntimeWorld;

/// Deterministic overlap-set owner for verified scene trigger components.
class RuntimeTriggerSession
{
public:
    RuntimeTriggerSession(
        RuntimeWorld& world,
        SagaRuntime::Play::ScriptEventBindingDispatcher& dispatcher)
        : world_(world), dispatcher_(dispatcher) {}

    [[nodiscard]] std::vector<SagaRuntime::Play::RuntimeDiagnostic> Tick();
    void Reset() noexcept;
    [[nodiscard]] std::size_t OverlapCount() const noexcept { return overlaps_.size(); }

private:
    using BodyId = SagaEngine::Physics::BodyId;
    struct EntityBodies
    {
        BodyId volume = BodyId::kInvalid;
        BodyId participant = BodyId::kInvalid;
    };
    std::optional<SagaEngine::Physics::PhysicsWorld> physics_;
    std::vector<EntityBodies> bodies_;
    RuntimeWorld& world_;
    SagaRuntime::Play::ScriptEventBindingDispatcher& dispatcher_;
    std::set<std::pair<std::string, std::string>> overlaps_;
};
} // namespace SagaRuntimeApp
