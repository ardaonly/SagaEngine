// SPDX-License-Identifier: MPL-2.0

#include "RuntimeArtifactSession.h"
#include "RuntimeSessionOwnershipTestsSupport.h"
#include "RuntimeEvidenceSession.h"
#include "RuntimeFrameLoop.h"
#include "RuntimeFrameExecution.h"
#include "RuntimeGameplayResultWriter.h"
#include "RuntimePhysicsSession.h"
#include "RuntimePlayEvidence.h"
#include "RuntimeScriptContracts.h"
#include "RuntimeGameplaySession.h"
#include "RuntimeLaunchSession.h"
#include "RuntimeNetSession.h"
#include "RuntimeRenderSession.h"
#include "RuntimeScriptSession.h"
#include "RuntimeZoneInput.h"
#include "RuntimeInputBaseline.h"
#include <SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementCore.h>
#include "RuntimeTriggerSession.h"

#include <SagaEngine/ECS/Components/LightComponents.h>
#include <SagaEngine/ECS/Components/TransformComponent.h>
#include <SagaEngine/Render/Backend/IRenderBackend.h>
#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
using namespace RuntimeSessionOwnershipTestsSupport;

namespace
{
using SagaRuntimeApp::RuntimeArtifactSession;
using SagaRuntimeApp::RuntimeEvidenceCaptureRequest;
using SagaRuntimeApp::RuntimeEvidenceSession;
using SagaRuntimeApp::RuntimeGameplayOwnershipCounters;
using SagaRuntimeApp::RuntimeGameplaySession;

using SagaRuntimeApp::RuntimeRenderSession;

using SagaRuntimeApp::RuntimeTriggerSession;

class AcceptingNamedActionTarget final : public Play::INamedActionTarget
{
public:
    bool InvokeNamedAction(
        std::string_view, std::string_view, std::string_view) override
    { return true; }
};

class CapturingBackend final : public SagaEngine::Render::Backend::IRenderBackend
{
public:
    void SetFrame(const std::uint32_t width, const std::uint32_t height,
                  const int variant)
    {
        capture_.width = width;
        capture_.height = height;
        capture_.rowPitch = width * 4U;
        capture_.pixels.assign(static_cast<std::size_t>(capture_.rowPitch) * height, 0U);
        for (std::size_t offset = 3; offset < capture_.pixels.size(); offset += 4)
            capture_.pixels[offset] = 255U;
        if (variant == 0) return;
        const auto startX = width * 20U / 100U;
        const auto startY = height * 65U / 100U;
        const auto regionWidth = std::max(1U, width * 60U / 100U);
        const auto regionHeight = std::max(1U, height * 30U / 100U);
        for (std::uint32_t y = 0; y < regionHeight; ++y)
            for (std::uint32_t x = 0; x < regionWidth; ++x)
            {
                const bool marked = variant == 1 ? ((x + y) % 2U == 0U) :
                    ((x * 3U + y) % 4U == 0U);
                if (!marked) continue;
                const auto offset = static_cast<std::size_t>(startY + y) * capture_.rowPitch +
                    static_cast<std::size_t>(startX + x) * 4U;
                capture_.pixels[offset] = 255U;
                capture_.pixels[offset + 1] = 255U;
                capture_.pixels[offset + 2] = 255U;
            }
    }

    bool Initialize(const SagaEngine::Render::Backend::SwapchainDesc&) override { return true; }
    void Shutdown() override {}
    void OnResize(std::uint32_t, std::uint32_t) override {}
    SagaEngine::Render::World::MeshId CreateMesh(
        const SagaEngine::Render::MeshAsset&) override
    { return static_cast<SagaEngine::Render::World::MeshId>(1); }
    SagaEngine::Render::World::MaterialId CreateMaterial(
        const SagaEngine::Render::MaterialRuntime&) override
    { return static_cast<SagaEngine::Render::World::MaterialId>(1); }
    void DestroyMesh(SagaEngine::Render::World::MeshId) override {}
    void DestroyMaterial(SagaEngine::Render::World::MaterialId) override {}
    SagaEngine::Render::TextureHandle CreateTexture(
        std::uint32_t, std::uint32_t, const std::uint8_t*) override
    { return static_cast<SagaEngine::Render::TextureHandle>(1); }
    void DestroyTexture(SagaEngine::Render::TextureHandle) override {}
    void BeginFrame() override {}
    void Submit(const SagaEngine::Render::Scene::Camera&,
                const SagaEngine::Render::Scene::RenderView&) override {}
    void EndFrame() override {}

