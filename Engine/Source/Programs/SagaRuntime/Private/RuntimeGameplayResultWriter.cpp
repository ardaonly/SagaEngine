// SPDX-License-Identifier: MPL-2.0

#include "RuntimeGameplayResultWriter.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"

#include "RuntimeArtifactSession.h"
#include "RuntimeLaunchSession.h"
#include "RuntimePlayEvidence.h"

#include <algorithm>
#include <cmath>

namespace SagaRuntimeApp
{
bool WriteRuntimeGameplayResult(
    const RuntimeGameplayResultContext& context,
    const std::vector<SagaRuntime::Play::RuntimeDiagnostic>& runtimeDiagnostics,
    const std::string& status, const std::string& classification,
    std::uint64_t frames, std::uint64_t actions,
    const nlohmann::json& observed)
{
    using Json = nlohmann::json;
    namespace Play = SagaRuntime::Play;
    Json diagnostics = Json::array();
    for (const auto& diagnostic : runtimeDiagnostics)
        diagnostics.push_back({{"code", diagnostic.code}, {"message", diagnostic.message},
            {"subject", diagnostic.subject}});
    const auto phases = observed.value("challengePhases", Json::array());
    const auto lifecycle = observed.value("collectibleLifecycle", Json::object());
    const auto topology = observed.value("staticTopology", Json::object());
    Play::CanonicalGameplayState state;
    if (!context.scenarioIdentity.empty()) state.scenarioIdentity = context.scenarioIdentity;
    state.completionPoint = classification;
    state.objectiveMatchResult = observed.value("transition", "Incomplete");
    if (!context.packageGenerationId.empty())
        state.packageGenerationId = context.packageGenerationId;
    if (!context.packageGenerationHash.empty())
        state.packageGenerationHash = context.packageGenerationHash;
    if (!context.packageGraphHash.empty()) state.packageGraphHash = context.packageGraphHash;
    if (!context.collectibleImplementation.empty())
        state.activeImplementationIdentity = context.collectibleImplementation;
    if (phases.is_array())
        for (const auto& phase : phases)
            if (phase.is_string()) state.phases.push_back(phase.get<std::string>());
    if (topology.contains("collectibleIds") && topology["collectibleIds"].is_array())
        for (const auto& id : topology["collectibleIds"])
            if (id.is_string()) state.collectibles.push_back(
                {id.get<std::string>(), "Active"});
    const auto score = lifecycle.value("score", lifecycle.value("scoreAfterFirst", -1));
    if (score >= 0) state.score = score;
    state.activeCollectibles = lifecycle.value("activeAfterRespawn",
        static_cast<int>(topology.value("collectibles", 0U)));
    state.pendingRespawns = lifecycle.value("pendingAfterRespawn", 0);
    const auto gameplayBytes = Play::SerializeCanonicalGameplayState(state);
    return RuntimeLaunchSession::WriteJson(context.resultPath,
        {{"canonicalLaunchManifestHash", context.canonicalManifestHash},
         {"canonicalGameplayState", gameplayBytes},
         {"canonicalGameplayStateHash", Play::Sha256Bytes(gameplayBytes)},
         {"crashArtifactPath", nullptr}, {"exitClassification", classification},
         {"exitCode", status == "Succeeded" ? 0 : 1}, {"framesExecuted", frames},
         {"interactionActionCount", actions}, {"logPath", SagaEngine::Core::PathToUtf8(context.logPath)},
         {"observedState", observed}, {"playSessionId", context.playSessionId},
         {"runtimeDiagnostics", diagnostics}, {"schemaVersion", 1},
         {"startupDiagnostics", Json::array()}, {"status", status},
         {"shutdownClassification", classification == "GracefulStop" ?
             "GracefulStop" : (status == "Succeeded" ? "Clean" : "StartupFailure")}});
}

using Json = nlohmann::json;
namespace Play = SagaRuntime::Play;

RuntimeHostResult WriteRuntimeFailure(const RuntimeGameplayResultContext& context,
    std::vector<Play::RuntimeDiagnostic>& diagnostics, const RuntimePlayError& error)
{
    if (error.appendDiagnostic) diagnostics.push_back({error.code, error.message, {}});
    if (!context.resultPath.empty())
        static_cast<void>(WriteRuntimeGameplayResult(context, diagnostics, "Failed",
            error.classification, 0, 0, Json::object()));
    return {false, 1, error.code, error.message};
}

namespace
{
bool GraphicalChallengeAccepted(const RuntimePlayArtifacts& artifacts, const Json& uiStateEvidence)
{
    const auto uiEvidenceMatches = [&](const std::size_t index,
        std::string_view phase, std::string_view document)
    {
        if (index >= uiStateEvidence.size()) return false;
        const auto& evidence = uiStateEvidence[index];
        if (evidence.value("phase", std::string{}) != phase ||
            evidence.value("drawCallCount", 0U) == 0U ||
            !evidence.contains("visibleDocuments") ||
            !evidence["visibleDocuments"].is_array() ||
            evidence["visibleDocuments"].size() != 1)
            return false;
        return evidence["visibleDocuments"].front().get<std::string>() ==
            document;
    };
    const auto visibilityDocumentFor = [&](std::string_view phase)
    {
        if (!artifacts.ui) return std::string{};
        const auto found = std::find_if(
            artifacts.ui->documents.begin(),
            artifacts.ui->documents.end(),
            [&](const auto& document)
            {
                return std::find(document.visibilityEqualsAny.begin(),
                    document.visibilityEqualsAny.end(), phase) !=
                    document.visibilityEqualsAny.end();
            });
        return found == artifacts.ui->documents.end()
            ? std::string{} : found->documentId;
    };
    return
        uiStateEvidence.size() == 4 &&
        uiEvidenceMatches(0, "PreStart",
            visibilityDocumentFor("PreStart")) &&
        uiEvidenceMatches(1, "Running",
            visibilityDocumentFor("Running")) &&
        uiEvidenceMatches(2, "Won", visibilityDocumentFor("Won")) &&
        uiEvidenceMatches(3, "PreStart",
            visibilityDocumentFor("PreStart"));
}

Json OwnershipJson(const RuntimeGameplayOwnershipCounters& counters)
{
    return {{"activeTriggerOverlaps", counters.activeTriggerOverlaps},
            {"runtimeEntities", counters.runtimeEntities},
            {"scriptInstances", counters.scriptInstances},
            {"stateKeys", counters.stateKeys},
            {"triggerBindings", counters.triggerBindings}};
}
} // namespace

RuntimeHostResult FinishRuntimePlay(const RuntimeGameplayResultContext& context,
    const std::vector<Play::RuntimeDiagnostic>& diagnostics,
    const RuntimePlayArtifacts& artifacts, const RuntimePlayEvidence& proof,
    std::uint64_t actions, std::uint64_t ticks, bool headless, bool smokeInteractions)
{
    const auto staticInputActionCount = artifacts.input.actions.size() + artifacts.input.interactions.size();
    const auto staticUiBindingCount = artifacts.ui
        ? artifacts.ui->prompts.size() +
              artifacts.ui->textBindings.size() +
              artifacts.ui->progressBindings.size() +
              artifacts.ui->inputLabelBindings.size()
        : 0U;
    const bool transitioned = proof.observedHeights.size() == 3 &&
        proof.observedHeights[0] < proof.observedHeights[1] &&
        std::abs(proof.observedHeights[0] - proof.observedHeights[2]) < 0.01;
    const bool challengeAccepted = proof.timeoutConfigurationScenario
        ? proof.observedPhases.size() == 4 &&
            proof.observedPhases[0] == "PreStart" &&
            proof.observedPhases[1] == "Running" &&
            proof.observedPhases[2] == "Timeout" &&
            proof.observedPhases[3] == "PreStart"
        : proof.observedPhases.size() == 6 &&
            proof.observedPhases[0] == "PreStart" &&
            proof.observedPhases[1] == "Running" &&
            proof.observedPhases[2] == "Won" &&
            proof.observedPhases[3] == "PreStart" &&
            proof.observedPhases[4] == "Timeout" &&
            proof.observedPhases[5] == "PreStart";
    const bool graphicalChallengeAccepted = GraphicalChallengeAccepted(artifacts, proof.uiStateEvidence);
    const bool smokeAccepted = proof.challengeMicrogame
        ? (headless
            ? challengeAccepted && proof.restartCyclesPassed &&
                proof.restartCycleCount == 50 &&
                proof.restartCyclesWithScheduledRespawn == 50
            : graphicalChallengeAccepted)
        : transitioned;
    const Json observed = {{"drawCount", proof.drawCount}, {"entityId", proof.observedEntityId},
        {"evidenceCaptures", proof.evidenceCaptures},
        {"uiStateEvidence", proof.uiStateEvidence},
        {"meaningfulRendererPixels", proof.renderEvidence}, {"positionY", proof.observedHeights},
        {"promptText", proof.observedPrompts},
        {"authoredConfiguration", proof.authoredChallengeConfiguration},
        {"challengePhases", proof.observedPhases},
        {"collectibleLifecycle", proof.collectibleLifecycleEvidence},
        {"restartCycles", {
            {"completed", proof.restartCycleCount},
            {"passed", proof.restartCyclesPassed},
            {"scheduledRespawnCycles",
                proof.restartCyclesWithScheduledRespawn}}},
        {"liveOwnershipCounters", {
            {"baseline", OwnershipJson(proof.liveOwnershipBaseline)},
            {"final", OwnershipJson(proof.liveOwnershipFinal)}}},
        {"pendingTransientState", {
            {"baselineCollectibleRespawns",
                proof.liveOwnershipBaseline.pendingCollectibleRespawns},
            {"finalCollectibleRespawns",
                proof.liveOwnershipFinal.pendingCollectibleRespawns}}},
        {"staticTopology", {
            {"collectibles", proof.collectibleEntityIds.size()},
            {"collectibleIds", proof.collectibleEntityIds},
            {"inputActions", staticInputActionCount},
            {"uiArtifactBindings", staticUiBindingCount}}},
        {"scene", artifacts.scene.artifactId},
        {"sceneChanges", proof.sceneChanges},
        {"simulationTicks", ticks},
        {"transition", proof.challengeMicrogame
            ? (headless
                ? (challengeAccepted
                    ? (proof.timeoutConfigurationScenario
                        ? "ChallengeTimeoutConfigurationAccepted"
                        : "ChallengeAccepted")
                    : "Incomplete")
                : (graphicalChallengeAccepted
                    ? "ChallengeUiAccepted" : "Incomplete"))
            : (transitioned ? "ClosedOpenClosed" : "Incomplete")}};
    // Ordinary Play sessions do not capture pixels or run scripted interactions.
    const bool failed = smokeInteractions && (!smokeAccepted || (!headless && !proof.renderEvidence));
    if (!context.resultPath.empty())
        static_cast<void>(WriteRuntimeGameplayResult(context, diagnostics,
            failed ? "Failed" : "Succeeded",
            failed ? "ObservedStateMismatch" : (proof.gracefulStop ? "GracefulStop" : "Completed"),
            proof.frames, actions, observed));
    if (failed)
        return {false, 1, "Runtime.Play.ObservedStateMismatch",
            "Script-driven transform did not complete closed/open/closed transitions."};
    return {true, 0, {}, "Runtime Play completed successfully."};
}

} // namespace SagaRuntimeApp
