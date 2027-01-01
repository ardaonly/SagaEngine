// SPDX-License-Identifier: MPL-2.0

#include "RuntimeFrameExecution.h"

#include "RuntimeArtifactSession.h"
#include "RuntimeLaunchSession.h"
#include "RuntimeNetSession.h"
#include "RuntimePhysicsSession.h"
#include "RuntimePlayEvidence.h"
#include "RuntimeSubscenes.h"

#include <chrono>
#include <cmath>
#include <limits>
#include <thread>

namespace SagaRuntimeApp
{
namespace
{
int IntValue(const std::optional<RuntimeTypedStateSnapshot>& snapshot)
{
    if (!snapshot) return -1;
    const auto* value = std::get_if<std::int32_t>(&snapshot->value);
    return value ? *value : -1;
}
} // namespace

bool RuntimeFrameExecution::SceneChangeWaiting() const
{
    return controlPort.RequestedScene().has_value() || net.PendingScene().has_value();
}

std::optional<RuntimePlayError> RuntimeFrameExecution::RunHeadless()
{
    if (firstScene)
        if (auto error = RuntimeLaunchSession::PublishReady(envelope)) return error;
    if (!smokeInteractions)
    {
        while (!std::filesystem::exists(envelope.stopPath))
        {
            if (!gameplay.AdvanceFrame())
                return RuntimePlayError{"Runtime.Script.UpdateFailed",
                    "Script OnUpdate failed.", "ScriptLifecycleFailure"};
            ++proof.frames;
            // A script or a disconnected client can end Play without a Stop file.
            if (controlPort.Requested()) break;
            if (SceneChangeWaiting()) return std::nullopt;
            if (subscenes) subscenes->Advance(1.0 / RuntimeGameplaySession::TickRate);
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
        // Match the initial observation with this peer's final view before
        // teardown. Only the live network run needs this extra sample.
        if (net.Role() != RuntimeNetRole::Offline)
            proof.Record(world, stateStore, binding, artifacts.input);
        proof.gracefulStop = true;
        return std::nullopt;
    }
    if (proof.challengeMicrogame) return RunChallengeSmoke();

    for (int cycle = 0; cycle < 2; ++cycle)
    {
        gameplay.SubmitInput({"Interact"}, {}, {"Interact"});
        const auto dispatch = dispatcher.Dispatch("Interact");
        if (!dispatch.empty())
            return RuntimePlayError{dispatch.front().code,
                dispatch.front().message, "ActionDispatchFailure"};
        if (!Tick(120))
            return RuntimePlayError{"Runtime.Script.UpdateFailed",
                "Script OnUpdate failed.", "ScriptLifecycleFailure"};
        proof.Record(world, stateStore, binding, artifacts.input);
    }
    return std::nullopt;
}

bool RuntimeFrameExecution::DispatchChallengeAction(std::string_view action)
{
    gameplay.SubmitInput({std::string(action)}, {}, {std::string(action)});
    const auto diagnostics = dispatcher.Dispatch(action);
    if (action == "Restart") { gameplay.Reset(); physics.Reset(); }
    return diagnostics.empty();
}

bool RuntimeFrameExecution::Tick(int count)
{
    for (int index = 0; index < count; ++index)
    {
        if (!gameplay.AdvanceFrame()) return false;
        if (subscenes) subscenes->Advance(1.0 / RuntimeGameplaySession::TickRate);
        ++proof.frames;
    }
    return true;
}

bool RuntimeFrameExecution::CollectRound()
{
    for (const auto& collectibleId : proof.collectibleEntityIds)
    {
        const auto collectible =
            world.Script().GetPosition(world.Handle(collectibleId));
        if (!collectible.Succeeded() ||
            !world.Script().SetPosition(world.Handle(
                proof.participantEntityId),
                collectible.position).Succeeded() || !Tick(1))
            return false;
    }
    return true;
}

std::optional<RuntimePlayError> RuntimeFrameExecution::CheckRespawns(int scoreAfterFirst)
{
    const auto pendingBefore = stateStore.SnapshotValue(
        binding.entity, proof.challengeBehaviorId,
        "challenge.pending-respawns");
    const auto activeBefore = stateStore.SnapshotValue(
        binding.entity, proof.challengeBehaviorId,
        "challenge.active-cores");
    int respawnTicks = 0;
    while (respawnTicks < 600)
    {
        const auto pending = stateStore.SnapshotValue(
            binding.entity, proof.challengeBehaviorId,
            "challenge.pending-respawns");
        if (IntValue(pending) == 0) break;
        if (!Tick(1))
            return RuntimePlayError{
                "Runtime.Play.ArenaRespawnFailed",
                "Challenge respawn observation failed.",
                "ObservedStateMismatch"};
        ++respawnTicks;
    }
    const auto pendingAfter = stateStore.SnapshotValue(
        binding.entity, proof.challengeBehaviorId,
        "challenge.pending-respawns");
    const auto activeAfter = stateStore.SnapshotValue(
        binding.entity, proof.challengeBehaviorId,
        "challenge.active-cores");
    proof.collectibleLifecycleEvidence = {
        {"scoreAfterFirst", scoreAfterFirst},
        {"activeAfterCollect", IntValue(activeBefore)},
        {"activeAfterRespawn", IntValue(activeAfter)},
        {"pendingAfterCollect", IntValue(pendingBefore)},
        {"pendingAfterRespawn", IntValue(pendingAfter)},
        {"respawnDelaySeconds",
            static_cast<double>(respawnTicks) / 60.0},
        {"respawnTicks", respawnTicks}};
    if (IntValue(pendingBefore) == 0 ||
        IntValue(activeBefore) != 0 ||
        IntValue(pendingAfter) != 0 ||
        IntValue(activeAfter) !=
            static_cast<int>(proof.collectibleEntityIds.size()) ||
        !CollectRound())
        return RuntimePlayError{
            "Runtime.Play.ArenaRespawnFailed",
            "Challenge collectible deactivate/respawn "
            "state did not match authored configuration "
            "(active " +
                std::to_string(IntValue(activeBefore)) +
                "->" +
                std::to_string(IntValue(activeAfter)) +
                ", pending " +
                std::to_string(IntValue(pendingBefore)) +
                "->" +
                std::to_string(IntValue(pendingAfter)) +
                ").",
            "ObservedStateMismatch"};
    return std::nullopt;
}

std::optional<RuntimePlayError> RuntimeFrameExecution::CheckCollection()
{
    const auto safePlayerPosition = world.Script().GetPosition(
        world.Handle(proof.participantEntityId));
    const auto firstCollectible = world.Script().GetPosition(
        world.Handle(proof.collectibleEntityIds.front()));
    if (!safePlayerPosition.Succeeded() ||
        !firstCollectible.Succeeded() ||
        !world.Script().SetPosition(world.Handle(proof.participantEntityId),
            firstCollectible.position).Succeeded() || !Tick(1))
        return RuntimePlayError{
            "Runtime.Play.ArenaCollectFailed",
            "Challenge first collectible failed.",
            "ObservedStateMismatch"};
    const auto scoreAfterFirst = stateStore.SnapshotValue(
        binding.entity, proof.challengeBehaviorId, "challenge.score");
    if (IntValue(scoreAfterFirst) >= proof.authoredTarget)
    {
        proof.collectibleLifecycleEvidence = {
            {"mode", "SingleCollectWin"},
            {"score", IntValue(scoreAfterFirst)},
            {"target", proof.authoredTarget}};
    }
    else
    {
        if (!CollectRound() ||
            !world.Script().SetPosition(world.Handle(
                proof.participantEntityId),
                safePlayerPosition.position).Succeeded())
            return RuntimePlayError{
                "Runtime.Play.ArenaCollectFailed",
                "Challenge first collectible round failed.",
                "ObservedStateMismatch"};
        if (auto error = CheckRespawns(IntValue(scoreAfterFirst))) return error;
    }
    proof.RecordPhase(stateStore, binding.entity);
    if (!DispatchChallengeAction("Restart"))
        return RuntimePlayError{
            "Runtime.Play.ArenaRestartFailed",
            "Challenge first restart failed.",
            "ActionDispatchFailure"};
    proof.RecordPhase(stateStore, binding.entity);
    const auto timeoutTicks = static_cast<int>(
        std::ceil(proof.authoredDuration * 60.0)) + 1;
    if (!DispatchChallengeAction("StartChallenge") || !Tick(1) ||
        !Tick(timeoutTicks))
        return RuntimePlayError{
            "Runtime.Play.ArenaTimeoutFailed",
            "Challenge timeout lifecycle failed.",
            "ObservedStateMismatch"};
    proof.RecordPhase(stateStore, binding.entity);
    if (!DispatchChallengeAction("Restart"))
        return RuntimePlayError{
            "Runtime.Play.ArenaSecondRestartFailed",
            "Challenge second restart failed.",
            "ActionDispatchFailure"};
    proof.RecordPhase(stateStore, binding.entity);
    return std::nullopt;
}

std::optional<RuntimePlayError> RuntimeFrameExecution::RunChallengeSmoke()
{
    if (proof.collectibleEntityIds.empty() ||
        proof.participantEntityId.empty() ||
        proof.challengeBehaviorId.empty() ||
        proof.challengePhaseKey.empty())
        return RuntimePlayError{
            "Runtime.Play.ChallengeEvidenceInvalid",
            "Challenge smoke evidence could not derive its verified "
            "behavior, participant, collectibles, or phase state.",
            "ObservedStateMismatch"};
    proof.RecordPhase(stateStore, binding.entity);
    if (!DispatchChallengeAction("StartChallenge") || !Tick(1))
        return RuntimePlayError{"Runtime.Play.ArenaStartFailed",
            "Challenge microgame could not arm and enter Running.",
            "ActionDispatchFailure"};
    proof.RecordPhase(stateStore, binding.entity);
    if (proof.timeoutConfigurationScenario)
    {
        const auto timeoutTicks = static_cast<int>(
            std::ceil(proof.authoredDuration * 60.0)) + 1;
        if (!Tick(timeoutTicks))
            return RuntimePlayError{"Runtime.Play.ArenaTimeoutFailed",
                "Challenge authored timeout lifecycle failed.",
                "ObservedStateMismatch"};
        proof.RecordPhase(stateStore, binding.entity);
        if (!DispatchChallengeAction("Restart"))
            return RuntimePlayError{
                "Runtime.Play.ArenaRestartFailed",
                "Challenge timeout restart failed.",
                "ActionDispatchFailure"};
        proof.RecordPhase(stateStore, binding.entity);
    }
    else if (auto error = CheckCollection()) return error;
    CheckRestartCycles();
    return std::nullopt;
}

void RuntimeFrameExecution::CheckRestartCycles()
{
    proof.liveOwnershipBaseline = gameplay.LiveOwnershipCounters();
    const auto expectedCounters = proof.liveOwnershipBaseline;
    proof.restartCyclesPassed =
        expectedCounters.activeTriggerOverlaps == 0 &&
        expectedCounters.pendingCollectibleRespawns == 0;
    for (int cycle = 0;
         proof.restartCyclesPassed && cycle < 50; ++cycle)
    {
        const auto collectible = world.Script().GetPosition(
            world.Handle(proof.collectibleEntityIds.front()));
        if (!DispatchChallengeAction("StartChallenge") || !Tick(1) ||
            !collectible.Succeeded() ||
            !world.Script().SetPosition(world.Handle(proof.participantEntityId),
                collectible.position).Succeeded() ||
            !Tick(1))
        {
            proof.restartCyclesPassed = false;
            break;
        }
        const auto scheduled = gameplay.LiveOwnershipCounters();
        if (scheduled.pendingCollectibleRespawns == 0 ||
            scheduled.pendingCollectibleRespawns ==
                std::numeric_limits<std::size_t>::max() ||
            !DispatchChallengeAction("Restart"))
        {
            proof.restartCyclesPassed = false;
            break;
        }
        ++proof.restartCyclesWithScheduledRespawn;
        const auto counters = gameplay.LiveOwnershipCounters();
        proof.restartCyclesPassed = counters == expectedCounters;
        proof.liveOwnershipFinal = counters;
        if (proof.restartCyclesPassed) ++proof.restartCycleCount;
    }
}

} // namespace SagaRuntimeApp