    bool CaptureCurrentColorFrame(
        SagaEngine::Render::Backend::RenderFrameCapture& capture) override
    {
        capture = capture_;
        return true;
    }

private:
    SagaEngine::Render::Backend::RenderFrameCapture capture_;
};

TEST(RuntimeLaunchSessionTests, RejectsMalformedEnvelopeThroughItsParser)
{
    ScopedFiles files;
    const auto envelope = files.Write("launch.json", R"({"schemaVersion":2})");
    const auto result = RuntimeLaunchSession::ReadEnvelope(envelope);
    ASSERT_FALSE(result.diagnostics.empty());
    EXPECT_EQ(result.diagnostics.front().code, "Runtime.Envelope.SchemaInvalid");
}

TEST(RuntimeArtifactSessionTests, VerifiesEveryBoundArtifactAndRejectsTampering)
{
    ScopedFiles files;
    const auto path = files.Write("artifact.bin", "verified bytes");
    const auto identity = Play::ArtifactIdentity{
        "scene", Play::Sha256Bytes("verified bytes")};
    std::vector<Play::RuntimeDiagnostic> diagnostics;
    EXPECT_TRUE(RuntimeArtifactSession::VerifyFiles(
        {{identity.logicalId, path}}, {identity}, diagnostics));
    EXPECT_TRUE(diagnostics.empty());

    files.Write("artifact.bin", "tampered bytes");
    EXPECT_FALSE(RuntimeArtifactSession::VerifyFiles(
        {{identity.logicalId, path}}, {identity}, diagnostics));
    ASSERT_FALSE(diagnostics.empty());
    EXPECT_EQ(diagnostics.back().code, "Runtime.Launch.ArtifactHashMismatch");
}

TEST(RuntimeTriggerSessionTests, TriggerFollowsParentMotionAndLiveDetach)
{
    Play::RuntimeSceneArtifact scene;
    Play::RuntimeSceneEntity zone;
    zone.entityId = "zone";
    zone.parentEntityId = "lift";
    zone.triggerVolume.emplace().acceptedCategory = "player";
    Play::RuntimeSceneEntity player;
    player.entityId = "player";
    player.triggerParticipant.emplace().category = "player";
    player.transform.position[0] = 10.0;
    scene.entities = {zone, player, {.entityId = "lift"}};
    RuntimeWorld world(scene);
    AcceptingNamedActionTarget target;
    Play::ScriptEventBindingDispatcher dispatcher(target);
    ASSERT_TRUE(dispatcher.Build(scene).empty());
    RuntimeTriggerSession triggers(world, dispatcher);
    ASSERT_TRUE(triggers.Tick().empty());
    EXPECT_EQ(triggers.OverlapCount(), 0u);
    ASSERT_TRUE(world.Script().SetPosition(world.Handle("lift"), {10, 0, 0}).Succeeded());
    EXPECT_FLOAT_EQ(world.WorldTransforms().at(0).position.x, 10);
    ASSERT_TRUE(triggers.Tick().empty());
    EXPECT_EQ(triggers.OverlapCount(), 1u);
    ASSERT_TRUE(world.Script().SetActive(world.Handle("lift"), false).Succeeded());
    ASSERT_TRUE(triggers.Tick().empty());
    EXPECT_EQ(triggers.OverlapCount(), 0u);
    ASSERT_TRUE(world.Script().SetActive(world.Handle("lift"), true).Succeeded());
    ASSERT_TRUE(world.Script().SetVisible(world.Handle("lift"), false).Succeeded());
    ASSERT_TRUE(triggers.Tick().empty());
    EXPECT_EQ(triggers.OverlapCount(), 1u);
    ASSERT_TRUE(world.Script().ClearParent(world.Handle("zone")));
    EXPECT_FLOAT_EQ(world.WorldTransforms().at(0).position.x, 0);
    ASSERT_TRUE(triggers.Tick().empty());
    EXPECT_EQ(triggers.OverlapCount(), 0u);
}

TEST(RuntimeTriggerSessionTests, DispatchesEnterAndExitOnceAcrossTicksAndReset)
{
    class Recorder final : public Play::INamedActionTarget
    {
    public:
        bool InvokeNamedAction(std::string_view, std::string_view action, std::string_view) override
        {
            actions.emplace_back(action);
            return true;
        }
        std::vector<std::string> actions;
    } target;

    Play::RuntimeSceneArtifact scene;
    Play::RuntimeSceneEntity zone;
    zone.entityId = "zone";
    zone.triggerVolume.emplace().acceptedCategory = "player";
    zone.scriptBehaviors.emplace_back().behaviorModuleId = "game";
    for (const auto event : {"TriggerEnter", "TriggerExit"})
        zone.eventBindings.push_back({event, "zone", "zone", "game", "", event});
    scene.entities.push_back(zone);
    Play::RuntimeSceneEntity player;
    player.entityId = "player";
    player.triggerParticipant.emplace().category = "player";
    scene.entities.push_back(player);
    RuntimeWorld world(scene);
    Play::ScriptEventBindingDispatcher dispatcher(target);
    ASSERT_TRUE(dispatcher.Build(scene).empty());
    RuntimeTriggerSession triggers(world, dispatcher);
    ASSERT_TRUE(triggers.Tick().empty());
    ASSERT_TRUE(triggers.Tick().empty());
    const auto handle = world.Handle("player");
    ASSERT_TRUE(world.Script().SetPosition(handle, {2.0f, 0.0f, 0.0f}).Succeeded());
    ASSERT_TRUE(triggers.Tick().empty());
    ASSERT_TRUE(triggers.Tick().empty());
    ASSERT_TRUE(world.Script().SetPosition(handle, {}).Succeeded());
    ASSERT_TRUE(triggers.Tick().empty());
    ASSERT_TRUE(world.Script().SetActive(handle, false).Succeeded());
    ASSERT_TRUE(triggers.Tick().empty());
    ASSERT_TRUE(world.Script().SetActive(handle, true).Succeeded());
    ASSERT_TRUE(triggers.Tick().empty());
    triggers.Reset();
    EXPECT_EQ(triggers.OverlapCount(), 0u);
    EXPECT_EQ(dispatcher.DispatchCount(), 0u);
    ASSERT_TRUE(triggers.Tick().empty());
    EXPECT_EQ(target.actions, (std::vector<std::string>{"TriggerEnter", "TriggerExit",
        "TriggerEnter", "TriggerExit", "TriggerEnter", "TriggerEnter"}));
}

TEST(RuntimeGameplaySessionTests, FixedStepRunsPhysicsBeforeEventsAndTriggersAfterEvents)
{
    Play::RuntimeSceneArtifact scene;
    Play::RuntimeSceneEntity zone;
    zone.entityId = "zone";
    zone.triggerVolume.emplace().acceptedCategory = "player";
    zone.transform.position[0] = 10.0;
    Play::RuntimeSceneEntity player;
    player.entityId = "player";
    player.triggerParticipant.emplace().category = "player";
    Play::RuntimeSceneEntity floor;
    floor.entityId = "floor";
    floor.collider.emplace();
    scene.entities = {zone, player, floor};
    RuntimeWorld world(scene);
    RuntimeScriptInputPort input(RuntimeScriptInputPort::Policy{});
    AcceptingNamedActionTarget target;
    Play::ScriptEventBindingDispatcher dispatcher(target);
    ASSERT_TRUE(dispatcher.Build(scene).empty());
    RuntimeTriggerSession triggers(world, dispatcher);
    SagaRuntimeApp::RuntimePhysicsSession physics(world);
    bool delivered = false;
    const auto observer = world.Script().State().Observers().Observe<SagaEngine::ECS::TransformComponent>(
        SagaEngine::ECS::ComponentEvent::Modified, [&](auto) {
            EXPECT_EQ(physics.BodyCount(), 1u);
            EXPECT_EQ(triggers.OverlapCount(), 0u);
            delivered = true;
        });
    ASSERT_NE(observer, 0u);
    RuntimeGameplaySession session(world, input, triggers, [&](double dt) {
        EXPECT_DOUBLE_EQ(dt, 1.0 / 60.0);
        EXPECT_EQ(physics.BodyCount(), 0u);
        return world.Script().SetPosition(world.Handle("zone"), {}).Succeeded();
    }, [] { return RuntimeGameplayOwnershipCounters{}; }, &physics);
    ASSERT_TRUE(session.AdvanceFrame());
    EXPECT_TRUE(delivered);
    EXPECT_EQ(triggers.OverlapCount(), 1u);
    EXPECT_EQ(session.TickCount(), 1u);
}

TEST(RuntimeGameplaySessionTests, InputEdgesSurviveZeroTicksAndExpireDuringCatchUp)
{
    RuntimeWorld world({});
    RuntimeScriptInputPort input(RuntimeScriptInputPort::Policy{{"demo", {"Use"}}});
    AcceptingNamedActionTarget target;
    Play::ScriptEventBindingDispatcher dispatcher(target);
    RuntimeTriggerSession triggers(world, dispatcher);
    SagaEngine::Scripting::ScriptStateContext context{};
    context.behaviorId = "demo";
    using State = SagaEngine::Scripting::ScriptLogicalInputState;
    const auto read = [&](State state) { return input.Query(context, "Use", state).value; };
    std::vector<int> samples;
    RuntimeGameplaySession session(world, input, triggers, [&](double)
    {
        samples.push_back((read(State::Pressed) ? 1 : 0) | (read(State::Held) ? 2 : 0) |
                          (read(State::Released) ? 4 : 0));
        return true;
    }, [] { return RuntimeGameplayOwnershipCounters{}; });
    ASSERT_TRUE(session.Advance(1.0 / 120, {"Use"}, {"Use"}));
    EXPECT_TRUE(samples.empty());
    ASSERT_TRUE(session.Advance(1.0 / 120));
    EXPECT_EQ(samples, (std::vector<int>{5}));
    session.SubmitInput({"Use"}, {}, {"Use"});
    EXPECT_TRUE(read(State::Pressed));
    EXPECT_TRUE(read(State::Released));
    ASSERT_TRUE(session.AdvanceFrame());
    ASSERT_TRUE(session.Advance(3.0 / 60, {"Use"}, {"Use"}));
    ASSERT_TRUE(session.Advance(2.0 / 60));
    EXPECT_EQ(samples, (std::vector<int>{5, 5, 3, 2, 2, 4, 0}));
    session.SubmitInput({"Use"}, {"Use"}, {});
    session.Reset();
    ASSERT_TRUE(session.AdvanceFrame());
    EXPECT_EQ(samples.back(), 0);

    Play::RuntimeInputMapArtifact map;
    map.actions.push_back({"Use", "Use", "Gameplay", {{"Keyboard", "E", "E", "Keyboard E"}}});
    ASSERT_TRUE(input.Configure(map));
    unsigned sends = 0;
    ASSERT_TRUE(input.ConnectInput({"", "", {{"Use", SagaEngine::Input::kButtonInteract}}}, 1,
        [&](auto) { ++sends; return true; }));
    ASSERT_TRUE(session.Advance(1.0 / 120));
    EXPECT_EQ(sends, 0u);
    ASSERT_TRUE(session.Advance(5.0 / 120));
    EXPECT_EQ(sends, 3u);
}

TEST(RuntimeGameplaySessionTests, WallTimeAdvancesTheSameNumberOfTicksAtDifferentRenderRates)
{
    for (const int fps : {30, 60, 120, 144})
    {
        SCOPED_TRACE(fps);
        RuntimeWorld world({});
        RuntimeScriptInputPort input(RuntimeScriptInputPort::Policy{});
        AcceptingNamedActionTarget target;
        Play::ScriptEventBindingDispatcher dispatcher(target);
        RuntimeTriggerSession triggers(world, dispatcher);
        double simulated = 0;
        RuntimeGameplaySession session(world, input, triggers, [&](double dt)
        {
            simulated += dt;
            return true;
        }, [] { return RuntimeGameplayOwnershipCounters{}; });
        EXPECT_FALSE(session.AdvanceElapsed(-1.0));
        for (int frame = 0; frame < fps * 10; ++frame)
        {
            session.SubmitInput({}, {}, {});
            ASSERT_TRUE(session.AdvanceElapsed(1.0 / fps));
        }
        EXPECT_EQ(session.TickCount(), 600u);
        EXPECT_NEAR(simulated, 10.0, 1e-9);
        ASSERT_TRUE(session.AdvanceElapsed(5.0));
        EXPECT_EQ(session.TickCount(), 615u) << "A stalled frame catches up at most a quarter second";
        ASSERT_TRUE(session.AdvanceElapsed(0.2, [] { return true; }));
        EXPECT_EQ(session.TickCount(), 616u) << "Stop after the tick that requested another scene";
        ASSERT_TRUE(session.AdvanceElapsed(0));
        EXPECT_EQ(session.TickCount(), 616u);
    }
}

TEST(RuntimeGameplaySessionTests, MouseDeltasAndClicksWaitForOneTickWhileHeldAxesPersist)
{
    Play::RuntimeSceneArtifact scene;
    scene.entities.push_back({.entityId = "door", .name = "Door"});
    RuntimeWorld world(scene);
    RuntimeScriptInputPort input(RuntimeScriptInputPort::Policy{{"demo", {"Look", "Wheel"}}});
    Play::RuntimeInputMapArtifact map;
    map.actions.push_back({"Look", "Look", "Gameplay",
        {{"Mouse", "Motion", "Mouse", "Mouse Motion"},
         {"Keyboard", "W", "W", "Keyboard W", "PositiveY"}}, "", true, "Axis2D"});
    map.actions.push_back({"Wheel", "Wheel", "Gameplay",
        {{"Mouse", "Wheel", "Wheel", "Mouse Wheel"}}, "", true, "Axis1D"});
    ASSERT_TRUE(input.Configure(map));
    AcceptingNamedActionTarget target;
    Play::ScriptEventBindingDispatcher dispatcher(target);
    RuntimeTriggerSession triggers(world, dispatcher);
    SagaEngine::Scripting::ScriptStateContext context{};
    context.behaviorId = "demo";
    std::vector<double> x, y, wheel;
    std::vector<bool> clicked;
    RuntimeGameplaySession session(world, input, triggers, [&](double)
    {
        const auto look = input.GetVector(context, "Look");
        x.push_back(look.x);
        y.push_back(look.y);
        wheel.push_back(input.GetValue(context, "Wheel").value);
        clicked.push_back(input.Clicked().IsValid());
        return true;
    }, [] { return RuntimeGameplayOwnershipCounters{}; });

    SagaEngine::Input::RawInputFrame raw;
    raw.keys = {{SagaEngine::Input::KeyCode::W, true}};
    raw.mouseMoves = {{0, 0, 4, -3, 1}};
    raw.mouseScrolls = {{0, 1, false, 2}};
    input.Poll(raw, false, "");
    input.SetClicked(world.Handle("door"));
    session.SubmitInput({}, {}, {});
    ASSERT_TRUE(session.AdvanceElapsed(1.0 / 120));
    EXPECT_TRUE(x.empty());
    raw.keys.clear();
    raw.mouseMoves = {{0, 0, -1, 1, 3}};
    input.Poll(raw, false, "");
    session.SubmitInput({}, {}, {});
    ASSERT_TRUE(session.AdvanceElapsed(3.0 / 120));
    EXPECT_EQ(x, (std::vector<double>{3, 0}));
    EXPECT_EQ(y, (std::vector<double>{2, 1}));
    EXPECT_EQ(wheel, (std::vector<double>{2, 0}));
    EXPECT_EQ(clicked, (std::vector<bool>{true, false}));
    input.Poll(raw, false, "");
    input.SetClicked(world.Handle("door"));
    session.Reset();
    ASSERT_TRUE(session.AdvanceFrame());
    EXPECT_EQ(x.back(), 0);
    EXPECT_EQ(wheel.back(), 0);
    EXPECT_FALSE(clicked.back());
}

TEST(RuntimeGameplaySessionTests, LiveOwnershipQueryIsNotAConstructorSnapshot)
{
    RuntimeWorld world({});
    RuntimeScriptInputPort input(RuntimeScriptInputPort::Policy{});
    AcceptingNamedActionTarget target;
    Play::ScriptEventBindingDispatcher dispatcher(target);
    RuntimeTriggerSession triggers(world, dispatcher);
    RuntimeGameplayOwnershipCounters ownerState{
        .runtimeEntities = 1,
        .scriptInstances = 2,
        .triggerBindings = 3,
        .stateKeys = 4,
        .pendingCollectibleRespawns = 5};
    RuntimeGameplaySession session(world, input, triggers,
        [](double) { return true; },
        [&] { return ownerState; });

    EXPECT_EQ(session.LiveOwnershipCounters(), ownerState);
    ownerState.runtimeEntities = 6;
    ownerState.scriptInstances = 7;
    ownerState.triggerBindings = 8;
    ownerState.stateKeys = 9;
    ownerState.pendingCollectibleRespawns = 10;
    EXPECT_EQ(session.LiveOwnershipCounters(), ownerState);
}

TEST(RuntimeRenderSessionTests, UninitializedShutdownIsIdempotent)
{
    RuntimeWorld world({});
    const std::map<std::string, std::filesystem::path> artifacts;
    std::vector<Play::RuntimeDiagnostic> diagnostics;
    RuntimeRenderSession render(world, artifacts, diagnostics, {});
    EXPECT_TRUE(render.ShouldClose());
    EXPECT_EQ(render.Width(), 0U);
    EXPECT_EQ(render.Height(), 0U);
    render.Shutdown();
    render.Shutdown();
    EXPECT_TRUE(diagnostics.empty());
}

TEST(RuntimeEvidenceSessionTests, CapturesMeaningfulPixelsAsPpm)
{
    ScopedFiles files;
    CapturingBackend backend;
    RuntimeEvidenceSession evidence(files.Root());
    backend.SetFrame(20, 20, 0);
    ASSERT_TRUE(evidence.BeginNamedFrame(backend,
        RuntimeEvidenceCaptureRequest{"test-frame", 7, "E", "[E] Open Door", false, 0U, {}},
        {4.0F, 13.0F, 12.0F, 6.0F}, 1.0F));
    backend.SetFrame(20, 20, 1);
    ASSERT_TRUE(evidence.EndNamedFrame(backend, 2U));
    EXPECT_TRUE(evidence.HasMeaningfulPixels());
    ASSERT_EQ(evidence.Records().size(), 2U);
    EXPECT_EQ(evidence.Records()[0].name, "world-baseline");
    EXPECT_EQ(evidence.Records()[0].frameIndex, 7U);
    EXPECT_EQ(evidence.Records()[1].name, "test-frame");
    EXPECT_EQ(evidence.Records()[1].preOverlayFrameIndex, 7U);
    EXPECT_EQ(evidence.Records()[1].promptBindingLabel, "E");
    EXPECT_GE(evidence.Records()[1].baselineDifferencePixelCount, 32U);
    EXPECT_GE(evidence.Records()[1].baselineRgbAbsoluteDifference, 2048U);
    const auto path = files.Root() / "test-frame.ppm";
    EXPECT_GT(std::filesystem::file_size(path), 8U);
    EXPECT_GT(std::filesystem::file_size(
        files.Root() / "test-frame-pre-overlay.ppm"), 8U);
}

TEST(RuntimeEvidenceSessionTests, BindsNamedFramesToSemanticAndPixelMetrics)
{
    ScopedFiles files;
    CapturingBackend backend;
    RuntimeEvidenceSession evidence(files.Root());
    backend.SetFrame(20, 20, 0);
    ASSERT_TRUE(evidence.BeginNamedFrame(backend,
        RuntimeEvidenceCaptureRequest{"e-open", 0, "E", "[E] Open Door", false, 0U, {}},
        {4.0F, 13.0F, 12.0F, 6.0F}, 1.0F));
    backend.SetFrame(20, 20, 1);
    ASSERT_TRUE(evidence.EndNamedFrame(backend, 2U));
    backend.SetFrame(20, 20, 0);
    ASSERT_TRUE(evidence.BeginNamedFrame(backend,
        RuntimeEvidenceCaptureRequest{"e-close", 30, "E", "[E] Close Door", true,
                                      0U, "e-open"},
        {4.0F, 13.0F, 12.0F, 6.0F}, 1.0F));
    backend.SetFrame(20, 20, 2);
    ASSERT_TRUE(evidence.EndNamedFrame(backend, 2U));
    backend.SetFrame(30, 24, 0);
    ASSERT_TRUE(evidence.BeginNamedFrame(backend,
        RuntimeEvidenceCaptureRequest{"e-resized", 245, "E", "[E] Open Door", false,
                                      0U, "e-close"},
        {6.0F, 15.0F, 18.0F, 7.0F}, 1.0F));
    backend.SetFrame(30, 24, 1);
    ASSERT_TRUE(evidence.EndNamedFrame(backend, 2U));

    ASSERT_EQ(evidence.Records().size(), 4U);
    const auto& baseline = evidence.Records()[0];
    const auto& open = evidence.Records()[1];
    const auto& close = evidence.Records()[2];
    const auto& resized = evidence.Records()[3];
    EXPECT_EQ(baseline.baselineDifferencePixelCount, 0U);
    EXPECT_GT(open.nonBackgroundPixelCount, 0U);
    EXPECT_GT(open.baselineDifferencePixelCount, 0U);
    EXPECT_GT(open.baselineRgbAbsoluteDifference, 0U);
    EXPECT_GT(close.priorSemanticDifferencePixelCount, 0U);
    EXPECT_GT(resized.baselineDifferencePixelCount, 0U);
    EXPECT_EQ(resized.width, 30U);
    EXPECT_EQ(resized.height, 24U);
    EXPECT_FALSE(evidence.BeginNamedFrame(backend,
        RuntimeEvidenceCaptureRequest{"e-open", 999, "E", "stale", false, 0U, {}},
        {6.0F, 15.0F, 18.0F, 7.0F}, 1.0F));
    EXPECT_FALSE(evidence.BeginNamedFrame(backend,
        RuntimeEvidenceCaptureRequest{"../escape", 999, {}, {}, false, 0U, {}},
        {6.0F, 15.0F, 18.0F, 7.0F}, 1.0F));
}

TEST(RuntimeFrameLoopTests, RejectsLegacyModeBeforeOpeningAnEnvelope)
{
    const auto result = SagaRuntimeApp::RunRuntimeFrameLoop({}, true, false, true);
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.exitCode, 2);
    EXPECT_EQ(result.diagnosticId, SagaRuntimeApp::RuntimeHostDiagnostics::GenericProjectModeUnsupported);
}

