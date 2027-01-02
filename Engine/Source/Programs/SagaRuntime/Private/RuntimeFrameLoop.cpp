// SPDX-License-Identifier: MPL-2.0

#include "RuntimeFrameLoop.h"
#include "RuntimeZoneInput.h"

#include "RuntimeArtifactSession.h"
#include "RuntimeAudioSession.h"
#include "RuntimeCameraRig.h"
#include "RuntimeFrameExecution.h"
#include "RuntimeGameplayResultWriter.h"
#include "RuntimeGraphics.h"
#include "RuntimeLaunchSession.h"
#include "RuntimeNetSession.h"
#include "RuntimePhysicsSession.h"
#include "RuntimePlayEvidence.h"
#include "RuntimePlayWarnings.h"
#include "RuntimeRenderSession.h"
#include "RuntimeScriptContracts.h"
#include "RuntimeSubscenes.h"

#include <chrono>
#include <cstdio>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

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

std::vector<RuntimeSceneChoice> SceneChoices(const RuntimePlayArtifacts& artifacts)
{
    std::vector<RuntimeSceneChoice> choices;
    for (const auto& scene : artifacts.scenes) choices.push_back({scene.artifact.artifactId, scene.name});
    return choices;
}

/// The --record-net file. A recording covers one world, so it ends with the
/// scene it started in.
class RuntimeNetRecording final
{
public:
    RuntimeNetRecording(RuntimeNetSession& net, std::filesystem::path path)
        : net_(net), path_(std::move(path)) {}

    [[nodiscard]] bool Start()
    {
        active_ = !path_.empty();
        return !active_ || net_.BeginRecording(RuntimeGameplaySession::TickRate);
    }
    [[nodiscard]] bool Active() const noexcept { return active_; }
    [[nodiscard]] std::optional<RuntimePlayError> Finish(
        const SagaEngine::Scripting::WorldStateScriptWorld& world)
    {
        if (!std::exchange(active_, false)) return std::nullopt;
        using SagaEngine::Replay::WorldRecordResult;
        const auto status = net_.FinishRecording(world);
        if (status == WorldRecordResult::LimitReached && net_.Recording()->Worlds().FrameCount())
            std::fprintf(stderr, "Multiplayer recording limit reached. Saving completed checkpoints only.\n");
        else if (status != WorldRecordResult::Ok)
            return RuntimePlayError{"Runtime.Net.RecordFailed", "Cannot capture multiplayer checkpoint.",
                "NetworkFailure", false};
        if (net_.Recording()->Save(path_) != WorldRecordResult::Ok)
            return RuntimePlayError{"Runtime.Net.RecordWrite", "Cannot save multiplayer recording.",
                "NetworkFailure", false};
        return std::nullopt;
    }

private:
    RuntimeNetSession& net_;
    std::filesystem::path path_;
    bool active_ = false;
};
} // namespace

