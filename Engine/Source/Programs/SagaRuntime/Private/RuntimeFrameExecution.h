// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "RuntimeHost.h"

#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace SagaRuntimeApp
{
class RuntimeWorld;
class RuntimeStateStore;
class RuntimeGameplaySession;
class RuntimePhysicsSession;
class RuntimeScriptInputPort;
class RuntimeControlPort;
class RuntimeNetSession;
class RuntimeRenderSession;
struct RuntimePlayArtifacts;
struct RuntimePlayEvidence;
struct RuntimeUiBinding;
class RuntimeAudioSession;
class RuntimeCameraRig;
class RuntimeGraphics;
class RuntimeSubscenes;

/// Both adapters borrow one simulation and run one scene: they return when
/// the game ends or moves to another scene. No window or render resources in
/// headless Play.
struct RuntimeFrameExecution final
{
    const SagaRuntime::Play::ResolvedLocalLaunchEnvelope& envelope;
    const RuntimePlayArtifacts& artifacts;
    RuntimeWorld& world;
    RuntimeStateStore& stateStore;
    RuntimeGameplaySession& gameplay;
    RuntimePhysicsSession& physics;
    SagaRuntime::Play::ScriptActionBindingDispatcher& dispatcher;
    const RuntimeUiBinding& binding;
    RuntimePlayEvidence& proof;
    bool smokeInteractions;
    const RuntimeControlPort& controlPort;
    const RuntimeNetSession& net;
    bool firstScene;
    /// This run's graphics options. Evidence runs keep the defaults.
    RuntimeGraphicsOptions graphics{};
    /// The game's sounds, heard from the camera; none in tests.
    RuntimeAudioSession* audio = nullptr;
    /// What scripts ask of the camera; none in tests.
    RuntimeCameraRig* camera = nullptr;
    /// What scripts ask of the graphics; none in tests.
    RuntimeGraphics* look = nullptr;
    /// The scenes that play inside this one; none in tests.
    RuntimeSubscenes* subscenes = nullptr;

    [[nodiscard]] std::optional<RuntimePlayError> RunHeadless();
    /// Opens the window into an empty session; a later scene draws in it.
    [[nodiscard]] std::optional<RuntimePlayError> RunGraphical(
        std::unique_ptr<RuntimeRenderSession>& session,
        std::vector<SagaRuntime::Play::RuntimeDiagnostic>& diagnostics,
        RuntimeScriptInputPort& inputPort,
        SagaRuntime::Play::ScriptEventBindingDispatcher& eventDispatcher);

private:
    /// A script, or the server this player follows, asked for another scene.
    [[nodiscard]] bool SceneChangeWaiting() const;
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
