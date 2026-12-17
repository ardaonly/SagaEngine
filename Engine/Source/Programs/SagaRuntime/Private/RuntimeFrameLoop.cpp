// SPDX-License-Identifier: MPL-2.0

#include "RuntimeFrameLoop.h"
#include "RuntimeZoneInput.h"

#include "RuntimeArtifactSession.h"
#include "RuntimeFrameExecution.h"
#include "RuntimeGameplayResultWriter.h"
#include "RuntimeLaunchSession.h"
#include "RuntimeNetSession.h"
#include "RuntimePhysicsSession.h"
#include "RuntimePlayEvidence.h"
#include "RuntimeScriptContracts.h"

#include <chrono>
#include <cstdio>
#include <thread>

namespace SagaRuntimeApp
{
namespace Play = SagaRuntime::Play;

namespace
{
void PrintZoneReport(const ZoneInputReport& report, const ZonePredictionReport& prediction, bool matched)
{
    nlohmann::json result = {
        {"type", "zone-input"}, {"hash", report.hash}, {"ok", matched},
        {"commands", report.commands}, {"ticks", report.ticks}, {"clamped", report.clamped},
        {"position", {report.x, report.y, report.z}},
        {"prediction", {{"confirmed", prediction.confirmed}, {"corrections", prediction.corrections},
                        {"replayed", prediction.replayed}, {"position", {prediction.x, prediction.y, prediction.z}}}}
    };
    if (report.difference)
    {
        const auto& diff = *report.difference;
        result["firstDifference"] = {{"command", diff.command}, {"tickOffset", diff.tickOffset},
            {"field", diff.field}, {"expected", diff.expected}, {"actual", diff.actual}};
    }
    std::printf("%s\n", result.dump().c_str());
}

RuntimeHostResult VerifyInput(const Play::RuntimeInputMapArtifact& map, const RuntimeInputOptions& options)
{
    RuntimeScriptInputPort port({});
    if (!port.Configure(map))
        return {false, 1, "Runtime.Input.BindingInvalid", "Cannot configure replay bindings."};
    RuntimeZoneInput zone(port);
    const bool matched = zone.Replay(options.replay, options.expectedHash, options.baseline);
    if (!zone.Report().hash.empty() || zone.Report().difference) PrintZoneReport(zone.Report(), zone.Prediction(), matched);
    if (!matched) return {false, 1, "Runtime.Input.ReplayFailed", zone.Error()};
    return {true, 0, {}, {}};
}
} // namespace

RuntimeHostResult RunRuntimeFrameLoop(const std::filesystem::path& playEnvelope,
    bool headless, bool smokeInteractions, bool legacyGenericMode, const RuntimeInputOptions& inputOptions,
    const RuntimeNetOptions& netOptions)
{
    if (const auto error = inputOptions.Validate(smokeInteractions); !error.empty())
        return {false, 2, "Runtime.Input.InvalidOptions", error};
    if (!netOptions.recording.empty())
    {
        if (netOptions.role == RuntimeNetRole::Offline || !inputOptions.recording.empty())
            return {false, 2, "Runtime.Net.InvalidOptions", "--record-net requires --net-server or --net-join alone."};
        std::error_code error;
        if (std::filesystem::exists(netOptions.recording, error) || error)
            return {false, 2, "Runtime.Net.InvalidPath", "--record-net needs a new writable file."};
    }
    const bool verifying = !inputOptions.replay.empty();
    if (netOptions.role != RuntimeNetRole::Offline &&
        (smokeInteractions || verifying || !inputOptions.replayMap.empty() || inputOptions.localZone))
        return {false, 2, "Runtime.Net.InvalidOptions",
            "--net-server and --net-join cannot be combined with input recording, replay or smoke runs."};
    if (legacyGenericMode)
        return {false, 2, RuntimeHostDiagnostics::GenericProjectModeUnsupported,
            "Generic project execution is unsupported; use a verified Play envelope."};
    if (!inputOptions.replayMap.empty())
    {
        if (!playEnvelope.empty())
            return {false, 2, "Runtime.Input.InvalidOptions", "Choose --play-envelope or --replay-map."};
        try
        {
            const auto map = Play::LoadRuntimeInputMapArtifact(inputOptions.replayMap);
            if (!map.diagnostics.empty())
                return {false, 1, map.diagnostics.front().code, map.diagnostics.front().message};
            if (map.value) return VerifyInput(*map.value, inputOptions);
        }
        catch (const nlohmann::json::exception& e)
        {
            return {false, 1, "Runtime.Input.MapInvalid", e.what()};
        }
        return {false, 1, "Runtime.Input.MapInvalid", "Missing runtime input map."};
    }
    if (playEnvelope.empty())
        return {false, 1, RuntimeHostDiagnostics::PlayEnvelopeRequired,
            "SagaRuntime requires --play-envelope for canonical project Play."};

    auto [envelope, diagnostics] = RuntimeLaunchSession::ReadEnvelope(playEnvelope);
    // Several player windows share one envelope; each keeps its own result,
    // startup record and log so they do not overwrite the server's.
    if (!netOptions.outputTag.empty())
    {
        const auto tagged = [&](const std::filesystem::path& path) -> std::filesystem::path
        {
            if (path.empty()) return path;
            return path.parent_path() /
                (path.stem().string() + "." + netOptions.outputTag + path.extension().string());
        };
        envelope.resultPath = tagged(envelope.resultPath);
        envelope.startupReadyPath = tagged(envelope.startupReadyPath);
        envelope.logPath = tagged(envelope.logPath);
    }
    RuntimeGameplayResultContext result{};
    result.resultPath = envelope.resultPath;
    result.logPath = envelope.logPath;
    result.playSessionId = envelope.playSessionId;
    result.canonicalManifestHash = envelope.canonicalManifestHash;
    const auto fail = [&](const RuntimePlayError& error)
    {
        // Verification can reuse an existing envelope without replacing Play evidence.
        if (verifying) return RuntimeHostResult{false, 1, error.code, error.message};
        return WriteRuntimeFailure(result, diagnostics, error);
    };
    if (!diagnostics.empty())
        return fail({diagnostics.front().code, diagnostics.front().message,
            "LaunchValidationFailure", false});

    RuntimePlayArtifacts artifacts;
    if (auto error = RuntimeArtifactSession::Load(envelope, diagnostics, result, artifacts))
        return fail(*error);
    if (verifying) return VerifyInput(artifacts.input, inputOptions);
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

    // Multiplayer: the server runs the rules and each player runs their own
    // character. A player joins and receives the world before any behavior
    // starts, so its first frame already shows the server's game.
    RuntimeNetSession net(netOptions, world.Script(), world.EntityCount(), stateStore,
        envelope.canonicalManifestHash);
    const bool recordingNet = !netOptions.recording.empty();
    if (recordingNet && !net.BeginRecording(RuntimeGameplaySession::TickRate))
        return fail({"Runtime.Net.RecordStart", "Cannot start multiplayer recording.", "NetworkFailure", false});
    if (auto error = net.Start())
        return fail({"Runtime.Net.StartFailed", *error, "NetworkFailure", false});
    const auto netClock = std::chrono::steady_clock::now();
    const auto netNow = [netClock]
    {
        return static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - netClock).count());
    };
    while (!net.Ready() && !net.Ended())
    {
        net.BeginFrame(netNow());
        net.EndFrame(netNow(), 0.0);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (!net.Ready())
        return fail({"Runtime.Net.JoinRefused", *net.Ended(), "NetworkFailure", false});
    if (netOptions.measureCost)
    {
        // The editor shows what each object and behavior sends while it plays.
        // Objects the game spawns are added to the definitions as they appear.
        net.MeasureCost(RuntimeNetCostMeter::ReportPathFor(envelope.resultPath, netOptions.outputTag),
            [&world](std::size_t index) -> std::pair<std::string, std::string>
            {
                const auto& definitions = world.Definitions();
                if (index >= definitions.size()) return {};
                return {definitions[index].entityId, definitions[index].name};
            });
    }

    // Behaviors read the session to decide where they run (com.saga.net).
    RuntimeScriptSession scripts(envelope, artifacts, world, stateStore, inputPort, exitPort,
        net.Role() == RuntimeNetRole::Offline ? nullptr : &net);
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
        [&](double fixedDelta)
        {
            if (net.Role() == RuntimeNetRole::Offline) return scripts.Update(fixedDelta);
            net.BeginFrame(netNow());
            const bool updated = scripts.Update(fixedDelta);
            net.EndFrame(netNow(), fixedDelta);
            // The server went away: end this player's game the way a script would.
            if (net.Ended() && !exitPort.Requested()) (void)exitPort.RequestExit({});
            return updated;
        },
        [&]
        {
            return RuntimeGameplayOwnershipCounters{
                world.EntityCount(), scripts.InstanceCount(), eventDispatcher.BindingCount(),
                0, stateStore.KeyCount(), proof.PendingRespawns(stateStore, binding.entity)};
        }, &physics, inputOptions.localZone ? &zone : nullptr);
    if (recordingNet)
    {
        net.RecordTick(world.Script());
        gameplay.SetTickObserver([&] { net.RecordTick(world.Script()); });
    }
    proof.liveOwnershipBaseline = gameplay.LiveOwnershipCounters();
    proof.liveOwnershipFinal = proof.liveOwnershipBaseline;
    proof.Record(world, stateStore, binding, artifacts.input);

    RuntimeFrameExecution execution{envelope, artifacts, world, stateStore, gameplay,
        physics, dispatcher, binding, proof, smokeInteractions};
    const auto failure = headless
        ? execution.RunHeadless()
        : execution.RunGraphical(diagnostics, inputPort, exitPort, eventDispatcher);
    net.Stop();
    if (recordingNet)
    {
        using SagaEngine::Replay::WorldRecordResult;
        const auto status = net.FinishRecording(world.Script());
        if (status == WorldRecordResult::LimitReached && net.Recording()->Worlds().FrameCount())
            std::fprintf(stderr, "Multiplayer recording limit reached. Saving completed checkpoints only.\n");
        else if (status != WorldRecordResult::Ok)
            return fail({"Runtime.Net.RecordFailed", "Cannot capture multiplayer checkpoint.",
                "NetworkFailure", false});
        if (net.Recording()->Save(netOptions.recording) != WorldRecordResult::Ok)
            return fail({"Runtime.Net.RecordWrite", "Cannot save multiplayer recording.", "NetworkFailure", false});
    }
    if (!zone.Error().empty())
        return fail({"Runtime.Input.ZoneFailed", zone.Error(), "InputFailure"});
    if (failure) return fail(*failure);
    if (inputOptions.localZone && !zone.Finish())
        return fail({"Runtime.Input.ZoneFinishFailed", zone.Error(), "InputFailure"});
    if (!inputOptions.recording.empty()) PrintZoneReport(zone.Report(), zone.Prediction(), true);
    if (auto error = scripts.Stop()) return fail(*error);

    return FinishRuntimePlay(result, diagnostics, artifacts, proof,
        dispatcher.DispatchCount(), gameplay.TickCount(), headless, smokeInteractions);
}
} // namespace SagaRuntimeApp