TEST(RuntimeFrameLoopTests, InvalidManifestDoesNotPublishReadyOrDuplicateDiagnostics)
{
    using namespace SagaRuntimeApp;
    ScopedFiles files;
    Play::ResolvedLocalLaunchEnvelope envelope;
    envelope.canonicalManifestPath = files.Write("manifest.json", "{}");
    envelope.startupReadyPath = files.Root() / "ready.json";
    RuntimeGameplayResultContext result;
    result.resultPath = files.Root() / "result.json";
    RuntimePlayArtifacts artifacts;
    std::vector<Play::RuntimeDiagnostic> diagnostics;
    const auto error = RuntimeArtifactSession::Load(envelope, diagnostics, result, artifacts);
    ASSERT_TRUE(error);
    EXPECT_EQ(error->code, "Runtime.Launch.ManifestInvalid");
    const auto count = diagnostics.size();
    EXPECT_FALSE(WriteRuntimeFailure(result, diagnostics, *error).ok);
    const auto output = nlohmann::json::parse(RuntimeLaunchSession::ReadFile(result.resultPath));
    EXPECT_EQ(output.at("exitClassification"), "LaunchValidationFailure");
    EXPECT_EQ(output.at("runtimeDiagnostics").size(), count);
    EXPECT_FALSE(std::filesystem::exists(envelope.startupReadyPath));
}

