// SPDX-License-Identifier: MPL-2.0

#include "RuntimeFrameExecution.h"

#include "RuntimeArtifactSession.h"
#include "RuntimeAudioSession.h"
#include "RuntimeCameraRig.h"
#include "RuntimeEvidenceSession.h"
#include "RuntimeLaunchSession.h"
#include "RuntimeNetSession.h"
#include "RuntimePhysicsSession.h"
#include "RuntimePlayEvidence.h"
#include "RuntimePlayWarnings.h"
#include "RuntimeRenderSession.h"
#include "RuntimeSubscenes.h"
#include "RuntimeUiPromptController.h"

#include <SagaEngine/Input/Mapping/DigitalActionMap.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <iterator>
#include <set>

namespace SagaRuntimeApp
{
namespace
{
SagaEngine::UI::UiAccessibilityPreferences ReadingPreferences()
{
    using namespace SagaEngine::UI;
    const auto option = [](const char* name) -> std::string_view {
        if (const auto* value = std::getenv(name)) return value;
        return {};
    };
    const auto size = option("SAGA_UI_TEXT_SCALE");
    const auto scale = size == "150" ? UiTextScale::ExtraLarge :
                       size == "125" ? UiTextScale::Large : UiTextScale::Normal;
    return {scale, option("SAGA_UI_HIGH_CONTRAST") == "1", option("SAGA_UI_REDUCED_MOTION") == "1"};
}

std::string_view InjectedAction(bool challenge, std::uint64_t frame)
{
    if (frame != 30 && frame != 190) return {};
    if (!challenge) return "Interact";
    return frame == 30 ? "StartChallenge" : "Restart";
}

std::optional<RuntimePlayError> PrepareCapture(
    const RuntimeUiBinding& binding, const RuntimeStateStore& stateStore,
    const SagaRuntime::Play::RuntimeInputMapArtifact& input, std::uint64_t frames,
    const std::string& bindingLabel, const std::string& capturePrefix,
    std::optional<RuntimeEvidenceCaptureRequest>& captureRequest)
{
    if (!binding.prompt || (frames != 0 && frames != 30 && frames != 190 && frames != 245))
        return std::nullopt;
    const auto snapshot = stateStore.Snapshot(
        binding.entity, binding.prompt->behaviorId, binding.prompt->stateKey);
    const auto text = RuntimeUiPromptController::Compose(
        *binding.prompt, input, stateStore, binding.entity);
    if (!snapshot || !text)
    {
        return RuntimePlayError{"Runtime.Render.EvidenceSemanticStateMissing",
            "Named capture semantic state was unavailable for its frame.",
            "RendererFailure"};
    }
    const auto suffix = frames == 0 ? "open" : frames == 30 ? "close" :
        frames == 190 ? "reopened" : "resized";
    const auto prior = frames == 30 ? capturePrefix + "-open" :
        frames == 190 ? capturePrefix + "-close" :
        frames == 245 ? capturePrefix + "-reopened" : std::string{};
    captureRequest = RuntimeEvidenceCaptureRequest{
        capturePrefix + "-" + suffix, frames,
        bindingLabel, *text, snapshot->value, 0U, prior};
    return std::nullopt;
}

} // namespace

std::optional<RuntimePlayError> RuntimeFrameExecution::PositionParticipant()
{
    if (proof.challengeMicrogame && smokeInteractions &&
        ((proof.frames >= 40 && proof.frames <= 44) ||
         (proof.frames >= 170 && proof.frames <= 174)))
    {
        const auto index = proof.frames >= 170
            ? static_cast<std::size_t>(proof.frames - 170)
            : static_cast<std::size_t>(proof.frames - 40);
        if (index >= proof.collectibleEntityIds.size())
        {
            return RuntimePlayError{
                "Runtime.Play.ChallengeEvidenceInvalid",
                "Graphical challenge evidence requires five verified "
                "collectible trigger sources.",
                "ObservedStateMismatch"};
        }
        const auto core =
            world.Script().GetPosition(world.Handle(
                proof.collectibleEntityIds[index]));
        if (!core.Succeeded() ||
            !world.Script().SetPosition(
                world.Handle(proof.participantEntityId),
                core.position).Succeeded())
        {
            return RuntimePlayError{"Runtime.Play.ArenaCollectFailed",
                "Graphical challenge could not position the participant for "
                "deterministic trigger evidence.",
                "ObservedStateMismatch"};
        }
    }
    return std::nullopt;
}

std::optional<RuntimePlayError> RuntimeFrameExecution::RunGraphical(
    std::unique_ptr<RuntimeRenderSession>& session,
    std::vector<SagaRuntime::Play::RuntimeDiagnostic>& diagnostics,
    RuntimeScriptInputPort& inputPort,
    SagaRuntime::Play::ScriptEventBindingDispatcher& eventDispatcher)
{
    const bool opening = !session;
    if (opening)
        session = std::make_unique<RuntimeRenderSession>(world, envelope.artifacts, diagnostics,
            envelope.workingDirectory / "captures", envelope.contentPack);
    auto& render = *session;
    // Evidence runs draw at the defaults on every computer, so their pictures
    // compare; a played game uses and keeps the player's own settings.
    if (opening && !smokeInteractions)
    {
        render.UseGraphicsSettings(RuntimeGraphicsSettingsPath(artifacts.launch.projectId), graphics);
        // The window opens the size and shape the project's game is made for.
        if (artifacts.launch.screen) render.UseScreen(*artifacts.launch.screen);
    }
    if (opening ? !render.Initialize() : !render.SetWorld(&world))
    {
        if (diagnostics.empty())
            return RuntimePlayError{"Runtime.Render.InitializeFailed",
                "Runtime renderer failed to initialize.", "RendererFailure"};
        return RuntimePlayError{diagnostics.back().code, diagnostics.back().message,
            "RendererFailure", false};
    }
    render.UseCameraRig(camera);
    render.UseGraphics(look);
    if (camera) camera->SetReducedMotion(ReadingPreferences().reducedMotion);
    // The last scene's color clears off this one.
    if (!opening) render.ArriveInScene(SagaRuntime::Play::SceneFadeOf(artifacts.scene));
    // UI borrows the renderer's overlay. Reverse local destruction order releases
    // the UI context first on every return, including failed startup and dispatch.
    RuntimeUiSession ui;
    // Release camera textures before the UI shuts down their shared overlay.
    struct WebcamGuard
    {
        RuntimeRenderSession& render;
        ~WebcamGuard() { render.CloseWebcam(); }
    } webcamGuard{render};
    auto* overlay = render.OverlaySubmission();
    const auto* requested = std::getenv("SAGA_UI_LANGUAGE");
    const std::string language = requested ? requested : "";
    if (artifacts.ui && (overlay == nullptr ||
        !ui.Initialize(*artifacts.ui, inputPort.EffectiveMap(), stateStore,
            binding.entity, *overlay, render.Width(), render.Height(), render.PixelRatio(), {}, binding.entities) ||
        (!language.empty() && !ui.SetLanguage(language)) || !ui.SetAccessibility(ReadingPreferences())))
    {
        return RuntimePlayError{"Runtime.UI.BootstrapFailed",
            "Verified runtime UI context, font, document, or prompt failed to initialize.",
            "UiBootstrapFailure"};
    }
    if (firstScene)
        if (auto error = RuntimeLaunchSession::PublishReady(envelope)) return error;
    bool recordedOpen = false;
    std::string bindingLabel;
    const auto evidenceAction = !artifacts.ui || artifacts.ui->schemaVersion == 1
        ? "Interact" : "StartChallenge";
    for (const auto& action : artifacts.input.actions)
        if (action.actionId == evidenceAction && !action.bindings.empty())
        {
            bindingLabel = RuntimeUiPromptController::Label(action, "Keyboard");
            break;
        }
    std::string capturePrefix;
    std::transform(bindingLabel.begin(), bindingLabel.end(),
        std::back_inserter(capturePrefix), [](const unsigned char value)
        { return static_cast<char>(std::tolower(value)); });
    if (smokeInteractions && capturePrefix.empty())
    {
        return RuntimePlayError{"Runtime.Render.EvidenceBindingMissing",
            "Named graphical evidence requires a verified display label.",
            "RendererFailure"};
    }
    auto lastFrame = std::chrono::steady_clock::now();
    while (!render.ShouldClose())
    {
        if (std::filesystem::exists(envelope.stopPath)) { proof.gracefulStop = true; break; }
        if (smokeInteractions && proof.frames == 240 && !render.RequestResize(1024, 640))
        {
            return RuntimePlayError{"Runtime.Render.EvidenceResizeFailed",
                "The named resize evidence frame could not resize the viewport.",
                "RendererFailure"};
        }
        const auto injectedAction = smokeInteractions
            ? InjectedAction(proof.challengeMicrogame, proof.frames) : std::string_view{};
        const auto& input = render.PollLogicalActions(inputPort, injectedAction, artifacts.ui ? &ui : nullptr);
        if (!smokeInteractions && render.PollPlayerDevices(audio))
            lastFrame = std::chrono::steady_clock::now();
        const auto& actions = input.Presses();
        // What a click landed on, for OnClick: the nearest collider along the
        // ray from the camera, triggers included, so a pickup can be clicked too.
        if (const auto ray = render.TakeClick())
            if (const auto hit = physics.Raycast(
                    {ray->origin[0], ray->origin[1], ray->origin[2]},
                    {ray->direction[0], ray->direction[1], ray->direction[2]},
                    ray->length, {}, true))
                inputPort.SetClicked(world.Handle(hit->entityId));
        if (render.ConsumeFocusLost())
        {
            inputPort.Clear();
            render.ReleaseCursor();
            for (const auto& problem : eventDispatcher.Dispatch("FocusLost", "game-mode-focus-binding"))
                WarnPlay("scene", problem.code, "Leaving the window calls " + problem.subject +
                    ", which its behavior does not have, so it does nothing.", problem.subject);
        }
        gameplay.SubmitInput(std::set<std::string>(actions.begin(), actions.end()),
                             input.Held(), input.Released());
        if (artifacts.ui && !ui.SetInputDevice(input.PreferredDevice(), inputPort.BindingRevision()))
            return RuntimePlayError{"Runtime.UI.LabelUpdateFailed",
                "Could not refresh input labels.", "UiBindingFailure"};
        for (const auto& action : actions)
        {
            if (smokeInteractions && dispatcher.DispatchCount() == 1 && !recordedOpen)
            {
                proof.Record(world, stateStore, binding, artifacts.input);
                recordedOpen = true;
            }
            // A key whose behavior method is gone does nothing; the game goes on.
            for (const auto& problem : dispatcher.Dispatch(action))
                WarnPlay("input", problem.code, "The " + action + " key calls " + problem.subject +
                    ", which its behavior does not have, so it does nothing.", problem.subject);
            if (action == "Restart") { gameplay.Reset(); physics.Reset(); }
        }
        if (auto error = PositionParticipant()) return error;
        const auto now = std::chrono::steady_clock::now();
        const auto elapsed = std::chrono::duration<double>(now - lastFrame).count();
        lastFrame = now;
        // Evidence is indexed by frame. Ordinary play must not depend on the display refresh rate.
        const bool updated = smokeInteractions ? gameplay.AdvanceFrame() :
            gameplay.AdvanceElapsed(elapsed, [this] { return controlPort.Requested() || SceneChangeWaiting(); });
        if (!updated)
        {
            return RuntimePlayError{"Runtime.Script.UpdateFailed",
                "Script OnUpdate failed.", "ScriptLifecycleFailure"};
        }
        // After every behavior, so the camera is never a frame behind.
        const double speed = controlPort.GameClock().Speed();
        if (camera) AdvanceCamera(*camera, world, physics, render.GameAspect(), elapsed * speed);
        if (audio)
        {
            // Sounds follow the objects and the camera where this frame left them.
            audio->Update(static_cast<float>(elapsed));
        }
        if (!controlPort.Requested() && SceneChangeWaiting())
        {
            ++proof.frames;
            // A game on one computer that asked for the next scene itself
            // fades to the scene's color first, and holds still meanwhile. A
            // multiplayer game moves at once, as the server tells it to.
            const auto* fade = SagaRuntime::Play::SceneFadeOf(artifacts.scene);
            if (!fade || fade->fadeOut <= 0.0 || net.Role() != RuntimeNetRole::Offline ||
                net.PendingScene() || smokeInteractions)
                break;
            render.CloseWebcam();
            const auto leaving = std::chrono::steady_clock::now();
            for (;;)
            {
                const auto passed = std::chrono::duration<double>(std::chrono::steady_clock::now() - leaving).count();
                const auto progress = static_cast<float>(std::min(passed / fade->fadeOut, 1.0));
                render.LeaveScene(*fade, progress);
                // Keys pressed meanwhile are not for the next scene.
                (void)render.PollLogicalActions(inputPort, {}, artifacts.ui ? &ui : nullptr);
                if (render.ShouldClose()) break;
                if (!render.RenderFrame(artifacts.ui ? &ui : nullptr))
                    return RuntimePlayError{"Runtime.Render.FrameFailed",
                        "Runtime renderer failed a frame.", "RendererFailure"};
                if (progress >= 1.0f) break;
            }
            break;
        }
        // The scenes inside play on, also while this one is paused.
        if (subscenes)
            subscenes->Advance(smokeInteractions ? 1.0 / RuntimeGameplaySession::TickRate : elapsed);
        std::optional<RuntimeEvidenceCaptureRequest> captureRequest;
        if (smokeInteractions)
        {
            if (auto error = PrepareCapture(binding, stateStore, artifacts.input, proof.frames,
                    bindingLabel, capturePrefix, captureRequest))
                return error;
        }
        if (!render.RenderFrame(artifacts.ui ? &ui : nullptr,
                                captureRequest ? &*captureRequest : nullptr, speed))
        {
            return RuntimePlayError{"Runtime.Render.FrameFailed",
                "Runtime renderer failed a frame.", "RendererFailure"};
        }
        if (proof.challengeMicrogame && artifacts.ui &&
            artifacts.ui->schemaVersion == 2 &&
            (proof.frames == 0 || proof.frames == 30 || proof.frames == 174 ||
             proof.frames == 190))
            proof.RecordUi(ui, stateStore, binding.entity);
        ++proof.frames;
        if (controlPort.Requested()) { proof.gracefulStop = true; break; }
        if (smokeInteractions && proof.frames >= 350) break;
    }
    proof.Record(world, stateStore, binding, artifacts.input);
    proof.RecordCaptures(render, capturePrefix, envelope, artifacts, diagnostics);
    return std::nullopt;
}

} // namespace SagaRuntimeApp
