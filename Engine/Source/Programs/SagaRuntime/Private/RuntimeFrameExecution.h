// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "RuntimeHost.h"

#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <optional>
#include <string_view>
#include <vector>

namespace SagaRuntimeApp
{
class RuntimeScriptWorld;
class RuntimeStateStore;
class RuntimeGameplaySession;
class RuntimePhysicsSession;
class RuntimeScriptInputPort;
class RuntimeExitPort;
class RuntimeRenderSession;
struct RuntimePlayArtifacts;
struct RuntimePlayEvidence;
struct RuntimeUiBinding;

/// Both adapters borrow one simulation. No window or render resources in headless Play.
struct RuntimeFrameExecution final
{
    const SagaRuntime::Play::ResolvedLocalLaunchEnvelope& envelope;
    const RuntimePlayArtifacts& artifacts;
    RuntimeScriptWorld& world;
    RuntimeStateStore& stateStore;
    RuntimeGameplaySession& gameplay;
    RuntimePhysicsSession& physics;
    SagaRuntime::Play::ScriptActionBindingDispatcher& dispatcher;
    const RuntimeUiBinding& binding;
    RuntimePlayEvidence& proof;
    bool smokeInteractions;

    [[nodiscard]] std::optional<RuntimePlayError> RunHeadless();
    [[nodiscard]] std::optional<RuntimePlayError> RunGraphical(
        std::vector<SagaRuntime::Play::RuntimeDiagnostic>& diagnostics,
        RuntimeScriptInputPort& inputPort, const RuntimeExitPort& exitPort,
        SagaRuntime::Play::ScriptEventBindingDispatcher& eventDispatcher);

private:
    [[nodiscard]] bool Tick(int count);
    [[nodiscard]] bool DispatchChallengeAction(std::string_view action);
    [[nodiscard]] bool CollectRound();
    [[nodiscard]] std::optional<RuntimePlayError> CheckRespawns(int scoreAfterFirst);
    [[nodiscard]] std::optional<RuntimePlayError> CheckCollection();
    [[nodiscard]] std::optional<RuntimePlayError> RunChallengeSmoke();
    void CheckRestartCycles();
    [[nodiscard]] std::optional<RuntimePlayError> PositionParticipant();
};

} // namespace SagaRuntimeApp