TEST(RuntimeControlPortTests, FindsASceneByIdOrFileNameAndRefusesTheRest)
{
    using namespace SagaRuntimeApp;
    RuntimeControlPort port;
    // A scene's id wins over another scene's file name.
    port.SetScenes({{"main.scene", "Main"}, {"level-2.scene", "Level2"}, {"odd", "main.scene"}},
        RuntimeSceneRule::Allowed);
    SagaEngine::Scripting::ScriptStateContext context;
    context.behaviorId = "Game.Goal";
    EXPECT_FALSE(port.RequestedScene());
    EXPECT_TRUE(port.LoadScene(context, "Level2").Succeeded());
    EXPECT_EQ(port.RequestedScene(), std::optional<std::size_t>(1));
    EXPECT_TRUE(port.LoadScene(context, "main.scene").Succeeded());
    EXPECT_EQ(port.RequestedScene(), std::optional<std::size_t>(0));
    port.ClearScene();

    testing::internal::CaptureStdout();
    EXPECT_FALSE(port.LoadScene(context, "Level9").Succeeded());
    EXPECT_FALSE(port.LoadScene(context, "Level9").Succeeded());
    EXPECT_FALSE(port.LoadScene(context, "").Succeeded());
    const auto output = testing::internal::GetCapturedStdout();
    EXPECT_FALSE(port.RequestedScene());
    const auto first = output.find("Game.Goal: World.LoadScene(\"Level9\")");
    ASSERT_NE(first, std::string::npos) << output;
    EXPECT_EQ(output.find("Level9", first + 45), std::string::npos) << output;
    EXPECT_NE(output.find("Main, Level2"), std::string::npos) << output;
    EXPECT_FALSE(port.Requested());
}

