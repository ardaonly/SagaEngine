// SPDX-License-Identifier: MPL-2.0

#include "RuntimeFrameLoop.h"
#include "RuntimeZoneInput.h"

#include "RuntimeArtifactSession.h"
#include "RuntimeFrameExecution.h"
#include "RuntimeGameplayResultWriter.h"
#include "RuntimeLaunchSession.h"
#include "RuntimePhysicsSession.h"
#include "RuntimePlayEvidence.h"
#include "RuntimeScriptContracts.h"

namespace SagaRuntimeApp
{
namespace Play = SagaRuntime::Play;

RuntimeHostResult RunRuntimeFrameLoop(const std::filesystem::path& playEnvelope,
    bool headless, bool smokeInteractions, bool legacyGenericMode, const RuntimeInputOptions& inputOptions)
{
    if (legacyGenericMode)
        return {false, 2, RuntimeHostDiagnostics::GenericProjectModeUnsupported,
            "Generic project execution is unsupported; use a verified Play envelope."};
    if (playEnvelope.empty())
        return {false, 1, RuntimeHostDiagnostics::PlayEnvelopeRequired,
            "SagaRuntime requires --play-envelope for canonical project Play."};

    auto [envelope, diagnostics] = RuntimeLaunchSession::ReadEnvelope(playEnvelope);
    RuntimeGameplayResultContext result{};
    result.resultPath = envelope.resultPath;
    result.logPath = envelope.logPath;
    result.playSessionId = envelope.playSessionId;
    result.canonicalManifestHash = envelope.canonicalManifestHash;
    const auto fail = [&](const RuntimePlayError& error)
    {
        return WriteRuntimeFailure(result, diagnostics, error);
    };
    if (!diagnostics.empty())
        return fail({diagnostics.front().code, diagnostics.front().message,
            "LaunchValidationFailure", false});

    RuntimePlayArtifacts artifacts;
    if (auto error = RuntimeArtifactSession::Load(envelope, diagnostics, result, artifacts))
        return fail(*error);
    RuntimeScriptContracts contracts;
    if (auto error = contracts.Read(envelope, artifacts)) return fail(*error);

    RuntimeWorld world(artifacts.scene);
    RuntimeStateStore stateStore(contracts.stateWrites);
    RuntimeScriptInputPort inputPort(std::move(contracts.inputReads), std::move(contracts.inputContexts));
    const auto profile = headless || smokeInteractions ? std::filesystem::path{}
        : RuntimeScriptInputPort::ProfilePath(artifacts.launch.projectId, artifacts.input.artifactId);
    if (!inputPort.Configure(artifacts.input, profile))
        return fail({"Runtime.Input.BindingInvalid", "Could not configure input contexts.",
                     "ArtifactFailure", false});
    RuntimeExitPort exitPort;
    RuntimeScriptSession scripts(envelope, artifacts, world, stateStore, inputPort, exitPort);
    if (auto error = scripts.Start(envelope, artifacts, world, contracts)) return fail(*error);

    auto target = scripts.MakeActionTarget(contracts);
    Play::ScriptActionBindingDispatcher dispatcher(target);
    if (const auto errors = dispatcher.Build(artifacts.scene); !errors.empty())
        return fail({errors.front().code, errors.front().message, "ActionBindingFailure"});
    Play::ScriptEventBindingDispatcher eventDispatcher(target);
    if (const auto errors = eventDispatcher.Build(artifacts.scene); !errors.empty())
        return fail({errors.front().code, errors.front().message, "EventBindingFailure"});
    RuntimeTriggerSession triggers(world, eventDispatcher);
    RuntimePhysicsSession physics(world);

    RuntimeUiBinding binding;
    if (artifacts.ui)
    {
        if (auto error = RuntimeUiSession::ResolveBinding(
                *artifacts.ui, artifacts.input, world, stateStore, binding))
            return fail(*error);
    }

    RuntimePlayEvidence proof(artifacts, world);
    if (smokeInteractions && proof.observedEntityId.empty())
        return fail({"Runtime.Script.ActionBindingMissing",
            "Runtime scene has no observable script action binding.", "ActionBindingFailure"});

    RuntimeZoneInput zone(inputPort);
    if (inputOptions.localZone && !zone.Start(inputOptions.recording))
        return fail({"Runtime.Input.ZoneStartFailed", zone.Error(), "InputFailure"});

    RuntimeGameplaySession gameplay(world, inputPort, triggers,
        [&](double fixedDelta) { return scripts.Update(fixedDelta); },
        [&]
        {
            return RuntimeGameplayOwnershipCounters{
                world.EntityCount(), scripts.InstanceCount(), eventDispatcher.BindingCount(),
                0, stateStore.KeyCount(), proof.PendingRespawns(stateStore, binding.entity)};
        }, &physics, inputOptions.localZone ? &zone : nullptr);
    proof.liveOwnershipBaseline = gameplay.LiveOwnershipCounters();
    proof.liveOwnershipFinal = proof.liveOwnershipBaseline;
    proof.Record(world, stateStore, binding, artifacts.input);

    RuntimeFrameExecution execution{envelope, artifacts, world, stateStore, gameplay,
        physics, dispatcher, binding, proof, smokeInteractions};
    const auto failure = headless
        ? execution.RunHeadless()
        : execution.RunGraphical(diagnostics, inputPort, exitPort, eventDispatcher);
    if (!zone.Error().empty())
        return fail({"Runtime.Input.ZoneFailed", zone.Error(), "InputFailure"});
    if (failure) return fail(*failure);
    if (inputOptions.localZone && !zone.Finish())
        return fail({"Runtime.Input.ZoneFinishFailed", zone.Error(), "InputFailure"});
    if (auto error = scripts.Stop()) return fail(*error);

    return FinishRuntimePlay(result, diagnostics, artifacts, proof,
        dispatcher.DispatchCount(), gameplay.TickCount(), headless, smokeInteractions);
}
} // namespace SagaRuntimeApp