RuntimeHostResult RunRuntimeFrameLoop(const std::filesystem::path& playEnvelope,
    bool headless, bool smokeInteractions, bool legacyGenericMode, const RuntimeInputOptions& inputOptions,
    const RuntimeNetOptions& netOptions, const RuntimeGraphicsOptions& graphicsOptions,
    const std::string& exportRunId)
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

    auto [envelope, diagnostics] = RuntimeLaunchSession::ReadEnvelope(playEnvelope, netOptions.outputTag);
    if (!RuntimeLaunchSession::ConfigureExportRun(envelope, exportRunId))
        return {false, 1, "Runtime.ExportRun.Invalid", "The editor run folder is missing or already in use."};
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
    // What goes wrong from here on and still lets the game play is kept
    // beside the result, where the editor shows it in Problems.
    if (!verifying && !envelope.resultPath.empty())
        RuntimePlayWarnings::Game().Open(Play::PlayWarningsPathFor(envelope.resultPath));

    RuntimePlayArtifacts artifacts;
    if (auto error = RuntimeArtifactSession::Load(envelope, diagnostics, result, artifacts))
        return fail(*error);
    if (verifying) return VerifyInput(artifacts.input, inputOptions);
    RuntimeScriptContracts contracts;
    if (auto error = contracts.Read(envelope, artifacts)) return fail(*error);
    for (const auto& warning : contracts.warnings)
        WarnPlay("input", "Runtime.Input.ReadUnavailable", warning);

    // Offline, the player template is the one player's character at once.
    const bool singlePlayer = netOptions.role == RuntimeNetRole::Offline;
    auto world = std::make_unique<RuntimeWorld>(artifacts.scene, singlePlayer);
    RuntimeStateStore stateStore(contracts.stateWrites);
    RuntimeScriptInputPort inputPort(std::move(contracts.inputReads), std::move(contracts.inputContexts));
    const auto profile = headless || smokeInteractions ? std::filesystem::path{}
        : RuntimeScriptInputPort::ProfilePath(artifacts.launch.projectId, artifacts.input.artifactId);
    if (!inputPort.Configure(artifacts.input, profile))
        return fail({"Runtime.Input.BindingInvalid", "Could not configure input contexts.",
                     "ArtifactFailure", false});
    // Sound stays across scenes: music plays on while the next level loads.
    RuntimeAudioSession audio;
    if (const auto problem = audio.Start(artifacts.audio,
            headless ? RuntimeAudioSession::Output::Silent : RuntimeAudioSession::Output::Speakers))
    {
        WarnPlay("sound", "Runtime.Sound.Unavailable", *problem + " The game plays without sound.");
    }
    audio.SetWorld(world.get());
    RuntimeAnimationPort animations;
    animations.SetWorld(world.get());
    RuntimeCameraRig camera;
    RuntimeGraphics look;
    look.Windows().SetInteractive(!headless && !smokeInteractions);
    look.Webcam().SetInteractive(!headless && !smokeInteractions);
    RuntimeControlPort controlPort;
    controlPort.SetScenes(SceneChoices(artifacts),
        smokeInteractions ? RuntimeSceneRule::EvidenceRun
        : netOptions.role == RuntimeNetRole::Client ? RuntimeSceneRule::PlayersFollowServer
        : RuntimeSceneRule::Allowed);
    controlPort.SetCurrentScene(artifacts.scene.artifactId);

    // Multiplayer: the server runs the rules and each player runs their own
    // character. A player joins and receives the world before any behavior
    // starts, so its first frame already shows the server's game.
    RuntimeNetSession net(netOptions, world->Script(), world->EntityCount(), stateStore,
        envelope.canonicalManifestHash);
    net.UseClock(controlPort.GameClock());
    RuntimeNetRecording recording(net, netOptions.recording);
    if (!recording.Start())
        return fail({"Runtime.Net.RecordStart", "Cannot start multiplayer recording.", "NetworkFailure", false});
    if (auto error = net.Start())
        return fail({"Runtime.Net.StartFailed", *error, "NetworkFailure", false});
    const auto netClock = std::chrono::steady_clock::now();
    const auto netNow = [netClock]
    {
        return static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - netClock).count());
    };
    // Puts a scene's fresh world in place. No behavior may be running.
    const auto enterScene = [&](const std::size_t index)
    {
        artifacts.scene = artifacts.scenes[index].artifact;
        controlPort.SetCurrentScene(artifacts.scene.artifactId);
        stateStore.BeginScene();
        world = std::make_unique<RuntimeWorld>(artifacts.scene, singlePlayer);
        net.BeginScene(world->Script(), world->EntityCount(), artifacts.scene.artifactId);
    };
    const auto unknownScene = [&]
    {
        return RuntimePlayError{"Runtime.Net.SceneUnknown",
            "The server moved to a scene this build does not have: " + *net.PendingScene(),
            "NetworkFailure", false};
    };
    // A player waits for the server's world, in whichever scene it is by then.
    const auto joinWorld = [&]() -> std::optional<RuntimePlayError>
    {
        while (!net.Ready() && !net.Ended())
        {
            if (net.PendingScene())
            {
                const auto index = controlPort.FindScene(*net.PendingScene());
                if (!index) return unknownScene();
                enterScene(*index);
                continue;
            }
            net.BeginFrame(netNow());
            net.EndFrame(netNow(), 0.0);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return std::nullopt;
    };
    // Server: each player who joins gets a copy of the player template to
    // move, and every copy of a stored object goes to the players. A
    // player makes the same copies when the server's word arrives.
    const auto shareCopies = [&]
    {
        std::vector<std::pair<std::uint32_t, std::vector<SagaEngine::Scripting::ScriptEntityHandle>>> owners;
        if (net.IsServer())
            for (const auto& arrival : net.TakeArrivals())
            {
                if (arrival.joined) owners.emplace_back(arrival.player.id, world->AddPlayer(arrival.player.id));
                else world->RemovePlayer(arrival.player.id);
            }
        for (const auto& copy : world->TakeStoredCopies())
            if (net.IsServer()) (void)net.ShareCopy(copy.source, copy.entities);
        for (const auto& [player, tops] : owners)
            for (const auto top : tops) (void)net.SetOwner(top, player);
    };
    if (auto error = joinWorld()) return fail(*error);
    if (!net.Ready())
        return fail({"Runtime.Net.JoinRefused", *net.Ended(), "NetworkFailure", false});
    if (netOptions.measureCost)
    {
        // The editor shows what each object and behavior sends while it plays.
        // Objects the game spawns are added to the definitions as they appear.
        net.MeasureCost(RuntimeNetCostMeter::ReportPathFor(envelope.resultPath, netOptions.outputTag),
            [&world](std::size_t index) -> std::pair<std::string, std::string>
            {
                const auto& definitions = world->Definitions();
                if (index >= definitions.size()) return {};
                return {definitions[index].entityId, definitions[index].name};
            });
    }

    // Scenes inside the running one, each with scripts of its own. They play on
    // this computer only; a multiplayer game does not share them.
    RuntimeSubscenes subscenes(controlPort, MakeSubsceneStarter(envelope, artifacts));

    // Behaviors read the session to decide where they run (com.saga.net).
    RuntimeScriptSession scripts(envelope, artifacts, *world, stateStore, inputPort, controlPort,
        net.Role() == RuntimeNetRole::Offline ? nullptr : &net, &audio, &animations, &camera, &look,
        &subscenes);
    if (auto error = scripts.Start(envelope, artifacts, *world, contracts)) return fail(*error);
    RuntimeZoneInput zone(inputPort);
    if (inputOptions.localZone && !zone.Start(inputOptions.recording))
        return fail({"Runtime.Input.ZoneStartFailed", zone.Error(), "InputFailure"});

    const auto projectUi = artifacts.ui;
    std::unique_ptr<RuntimeRenderSession> render;
    std::optional<RuntimePlayEvidence> proof;
    std::uint64_t actions = 0;
    std::uint64_t ticks = 0;
    // One round per scene. Everything inside belongs to that scene; what is
    // outside (scripts' shared values, input, the network, the window) stays.
    for (;;)
    {
        {
            auto target = scripts.MakeActionTarget(contracts);
            Play::ScriptActionBindingDispatcher dispatcher(target);
            // A key or a touch bound to a behavior its object no longer has is
            // left out; the rest of the scene plays.
            for (const auto& problem : dispatcher.Build(artifacts.scene))
                WarnPlay("scene", problem.code, problem.code == "Runtime.Binding.Duplicate"
                    ? "A key is bound twice to the same behavior method; it calls it once."
                    : "A key on " + problem.subject + " is bound to a behavior the object no longer has, so it does nothing.",
                    problem.subject);
            Play::ScriptEventBindingDispatcher eventDispatcher(target);
            for (const auto& problem : eventDispatcher.Build(artifacts.scene))
                WarnPlay("scene", problem.code, problem.code == "Runtime.EventBinding.Duplicate"
                    ? "A touch is bound twice to the same behavior method; it calls it once."
                    : "A touch calls a behavior that " + problem.subject + " no longer has, so it does nothing.",
                    problem.subject);
            RuntimeTriggerSession triggers(*world, eventDispatcher);
            RuntimePhysicsSession physics(*world);

            RuntimeUiBinding binding;
            artifacts.ui = projectUi;
            if (artifacts.ui)
            {
                if (auto error = RuntimeUiSession::ResolveBinding(
                        *artifacts.ui, artifacts.input, *world, stateStore, binding))
                {
                    // The interface belongs to objects this scene lacks, often
                    // because they were removed or belong to another scene. The
                    // game plays on without it rather than not starting at all.
                    artifacts.ui.reset();
                    binding = {};
                    WarnPlay("scene", "Runtime.Ui.InterfaceLeftOut", artifacts.scene.artifactId +
                        " plays without the project's interface: " + error->message,
                        artifacts.scene.artifactId);
                }
            }

            const auto previous = std::exchange(proof, std::nullopt);
            proof.emplace(artifacts, *world);
            if (previous)
            {
                proof->frames = previous->frames;
                proof->sceneChanges = previous->sceneChanges + 1;
            }
            if (smokeInteractions && proof->observedEntityId.empty())
                return fail({"Runtime.Script.ActionBindingMissing",
                    "Runtime scene has no observable script action binding.", "ActionBindingFailure"});

            const auto networkFrame = [&](double step, bool runScripts)
            {
                net.BeginFrame(netNow());
                shareCopies();
                const bool updated = !runScripts || scripts.Update(step);
                shareCopies();
                net.EndFrame(netNow(), step);
                if (net.Ended() && !controlPort.Requested()) (void)controlPort.RequestExit({});
                return updated;
            };
            const auto update = [&](double step)
            {
                if (!singlePlayer) return networkFrame(step, true);
                const bool updated = scripts.Update(step);
                (void)world->TakeStoredCopies();
                return updated;
            };
            RuntimeGameplaySession gameplay(*world, inputPort, triggers, update,
                [&]
                {
                    return RuntimeGameplayOwnershipCounters{
                        world->EntityCount(), scripts.InstanceCount(), eventDispatcher.BindingCount(),
                        0, stateStore.KeyCount(), proof->PendingRespawns(stateStore, binding.entity)};
                }, &physics, inputOptions.localZone ? &zone : nullptr);
            gameplay.UseClock(controlPort.GameClock(), [&] { return update(0.0); },
                [&] { if (!singlePlayer) (void)networkFrame(0.0, false); });
            if (recording.Active())
            {
                net.RecordTick(world->Script());
                gameplay.SetTickObserver([&] { net.RecordTick(world->Script()); });
            }
            proof->liveOwnershipBaseline = gameplay.LiveOwnershipCounters();
            proof->liveOwnershipFinal = proof->liveOwnershipBaseline;
            proof->Record(*world, stateStore, binding, artifacts.input);

            RuntimeFrameExecution execution{envelope, artifacts, *world, stateStore, gameplay,
                physics, dispatcher, binding, *proof, smokeInteractions, controlPort, net,
                proof->sceneChanges == 0, graphicsOptions, &audio, &camera, &look, &subscenes};
            const auto failure = headless
                ? execution.RunHeadless()
                : execution.RunGraphical(render, diagnostics, inputPort, eventDispatcher);
            if (failure)
            {
                if (!zone.Error().empty())
                    return fail({"Runtime.Input.ZoneFailed", zone.Error(), "InputFailure"});
                return fail(*failure);
            }
            actions += dispatcher.DispatchCount();
            ticks += gameplay.TickCount();
        }

        if (proof->gracefulStop || (render && render->ShouldClose())) break;
        const auto next = net.PendingScene()
            ? controlPort.FindScene(*net.PendingScene()) : controlPort.RequestedScene();
        if (!next && net.PendingScene()) return fail(unknownScene());
        if (!next) break;
        if (recording.Active())
        {
            std::printf("[scene] The multiplayer recording ends here: it covers one scene.\n");
            if (auto error = recording.Finish(world->Script())) return fail(*error);
        }
        if (auto error = scripts.Stop()) return fail(*error);
        subscenes.CloseAll();
        // What OnDestroy asked for came too late: the next scene is chosen.
        controlPort.ClearScene();
        // A click before a zero-tick transition belongs to the old world.
        inputPort.Clear();
        if (render) (void)render->SetWorld(nullptr);
        audio.SetWorld(nullptr);
        animations.SetWorld(nullptr);
        camera.Reset();
        look.Reset();
        if (auto error = scripts.BeginScene(nullptr)) return fail(*error);
        enterScene(*next);
        audio.SetWorld(world.get());
        animations.SetWorld(world.get());
        if (auto error = joinWorld()) return fail(*error);
        std::printf("[scene] Now playing %s.\n", artifacts.scene.artifactId.c_str());
        std::fflush(stdout);
        if (auto error = scripts.BeginScene(world.get())) return fail(*error);
        // The server went away while this player was on the way to the scene.
        if (!net.Ready())
        {
            ++proof->sceneChanges;
            proof->gracefulStop = true;
            break;
        }
        if (auto error = scripts.StartScene(envelope, *world, contracts)) return fail(*error);
    }
    render.reset();
    audio.Shutdown();
    net.Stop();
    if (auto error = recording.Finish(world->Script())) return fail(*error);
    if (!zone.Error().empty())
        return fail({"Runtime.Input.ZoneFailed", zone.Error(), "InputFailure"});
    if (inputOptions.localZone && !zone.Finish())
        return fail({"Runtime.Input.ZoneFinishFailed", zone.Error(), "InputFailure"});
    if (!inputOptions.recording.empty()) PrintZoneReport(zone.Report(), zone.Prediction(), true);
    if (auto error = scripts.Stop()) return fail(*error);
    subscenes.CloseAll();

    return FinishRuntimePlay(result, diagnostics, artifacts, *proof,
        actions, ticks, headless, smokeInteractions);
}
} // namespace SagaRuntimeApp