TEST(RuntimeControlPortTests, FindsASceneByTheNameTheCreatorGaveIt)
{
    using namespace SagaRuntimeApp;
    RuntimeControlPort port;
    port.SetScenes({{"empty-2d-project.scene", "Main"}, {"level-2.scene", "Level2"}, {"boss.scene", "Boss"}},
        RuntimeSceneRule::Allowed);
    // A scene made as "Level 2" is saved as Level2.sagascene.
    EXPECT_EQ(port.FindScene("Level 2"), std::optional<std::size_t>(1));
    EXPECT_EQ(port.FindScene("level 2"), std::optional<std::size_t>(1));
    EXPECT_EQ(port.FindScene("level-2"), std::optional<std::size_t>(1));
    EXPECT_EQ(port.FindScene("main"), std::optional<std::size_t>(0));
    EXPECT_EQ(port.FindScene("BOSS"), std::optional<std::size_t>(2));
    EXPECT_FALSE(port.FindScene("Level 3"));
    EXPECT_FALSE(port.FindScene(" - "));
    // A name that fits two scenes picks neither.
    port.SetScenes({{"level-2.scene", "Level2"}, {"other.scene", "Level_2"}}, RuntimeSceneRule::Allowed);
    EXPECT_FALSE(port.FindScene("Level 2"));
    EXPECT_EQ(port.FindScene("Level_2"), std::optional<std::size_t>(1));
}

TEST(RuntimeControlPortTests, NoNameStartsTheRunningSceneAgain)
{
    using namespace SagaRuntimeApp;
    RuntimeControlPort port;
    port.SetScenes({{"main.scene", "Main"}, {"level-2.scene", "Level2"}}, RuntimeSceneRule::Allowed);
    port.SetCurrentScene("level-2.scene");
    SagaEngine::Scripting::ScriptStateContext context;
    context.behaviorId = "Game.Retry";
    EXPECT_TRUE(port.LoadScene(context, "").Succeeded());
    EXPECT_EQ(port.RequestedScene(), std::optional<std::size_t>(1));
}

