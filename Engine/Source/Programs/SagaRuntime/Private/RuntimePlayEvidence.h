// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "RuntimeGameplaySession.h"
#include "RuntimeUiSession.h"

#include <nlohmann/json.hpp>

namespace SagaRuntimeApp
{
struct RuntimePlayArtifacts;
class RuntimeRenderSession;

/// Per-play observations. Own IDs and values, never iterators into the mutable world.
struct RuntimePlayEvidence final
{
    RuntimePlayEvidence(const RuntimePlayArtifacts& artifacts, const RuntimeWorld& world);
    void Record(RuntimeWorld& world, const RuntimeStateStore& stateStore,
        const RuntimeUiBinding& binding, const SagaRuntime::Play::RuntimeInputMapArtifact& input);
    void RecordPhase(const RuntimeStateStore& stateStore, SagaEngine::Scripting::ScriptEntityHandle entity);
    [[nodiscard]] std::size_t PendingRespawns(const RuntimeStateStore& stateStore,
        SagaEngine::Scripting::ScriptEntityHandle entity) const;
    void RecordUi(const RuntimeUiSession& ui, const RuntimeStateStore& stateStore,
        SagaEngine::Scripting::ScriptEntityHandle entity);
    void RecordCaptures(const RuntimeRenderSession& render, const std::string& capturePrefix,
        const SagaRuntime::Play::ResolvedLocalLaunchEnvelope& envelope,
        const RuntimePlayArtifacts& artifacts,
        std::vector<SagaRuntime::Play::RuntimeDiagnostic>& diagnostics);

    std::uint64_t frames = 0;
    bool gracefulStop = false;
    /// How often the game moved to another scene before this one.
    std::uint64_t sceneChanges = 0;
    std::string observedEntityId;
    std::vector<double> observedHeights;
    std::vector<std::string> observedPrompts;
    std::vector<std::string> observedPhases;

    bool challengeMicrogame = false;
    std::string challengeBehaviorId;
    std::string challengePhaseKey;
    std::vector<std::string> collectibleEntityIds;
    std::string participantEntityId;
    nlohmann::json authoredChallengeConfiguration = nlohmann::json::object();
    double authoredDuration = 60.0;
    int authoredTarget = 100;
    bool timeoutConfigurationScenario = false;
    nlohmann::json collectibleLifecycleEvidence = nlohmann::json::object();
    std::size_t restartCycleCount = 0;
    std::size_t restartCyclesWithScheduledRespawn = 0;
    bool restartCyclesPassed = true;
    RuntimeGameplayOwnershipCounters liveOwnershipBaseline;
    RuntimeGameplayOwnershipCounters liveOwnershipFinal;

    bool renderEvidence = false;
    std::size_t drawCount = 0;
    nlohmann::json evidenceCaptures = nlohmann::json::array();
    nlohmann::json uiStateEvidence = nlohmann::json::array();
};

} // namespace SagaRuntimeApp