TEST(RuntimeControlPortTests, PlayersFollowTheServerInsteadOfChoosing)
{
    using namespace SagaRuntimeApp;
    RuntimeControlPort port;
    port.SetScenes({{"main.scene", "Main"}, {"level-2.scene", "Level2"}},
        RuntimeSceneRule::PlayersFollowServer);
    testing::internal::CaptureStdout();
    EXPECT_FALSE(port.LoadScene({}, "Level2").Succeeded());
    EXPECT_NE(testing::internal::GetCapturedStdout().find("only the server"), std::string::npos);
    EXPECT_FALSE(port.RequestedScene());
    // It still finds the scene the server names.
    EXPECT_EQ(port.FindScene("level-2.scene"), std::optional<std::size_t>(1));
}

namespace
{
using ProfileOperation = RuntimeScriptInputPort::ProfileOp;
using ProfileStatus = RuntimeScriptInputPort::ProfileStatus;

} // namespace

class ZoneBaselineTests : public testing::Test
{
protected:
    using Key = SagaEngine::Input::KeyCode;
    ScopedFiles files;
    RuntimeScriptInputPort port{{}};
    SagaRuntimeApp::RuntimeZoneInput zone{port};
    const std::filesystem::path file = files.Root() / "walk.sagainput";
    const std::filesystem::path reference = files.Root() / "walk.sagazone";
    const SagaRuntimeApp::InputBaselineOptions save{reference, {}};
    const SagaRuntimeApp::InputBaselineOptions check{{}, reference};

    void SetUp() override
    {
        ASSERT_TRUE(port.Configure(ProfileMap()));
        Record(100, 3);
    }

    void Record(std::uint32_t start, unsigned length, unsigned jump = 0, unsigned gap = 0)
    {
        using namespace SagaEngine::Input;
        RuntimeScriptInputPort writer({});
        ASSERT_TRUE(writer.Configure(ProfileMap()));
        ASSERT_TRUE(writer.ConnectInput({"Move", "", {{"Jump", kButtonJump}}}, start, [](auto) { return true; }));
        ASSERT_TRUE(writer.StartInputRecording());
        for (unsigned i = 1; i <= length; ++i)
        {
            RawInputFrame frame;
            frame.frameTimestampUs = 1000ull * (start + i);
            if (i == 1) frame.keys.push_back({Key::W, true});
            if (i == jump)
            {
                frame.keys.push_back({Key::Space, true});
                frame.keys.push_back({Key::Space, false});
            }
            writer.Poll(frame, false, "");
            writer.StepNetworkInput(60, start + i - 1 + (i > 1 ? gap : 0));
        }
        auto tape = writer.TakeInputRecording();
        ASSERT_TRUE(tape);
        ASSERT_EQ(tape->Save(file), ReplayResult::Ok);
    }
};

TEST_F(ZoneBaselineTests, NormalizesTimeAndReportsInputBeforeItsConsequence)
{
    ASSERT_TRUE(zone.Replay(file, {}, save)) << zone.Error();
    const auto hash = zone.Report().hash;
    Record(800, 3);
    ASSERT_TRUE(zone.Replay(file, hash, check)) << zone.Error();
    EXPECT_FALSE(zone.Report().difference);
    Record(800, 3, 2);
    EXPECT_FALSE(zone.Replay(file, hash, check));
    ASSERT_TRUE(zone.Report().difference);
    const auto diff = *zone.Report().difference;
    EXPECT_EQ(diff.command, 2u);
    EXPECT_EQ(diff.tickOffset, 1u);
    EXPECT_STREQ(diff.field, "input.buttons");
    EXPECT_EQ(diff.expected, 0);
    EXPECT_EQ(diff.actual, SagaEngine::Input::kButtonJump);
    EXPECT_EQ(port.CommandStream(), nullptr);
    Record(500, 3, 0, 4);
    EXPECT_FALSE(zone.Replay(file, {}, check));
    ASSERT_TRUE(zone.Report().difference);
    EXPECT_STREQ(zone.Report().difference->field, "input.tickOffset");
    EXPECT_EQ(zone.Report().difference->expected, 1);
    EXPECT_EQ(zone.Report().difference->actual, 5);
}

TEST_F(ZoneBaselineTests, FindsMissingAndExtraCommandsWithoutIndexingPastTheShorterTape)
{
    ASSERT_TRUE(zone.Replay(file, {}, save)) << zone.Error();
    for (unsigned count : {2u, 4u})
    {
        Record(100, count);
        EXPECT_FALSE(zone.Replay(file, {}, check));
        ASSERT_TRUE(zone.Report().difference);
        const auto& diff = *zone.Report().difference;
        EXPECT_STREQ(diff.field, "input.present");
        EXPECT_EQ(diff.command, count == 2 ? 3u : 4u);
        EXPECT_EQ(diff.tickOffset, diff.command - 1);
        EXPECT_EQ(diff.expected, count == 2 ? 1 : 0);
        EXPECT_EQ(diff.actual, count == 2 ? 0 : 1);
    }
}

TEST_F(ZoneBaselineTests, EarlierAuthorityChangeWinsOverLaterInputAndLengthChanges)
{
    using namespace SagaEngine::ServerAuthority::Simulation;
    ASSERT_TRUE(zone.Replay(file, {}, save)) << zone.Error();
    Record(100, 4, 3);
    ASSERT_TRUE(port.ConnectInput({"Move", "", {{"Jump", SagaEngine::Input::kButtonJump}}},
        1, [](auto) { return true; }));
    SagaEngine::Input::InputReplay tape;
    ASSERT_EQ(tape.Load(file, *port.CommandStream(), 60), SagaEngine::Input::ReplayResult::Ok);
    SagaRuntimeApp::RuntimeInputBaseline trace;
    ASSERT_TRUE(trace.Prepare(check, tape).empty());
    AuthoritativeMovementResult result;
    result.decision = AuthoritativeMovementDecision::Accepted;
    result.inputSequence = 1;
    result.finalPosition.z = 6.f * (1.f / 60.f);
    trace.Observe(result);
    result.inputSequence = 2;
    result.finalPosition.x = -0.25f;
    trace.Observe(result);
    SagaRuntimeApp::ZoneInputReport report;
    EXPECT_FALSE(trace.Finish(report, false).empty());
    ASSERT_TRUE(report.difference);
    EXPECT_EQ(report.difference->command, 2u);
    EXPECT_STREQ(report.difference->field, "zone.position.x");
    EXPECT_EQ(report.difference->expected, 0);
    EXPECT_EQ(report.difference->actual, -0.25);
}

TEST_F(ZoneBaselineTests, StopAndRestartAreAcceptedAndStillIdentifyTheFirstInputDifference)
{
    using namespace SagaEngine::Input;
    ASSERT_TRUE(zone.Replay(file, {}, save)) << zone.Error();
    RuntimeScriptInputPort writer({});
    ASSERT_TRUE(writer.Configure(ProfileMap()));
    ASSERT_TRUE(writer.ConnectInput({"Move", "", {{"Jump", kButtonJump}}}, 1, [](auto) { return true; }));
    ASSERT_TRUE(writer.StartInputRecording());
    // The zone derives the displacement from the button state on each tick.
    for (bool held : {true, false, true})
    {
        RawInputFrame raw;
        raw.keys = {{KeyCode::W, held}};
        writer.Poll(raw, false, "");
        writer.StepNetworkInput(60);
    }
    auto tape = writer.TakeInputRecording();
    ASSERT_TRUE(tape);
    const auto stopStart = files.Root() / "restart.sagainput";
    ASSERT_EQ(tape->Save(stopStart), ReplayResult::Ok);
    const auto stopped = files.Root() / "restart.sagazone";
    ASSERT_TRUE(zone.Replay(stopStart, {}, {stopped, {}})) << zone.Error();
    EXPECT_EQ(zone.Acknowledged(), 3u);
    EXPECT_EQ(zone.Report().commands, 3u);
    EXPECT_NEAR(zone.Report().z, .2f, .00001f);
    ASSERT_TRUE(zone.Replay(stopStart, {}, {{}, stopped})) << zone.Error();
    EXPECT_FALSE(zone.Report().difference);
    EXPECT_FALSE(zone.Replay(stopStart, {}, check));
    ASSERT_TRUE(zone.Report().difference);
    EXPECT_STREQ(zone.Report().difference->field, "input.moveY");
    EXPECT_EQ(zone.Report().difference->command, 2u);
}

TEST_F(ZoneBaselineTests, RejectedAuthorityResultNeverPublishesAPartialBaseline)
{
    using namespace SagaEngine::Input;
    ASSERT_TRUE(port.ConnectInput({"Move", "", {{"Jump", kButtonJump}}}, 1, [](auto) { return true; }));
    InputReplay tape;
    ASSERT_EQ(tape.Load(file, *port.CommandStream(), 60), ReplayResult::Ok);
    SagaRuntimeApp::RuntimeInputBaseline trace;
    ASSERT_TRUE(trace.Prepare(save, tape).empty());
    SagaRuntimeApp::ZoneInputReport report;
    report.difference = SagaRuntimeApp::ZoneInputDifference{3, 2, "zone.accepted", 1, 0};
    EXPECT_FALSE(trace.Finish(report, false).empty());
    ASSERT_TRUE(report.difference);
    EXPECT_EQ(report.difference->command, 3u);
    EXPECT_FALSE(std::filesystem::exists(reference));
}

TEST_F(ZoneBaselineTests, FailedOrConflictingRunsCannotReplaceABaseline)
{
    ASSERT_TRUE(zone.Replay(file));
    auto wrong = zone.Report().hash;
    wrong.front() = wrong.front() == '0' ? '1' : '0';
    EXPECT_FALSE(zone.Replay(file, wrong, save));
    EXPECT_FALSE(std::filesystem::exists(reference));
    ASSERT_TRUE(zone.Replay(file, {}, save)) << zone.Error();
    EXPECT_FALSE(zone.Replay(file, {}, save));
    EXPECT_EQ(zone.Acknowledged(), 0u);
    ASSERT_TRUE(zone.Replay(file, {}, check)) << zone.Error();
    auto bytes = RuntimeLaunchSession::ReadFile(reference);
    ASSERT_GT(bytes.size(), 32u);
    bytes[31] ^= 1;
    files.Write("walk.sagazone", bytes);
    EXPECT_FALSE(zone.Replay(file, {}, check));
    EXPECT_NE(zone.Error().find("checksum"), std::string::npos);
    EXPECT_EQ(zone.Acknowledged(), 0u);
    EXPECT_TRUE(zone.Report().hash.empty());
    files.Write("walk.sagazone", "short");
    EXPECT_FALSE(zone.Replay(file, {}, check));
    EXPECT_EQ(port.CommandStream(), nullptr);
    SagaRuntimeApp::RuntimeInputOptions options;
    options.baseline = save;
    EXPECT_FALSE(options.Validate(false).empty());
    options.replay = file;
    EXPECT_TRUE(options.Validate(false).empty());
    options.baseline.check = reference;
    EXPECT_FALSE(options.Validate(false).empty());
}

TEST(RuntimeFrameLoopTests, HeadlessPublishesReadyBeforeTicksAndRecordsBothInteractions)
{
    using namespace SagaRuntimeApp;
    ScopedFiles files;
    Play::ResolvedLocalLaunchEnvelope envelope;
    envelope.startupReadyPath = files.Root() / "ready.json";
    envelope.playSessionId = "test-session";
    envelope.canonicalManifestHash = "test-hash";
    RuntimePlayArtifacts artifacts;
    Play::RuntimeSceneEntity door;
    door.entityId = "door";
    door.scriptBehaviors.emplace_back().behaviorModuleId = "game";
    door.scriptBehaviors.back().enabled = true;
    door.actionBindings.push_back({"Interact", "game", "", "Toggle"});
    artifacts.scene.entities.push_back(door);
    RuntimeWorld world(artifacts.scene);
    RuntimeScriptInputPort input(RuntimeScriptInputPort::Policy{{"game", {"Interact"}}});
    SagaEngine::Scripting::ScriptStateContext contextInput{};
    contextInput.behaviorId = "game";
    RuntimeStateStore state;
    RuntimeUiBinding binding;
    AcceptingNamedActionTarget target;
    Play::ScriptActionBindingDispatcher actions(target);
    ASSERT_TRUE(actions.Build(artifacts.scene).empty());
    Play::ScriptEventBindingDispatcher events(target);
    RuntimeTriggerSession triggers(world, events);
    RuntimePhysicsSession physics(world);
    RuntimePlayEvidence proof(artifacts, world);
    proof.Record(world, state, binding, artifacts.input);
    RuntimeGameplaySession gameplay(world, input, triggers, [&](double)
    {
        using State = SagaEngine::Scripting::ScriptLogicalInputState;
        const bool tapped = gameplay.TickCount() == 0 || gameplay.TickCount() == 120;
        EXPECT_EQ(input.Query(contextInput, "Interact", State::Pressed).value, tapped);
        EXPECT_EQ(input.Query(contextInput, "Interact", State::Released).value, tapped);
        EXPECT_FALSE(input.Query(contextInput, "Interact", State::Held).value);
        if (gameplay.TickCount() == 0)
        {
            const auto ready = nlohmann::json::parse(RuntimeLaunchSession::ReadFile(envelope.startupReadyPath));
            EXPECT_EQ(ready.at("playSessionId"), envelope.playSessionId);
            EXPECT_EQ(ready.at("canonicalLaunchManifestHash"), envelope.canonicalManifestHash);
            EXPECT_EQ(ready.at("status"), "Ready");
            EXPECT_TRUE(world.Script().CreateEntity("spawned").Succeeded());
        }
        return world.Script().SetPosition(world.Handle("door"),
            {0.0F, actions.DispatchCount() == 1 ? 1.0F : 0.0F, 0.0F}).Succeeded();
    }, [] { return RuntimeGameplayOwnershipCounters{}; });
    RuntimeControlPort control;
    RuntimeNetSession offline({}, world.Script(), world.EntityCount(), state, {});
    RuntimeFrameExecution run{envelope, artifacts, world, state, gameplay, physics,
        actions, binding, proof, true, control, offline, true};
    const auto error = run.RunHeadless();
    ASSERT_FALSE(error) << (error ? error->code : "");
    EXPECT_EQ(actions.DispatchCount(), 2U);
    EXPECT_EQ(gameplay.TickCount(), 240U);
    EXPECT_EQ(proof.frames, 240U);
    EXPECT_EQ(proof.observedHeights, (std::vector<double>{0, 1, 0}));
    RuntimeGameplayResultContext context;
    context.resultPath = files.Root() / "result.json";
    ASSERT_TRUE(FinishRuntimePlay(context, {}, artifacts, proof,
        actions.DispatchCount(), gameplay.TickCount(), true, true).ok);
    const auto result = nlohmann::json::parse(RuntimeLaunchSession::ReadFile(context.resultPath));
    EXPECT_EQ(result.at("observedState").at("transition"), "ClosedOpenClosed");
    EXPECT_EQ(result.at("framesExecuted"), 240U);
    EXPECT_EQ(result.at("interactionActionCount"), 2U);
}

TEST(RuntimeFrameLoopTests, HeadlessExitEndsTheCurrentTickWithoutAStopFile)
{
    using namespace SagaRuntimeApp;
    ScopedFiles files;
    Play::ResolvedLocalLaunchEnvelope envelope;
    envelope.startupReadyPath = files.Root() / "ready.json";
    envelope.stopPath = files.Root() / "stop.json";
    envelope.playSessionId = "headless-exit";
    envelope.canonicalManifestHash = "sha256:" + std::string(64, 'a');
    RuntimePlayArtifacts artifacts;
    RuntimeWorld world(artifacts.scene);
    RuntimeStateStore state;
    RuntimeScriptInputPort input(RuntimeScriptInputPort::Policy{});
    RuntimeUiBinding binding;
    RuntimeControlPort control;
    AcceptingNamedActionTarget target;
    Play::ScriptActionBindingDispatcher actions(target);
    Play::ScriptEventBindingDispatcher events(target);
    RuntimeTriggerSession triggers(world, events);
    RuntimePhysicsSession physics(world);
    RuntimePlayEvidence proof(artifacts, world);
    RuntimeNetOptions options;
    options.role = RuntimeNetRole::Client;
    RuntimeNetSession client(options, world.Script(), world.EntityCount(), state, {});
    RuntimeGameplaySession gameplay(world, input, triggers, [&](double)
    {
        // A second tick fails immediately instead of hanging the test.
        if (gameplay.TickCount() != 0) return false;
        return control.RequestExit({}).Succeeded();
    }, [] { return RuntimeGameplayOwnershipCounters{}; });
    RuntimeFrameExecution run{envelope, artifacts, world, state, gameplay, physics,
        actions, binding, proof, false, control, client, true};
    const auto error = run.RunHeadless();
    ASSERT_FALSE(error) << (error ? error->code : "");
    EXPECT_EQ(gameplay.TickCount(), 1U);
    EXPECT_TRUE(proof.gracefulStop);
    EXPECT_FALSE(std::filesystem::exists(envelope.stopPath));
}

TEST(RuntimeFrameLoopTests, ReportsReadyPublicationFailure)
{
    using namespace SagaRuntimeApp;
    ScopedFiles files;
    Play::ResolvedLocalLaunchEnvelope envelope;
    envelope.startupReadyPath = files.Write("file", "blocked") / "ready.json";
    const auto error = RuntimeLaunchSession::PublishReady(envelope);
    ASSERT_TRUE(error);
    EXPECT_EQ(error->code, "Runtime.Startup.ReadyPublishFailed");
    EXPECT_EQ(error->classification, "LaunchValidationFailure");
}

TEST(RuntimeFrameLoopTests, GraphicalChallengeRequiresMatchingVisibleScreensAndDrawCalls)
{
    using namespace SagaRuntimeApp;
    RuntimePlayArtifacts artifacts;
    auto& ui = artifacts.ui.emplace();
    ui.schemaVersion = 2;
    RuntimeWorld world({});
    RuntimePlayEvidence proof(artifacts, world);
    proof.challengeMicrogame = true;
    proof.renderEvidence = true;
    for (const auto* phase : {"PreStart", "Running", "Won"})
    {
        auto& doc = ui.documents.emplace_back();
        doc.documentId = phase;
        doc.visibilityEqualsAny = {phase};
    }
    for (const auto* phase : {"PreStart", "Running", "Won", "PreStart"})
        proof.uiStateEvidence.push_back({{"phase", phase}, {"drawCallCount", 1U},
            {"visibleDocuments", nlohmann::json::array({phase})}});
    EXPECT_TRUE(FinishRuntimePlay({}, {}, artifacts, proof, 2, 350, false, true).ok);
    proof.uiStateEvidence[2]["drawCallCount"] = 0;
    EXPECT_FALSE(FinishRuntimePlay({}, {}, artifacts, proof, 2, 350, false, true).ok);
    EXPECT_TRUE(FinishRuntimePlay({}, {}, artifacts, proof, 2, 350, false, false).ok);
}

TEST(RuntimeFrameLoopTests, RejectsMissingEnvelopeBeforeStartingSubsystems)
{
    const auto result = SagaRuntimeApp::RunRuntimeFrameLoop({}, false, false, false);
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.diagnosticId, "Runtime.Host.PlayEnvelopeRequired");
}

} // namespace
