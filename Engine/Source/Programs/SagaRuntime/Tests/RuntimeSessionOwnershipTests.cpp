// SPDX-License-Identifier: MPL-2.0

#include "RuntimeArtifactSession.h"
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

namespace
{
namespace Play = SagaRuntime::Play;
using SagaRuntimeApp::RuntimeArtifactSession;
using SagaRuntimeApp::RuntimeEvidenceCaptureRequest;
using SagaRuntimeApp::RuntimeEvidenceSession;
using SagaRuntimeApp::RuntimeGameplayOwnershipCounters;
using SagaRuntimeApp::RuntimeGameplaySession;
using SagaRuntimeApp::RuntimeLaunchSession;
using SagaRuntimeApp::RuntimeRenderSession;
using SagaRuntimeApp::RuntimeScriptInputPort;
using SagaRuntimeApp::RuntimeWorld;
using SagaRuntimeApp::RuntimeTriggerSession;

class AcceptingNamedActionTarget final : public Play::INamedActionTarget
{
public:
    bool InvokeNamedAction(
        std::string_view, std::string_view, std::string_view) override
    { return true; }
};

class ScopedFiles final
{
public:
    ScopedFiles()
        : root_(std::filesystem::current_path() / "runtime-session-ownership-tests")
    {
        std::error_code error;
        std::filesystem::remove_all(root_, error);
        std::filesystem::create_directories(root_, error);
    }

    ~ScopedFiles()
    {
        std::error_code error;
        std::filesystem::remove_all(root_, error);
    }

    const std::filesystem::path& Root() const noexcept { return root_; }

    std::filesystem::path Write(std::string_view name, std::string_view bytes) const
    {
        const auto path = root_ / name;
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return path;
    }

private:
    std::filesystem::path root_;
};

// A launch whose only script contract is the given behaviors document, with
// empty named-action and capability sets.
void WriteScriptInputLaunch(const ScopedFiles& files,
    Play::ResolvedLocalLaunchEnvelope& envelope,
    SagaRuntimeApp::RuntimePlayArtifacts& artifacts, std::string_view behaviors)
{
    artifacts.launch.schemaVersion = 2;
    artifacts.launch.namedActions.logicalId = "actions";
    artifacts.launch.behaviors.logicalId = "behaviors";
    artifacts.launch.capabilities.logicalId = "capabilities";
    envelope.artifacts["actions"] = files.Write("actions.json", "{}");
    envelope.artifacts["capabilities"] = files.Write("capabilities.json", "{}");
    envelope.artifacts["behaviors"] = files.Write("behaviors.json", behaviors);
}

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

TEST(RuntimeScriptSessionTests, OwnsRuntimeEntityLookupAndTransforms)
{
    Play::RuntimeSceneArtifact scene;
    scene.entities.push_back({.entityId = "door", .name = "Door"});
    RuntimeWorld world(scene);
    const auto door = world.Handle("door");
    ASSERT_TRUE(door.IsValid());
    EXPECT_TRUE(world.Script().SetPosition(door, {1.0F, 2.0F, 3.0F}).Succeeded());
    const auto position = world.Script().GetPosition(door);
    ASSERT_TRUE(position.Succeeded());
    EXPECT_FLOAT_EQ(position.position.x, 1.0F);
    EXPECT_FLOAT_EQ(position.position.y, 2.0F);
    EXPECT_FLOAT_EQ(position.position.z, 3.0F);
}

TEST(RuntimeScriptSessionTests, LiveSceneStateLivesInTheWorldState)
{
    namespace ECS = SagaEngine::ECS;
    Play::RuntimeSceneArtifact scene;
    Play::RuntimeSceneEntity lamp;
    lamp.entityId = "lamp";
    lamp.name = "Lamp";
    lamp.transform.position = {1.0, 2.0, 3.0};
    lamp.transform.scale = {2.0, 2.0, 2.0};
    lamp.visible = false;
    lamp.tint = {0.5, 0.25, 1.0, 1.0};
    lamp.localLight.emplace().spot = true;
    lamp.localLight->range = 4.0;
    scene.entities.push_back(lamp);
    Play::RuntimeSceneEntity sun;
    sun.entityId = "sun";
    sun.active = false;
    sun.directionalLight = true;
    sun.lightIntensity = 3.0;
    sun.castsShadows = true;
    scene.entities.push_back(sun);
    RuntimeWorld world(scene);

    // The scene artifact is only the starting point: live values come from
    // components of the WorldState.
    EXPECT_EQ(world.State().EntityCount(), 2U);
    const auto lampHandle = world.Handle("lamp");
    const auto* transform = world.Script().Get<ECS::TransformComponent>(lampHandle);
    ASSERT_NE(transform, nullptr);
    EXPECT_FLOAT_EQ(transform->transform.position.y, 2.0F);
    EXPECT_FLOAT_EQ(transform->transform.scale.x, 2.0F);
    EXPECT_TRUE(world.IsActive(0));
    EXPECT_FALSE(world.IsVisible(0));
    EXPECT_FLOAT_EQ(world.Tint(0)[1], 0.25F);
    ASSERT_NE(world.LocalLight(0), nullptr);
    EXPECT_TRUE(world.LocalLight(0)->spot);
    EXPECT_EQ(world.DirectionalLight(0), nullptr);
    EXPECT_FALSE(world.IsActive(1));
    ASSERT_NE(world.DirectionalLight(1), nullptr);
    EXPECT_TRUE(world.DirectionalLight(1)->castsShadows);

    auto& script = world.Script();
    ASSERT_TRUE(script.SetVisible(lampHandle, true).Succeeded());
    ASSERT_TRUE(script.SetColor(lampHandle, {1.0F, 0.0F, 0.0F, 0.5F}).Succeeded());
    SagaEngine::Scripting::ScriptLight light;
    light.color = {0.0F, 1.0F, 0.0F, 1.0F};
    light.intensity = 2.0F;
    light.range = 6.0F;
    light.innerConeDegrees = 10.0F;
    light.outerConeDegrees = 40.0F;
    ASSERT_TRUE(script.SetLight(lampHandle, light).Succeeded());
    EXPECT_TRUE(world.IsVisible(0));
    EXPECT_FLOAT_EQ(world.Tint(0)[3], 0.5F);
    EXPECT_FLOAT_EQ(world.LocalLight(0)->range, 6.0F);
    EXPECT_FLOAT_EQ(world.LocalLight(0)->outerConeDegrees, 40.0F);
    const auto* stored = world.State().GetComponent<ECS::LocalLightComponent>(
        script.EcsEntity(lampHandle)->id);
    ASSERT_NE(stored, nullptr);
    EXPECT_FLOAT_EQ(stored->intensity, 2.0F);

    // A spot light refuses an invalid cone; a directional light keeps its range-less values.
    light.outerConeDegrees = 5.0F;
    EXPECT_FALSE(script.SetLight(lampHandle, light).Succeeded());
    light.range = 0.0F;
    ASSERT_TRUE(script.SetLight(world.Handle("sun"), light).Succeeded());
    EXPECT_FLOAT_EQ(world.DirectionalLight(1)->intensity, 2.0F);
}

TEST(RuntimeScriptSessionTests, CreatedAndDestroyedEntitiesKeepTheirIndex)
{
    Play::RuntimeSceneArtifact scene;
    scene.entities.push_back({.entityId = "door", .name = "Door"});
    RuntimeWorld world(scene);
    auto& script = world.Script();

    const auto created = script.CreateEntity("Spark");
    ASSERT_TRUE(created.Succeeded());
    EXPECT_EQ(created.entity.value, 2U);
    ASSERT_EQ(world.EntityCount(), 2U);
    EXPECT_EQ(world.Definitions()[1].entityId, "runtime-entity-2");
    EXPECT_EQ(world.Definitions()[1].name, "Spark");
    EXPECT_EQ(world.Handle("runtime-entity-2").value, created.entity.value);
    EXPECT_TRUE(world.IsActive(1));
    EXPECT_TRUE(world.IsVisible(1));
    EXPECT_EQ(world.State().EntityCount(), 2U);

    const auto door = world.Handle("door");
    ASSERT_TRUE(script.DestroyEntity(door).Succeeded());
    EXPECT_TRUE(world.IsDestroyed(0));
    EXPECT_FALSE(script.Exists(door));
    EXPECT_FALSE(world.IsActive(0));
    EXPECT_FALSE(world.IsVisible(0));
    EXPECT_EQ(world.LocalTransform(0), nullptr);
    EXPECT_EQ(world.State().EntityCount(), 1U);
    EXPECT_FALSE(script.SetPosition(door, {1.0F, 0.0F, 0.0F}).Succeeded());
    EXPECT_FALSE(script.DestroyEntity(door).Succeeded());
    // A destroyed entity is no longer found by its id.
    EXPECT_FALSE(world.Handle("door").IsValid());
    EXPECT_FALSE(script.FindEntity("door").Succeeded());
    EXPECT_EQ(world.EntityCount(), 2U);
}

TEST(RuntimeScriptSessionTests, LargeSceneTransformsFollowScriptSlotsAcrossDestroyAndSpawn)
{
    Play::RuntimeSceneArtifact scene;
    scene.entities.resize(SagaEngine::ECS::WorldState::kParallelTransformThreshold);
    for (std::size_t i = 0; i < scene.entities.size(); ++i)
        scene.entities[i].entityId = "part-" + std::to_string(i);
    scene.entities.front().parentEntityId = scene.entities.back().entityId;
    scene.entities.front().transform.position[0] = 2;
    scene.entities.back().transform.position[0] = 10;
    RuntimeWorld world(scene);
    const auto initial = world.WorldTransforms();
    ASSERT_EQ(initial.size(), scene.entities.size());
    EXPECT_FLOAT_EQ(initial.front().position.x, 12);
    auto& script = world.Script();
    ASSERT_TRUE(script.DestroyEntity(world.Handle("part-0")).Succeeded());
    const auto created = script.CreateEntity("new part");
    ASSERT_TRUE(created.Succeeded());
    ASSERT_TRUE(script.SetPosition(created.entity, {7, 0, 0}).Succeeded());
    const auto current = world.WorldTransforms();
    ASSERT_EQ(current.size(), initial.size() + 1);
    EXPECT_EQ(current.front(), SagaEngine::Math::AffineTransform{});
    EXPECT_FLOAT_EQ(current.back().position.x, 7);
}

TEST(RuntimeScriptSessionTests, ParentFlagsFollowLiveSlotsAcrossCloneAndReparent)
{
    Play::RuntimeSceneArtifact scene;
    scene.entities.push_back({.entityId = "door", .name = "Door", .parentEntityId = "room"});
    scene.entities.push_back({.entityId = "room", .name = "Room"});
    scene.entities.back().active = false;
    RuntimeWorld world(scene);
    auto& script = world.Script();
    const auto door = world.Handle("door");
    const auto room = world.Handle("room");
    ASSERT_FALSE(world.IsActive(0));
    EXPECT_FALSE(world.WorldStates().at(0).visible);
    const auto copy = script.CloneEntity(door);
    ASSERT_TRUE(copy.Succeeded());
    EXPECT_FALSE(world.WorldStates().at(2).active);
    ASSERT_TRUE(script.SetVisible(room, false).Succeeded());
    ASSERT_TRUE(script.SetActive(room, true).Succeeded());
    EXPECT_TRUE(world.IsActive(0));
    EXPECT_FALSE(world.IsVisible(0));
    ASSERT_TRUE(script.ClearParent(copy.entity));
    EXPECT_TRUE(world.WorldStates().at(2).visible);
    ASSERT_TRUE(script.DestroyEntity(room).Succeeded());
    ASSERT_TRUE(script.CreateEntity("New").Succeeded());
    const auto states = world.WorldStates();
    ASSERT_EQ(states.size(), 4u);
    EXPECT_FALSE(states[0].active);
    EXPECT_FALSE(states[1].visible);
    EXPECT_TRUE(states[2].active);
    EXPECT_TRUE(states[3].visible);
}

TEST(RuntimeScriptSessionTests, DestroyingAParentDestroysItsChildren)
{
    Play::RuntimeSceneArtifact scene;
    // The child comes before its parent in the scene.
    scene.entities.push_back({.entityId = "handle", .name = "Handle", .parentEntityId = "door"});
    scene.entities.push_back({.entityId = "door", .name = "Door", .parentEntityId = "house"});
    scene.entities.push_back({.entityId = "house", .name = "House"});
    scene.entities.push_back({.entityId = "tree", .name = "Tree"});
    RuntimeWorld world(scene);
    ASSERT_EQ(world.State().EntityCount(), 4U);
    EXPECT_EQ(world.Script().Parent(world.Handle("handle")).value, world.Handle("door").value);

    ASSERT_TRUE(world.Script().DestroyEntity(world.Handle("house")).Succeeded());
    EXPECT_TRUE(world.IsDestroyed(0));
    EXPECT_TRUE(world.IsDestroyed(1));
    EXPECT_TRUE(world.IsDestroyed(2));
    EXPECT_FALSE(world.IsDestroyed(3));
    EXPECT_EQ(world.State().EntityCount(), 1U);
    EXPECT_TRUE(world.Handle("tree").IsValid());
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

TEST(RuntimeScriptSessionTests, MissingOperationCatalogReturnsStructuredFailure)
{
    using namespace SagaRuntimeApp;
    Play::ResolvedLocalLaunchEnvelope envelope;
    RuntimePlayArtifacts artifacts;
    artifacts.launch.schemaVersion = 3;
    artifacts.launch.runtimeBridge.logicalReferenceId = "bridge";
    envelope.artifacts.emplace("bridge", "unused.dll");
    RuntimeScriptContracts contracts;
    RuntimeWorld world({});
    RuntimeStateStore state;
    RuntimeScriptInputPort input(RuntimeScriptInputPort::Policy{});
    RuntimeControlPort exitPort;
    RuntimeScriptSession scripts(envelope, artifacts, world, state, input, exitPort);
    const auto error = scripts.Start(envelope, artifacts, world, contracts);
    ASSERT_TRUE(error);
    EXPECT_EQ(error->code, "Runtime.Script.OperationCatalogMissing");
    EXPECT_EQ(error->classification, "ScriptLoadFailure");
    EXPECT_EQ(scripts.InstanceCount(), 0U);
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

TEST(RuntimeScriptSessionTests, NativeGenerationReachesManifestVerificationWithoutManagedFiles)
{
    using namespace SagaRuntimeApp;
    Play::ResolvedLocalLaunchEnvelope envelope;
    RuntimePlayArtifacts artifacts;
    artifacts.nativeScriptLibrary = "unused-native-library";
    auto& launch = artifacts.launch;
    launch.schemaVersion = 4;
    launch.scriptAssembly = {"assembly", "recorded-hash"};
    launch.scriptRuntimeConfig = {"config", "recorded-hash"};
    launch.apiOperations.logicalId = "operations";
    launch.scriptAssemblyManifest.logicalId = "assembly-manifest";
    launch.behaviors.logicalId = "behaviors";
    launch.namedActions.logicalId = "actions";
    launch.capabilities.logicalId = "capabilities";
    // No assembly or runtime config paths. The required manifests must still fail verification.
    for (const auto* id : {"operations", "assembly-manifest", "behaviors", "actions", "capabilities"})
        envelope.artifacts.emplace(id, "unverified.json");
    RuntimeScriptContracts contracts;
    RuntimeWorld world({});
    RuntimeStateStore state;
    RuntimeScriptInputPort input(RuntimeScriptInputPort::Policy{});
    RuntimeControlPort exitPort;
    RuntimeScriptSession scripts(envelope, artifacts, world, state, input, exitPort);
    const auto error = scripts.Start(envelope, artifacts, world, contracts);
    ASSERT_TRUE(error);
    EXPECT_EQ(error->code, "Runtime.Script.PackageLoadFailed");
    EXPECT_EQ(error->classification, "ScriptLoadFailure");
    EXPECT_EQ(scripts.InstanceCount(), 0U);
}

TEST(RuntimeScriptSessionTests, AnActionTheControlsLackReadsAsNothingAndTheGameStarts)
{
    using namespace SagaRuntimeApp;
    ScopedFiles files;
    Play::ResolvedLocalLaunchEnvelope envelope;
    RuntimePlayArtifacts artifacts;
    WriteScriptInputLaunch(files, envelope, artifacts,
        R"({"schemaVersion":3,"behaviors":[{"behaviorId":"game","declaringType":"MyGame.PlayerControls",)"
        R"("stateAccesses":[],"inputAccesses":[{"key":"Missing","operation":"Pressed","valueType":"Bool"},)"
        R"({"key":"Move","operation":"GetVector","valueType":"Vector2"}]}]})");
    RuntimeScriptContracts contracts;
    ASSERT_FALSE(contracts.Read(envelope, artifacts)) << "a project without those controls still plays";
    ASSERT_EQ(contracts.warnings.size(), 2U);
    EXPECT_NE(contracts.warnings.front().find("PlayerControls reads the input action \"Missing\""),
        std::string::npos) << contracts.warnings.front();
    RuntimeScriptInputPort port(std::move(contracts.inputReads));
    ASSERT_TRUE(port.Configure(artifacts.input));
    SagaEngine::Scripting::ScriptStateContext caller{};
    caller.behaviorId = "game";
    EXPECT_FALSE(port.Query(caller, "Missing", SagaEngine::Scripting::ScriptLogicalInputState::Pressed).value);
    EXPECT_FALSE(port.GetVector(caller, "Move").succeeded) << "nothing was granted, so it reads as zero";
}

TEST(RuntimeScriptSessionTests, AMalformedInputPolicyStillStopsTheGame)
{
    using namespace SagaRuntimeApp;
    ScopedFiles files;
    Play::ResolvedLocalLaunchEnvelope envelope;
    RuntimePlayArtifacts artifacts;
    WriteScriptInputLaunch(files, envelope, artifacts,
        R"({"schemaVersion":3,"behaviors":[{"behaviorId":"game","stateAccesses":[],)"
        R"("inputAccesses":[{"key":"Jump","operation":"Teleport","valueType":"Bool"}]}]})");
    RuntimeScriptContracts contracts;
    const auto error = contracts.Read(envelope, artifacts);
    ASSERT_TRUE(error);
    EXPECT_EQ(error->code, "Runtime.Script.InputContractInvalid");
    EXPECT_EQ(error->classification, "ScriptLoadFailure");
}

TEST(RuntimeScriptSessionTests, InteractionsUseVerifiedButtonAccessAndSurviveFrameAccumulation)
{
    using namespace SagaRuntimeApp;
    using namespace SagaEngine::Input;
    ScopedFiles files;
    Play::ResolvedLocalLaunchEnvelope envelope;
    RuntimePlayArtifacts artifacts;
    WriteScriptInputLaunch(files, envelope, artifacts,
        R"({"schemaVersion":4,"behaviors":[{"behaviorId":"game","stateAccesses":[],)"
        R"("inputAccesses":[{"key":"Dash","operation":"Pressed","valueType":"Bool"},)"
        R"({"key":"Sprint","operation":"Held","valueType":"Bool"}]}]})");
    artifacts.input.actions.push_back({"MoveButton", "Move", "Gameplay",
        {{"Keyboard", "E", "E", "Keyboard E"}}});
    artifacts.input.interactions = {{"Dash", "Tap", {"MoveButton"}, 220},
                                    {"Sprint", "Hold", {"MoveButton"}, 220}};
    RuntimeScriptContracts contracts;
    ASSERT_FALSE(contracts.Read(envelope, artifacts));
    RuntimeScriptInputPort port(std::move(contracts.inputReads));
    ASSERT_TRUE(port.Configure(artifacts.input));
    SagaEngine::Scripting::ScriptStateContext caller{};
    caller.behaviorId = "game";
    using State = SagaEngine::Scripting::ScriptLogicalInputState;
    auto poll = [&](const RawInputFrame& raw) {
        const auto& input = port.Poll(raw, false, "");
        port.Accumulate({input.Presses().begin(), input.Presses().end()}, input.Held(), input.Released());
    };
    RawInputFrame raw;
    raw.keys = {{KeyCode::E, true, false, {}, 1000}, {KeyCode::E, false, false, {}, 2000}};
    poll(raw);
    raw.keys = {{KeyCode::E, true, false, {}, 3000}};
    poll(raw);
    EXPECT_TRUE(port.Query(caller, "Dash", State::Pressed).value);
    EXPECT_FALSE(port.Query(caller, "MoveButton", State::Pressed).succeeded);
    EXPECT_FALSE(port.Query(caller, "Sprint", State::Held).value);
    port.ClearEdges();
    raw.Clear();
    raw.frameTimestampUs = 223000;
    poll(raw);
    EXPECT_FALSE(port.Query(caller, "Dash", State::Pressed).value);
    EXPECT_TRUE(port.Query(caller, "Sprint", State::Held).value);
    const auto& cancelled = port.Poll({}, true, "MoveButton");
    EXPECT_TRUE(cancelled.Presses().empty());
    EXPECT_TRUE(cancelled.Released().contains("Sprint"));

    artifacts.input.interactions.back().inputs = {"Dash"};
    EXPECT_FALSE(port.Configure(artifacts.input));
    EXPECT_TRUE(port.Poll({}, false, "MoveButton").Released().contains("Dash"));
}

TEST(RuntimeScriptSessionTests, TypedSamplesSurviveTicksWithoutBecomingButtonPresses)
{
    using namespace SagaRuntimeApp;
    using SagaEngine::Input::GamepadAxis;
    ScopedFiles files;
    Play::ResolvedLocalLaunchEnvelope envelope;
    RuntimePlayArtifacts artifacts;
    WriteScriptInputLaunch(files, envelope, artifacts,
        R"({"schemaVersion":4,"behaviors":[{"behaviorId":"game","stateAccesses":[],)"
        R"("inputAccesses":[{"key":"Move","operation":"GetVector","valueType":"Vector2"},)"
        R"({"key":"Throttle","operation":"GetValue","valueType":"Double"}]}]})");
    artifacts.input.actions.push_back({"Move", "Move", "Gameplay",
        {{"Gamepad", "LeftStick", "LeftStick", "Gamepad LeftStick", "", 0.f}}, "", true, "Axis1D"});
    artifacts.input.actions.push_back({"Throttle", "Throttle", "Gameplay",
        {{"Gamepad", "RightTrigger", "RightTrigger", "Gamepad RightTrigger", "", 0.f}}, "", true, "Axis1D"});
    RuntimeScriptContracts mismatch;
    ASSERT_FALSE(mismatch.Read(envelope, artifacts));
    ASSERT_EQ(mismatch.warnings.size(), 1U);
    EXPECT_NE(mismatch.warnings.front().find("as Axis2D, but the controls file makes it Axis1D"),
        std::string::npos) << mismatch.warnings.front();
    EXPECT_FALSE(mismatch.inputReads["game"].contains("Move"));
    EXPECT_TRUE(mismatch.inputReads["game"].contains("Throttle"));
    artifacts.input.actions.front().valueType = "Axis2D";
    RuntimeScriptContracts contracts;
    ASSERT_FALSE(contracts.Read(envelope, artifacts));
    RuntimeScriptInputPort port(std::move(contracts.inputReads));
    ASSERT_TRUE(port.Configure(artifacts.input));
    SagaEngine::Input::RawInputFrame raw;
    raw.gamepadAxes = {{5, GamepadAxis::LeftX, 0.25f, 1}, {5, GamepadAxis::LeftY, -0.5f, 2},
                       {5, GamepadAxis::RightTrigger, 0.375f, 3}};
    EXPECT_TRUE(port.Poll(raw, false, "").Presses().empty());
    SagaEngine::Scripting::ScriptStateContext caller{};
    caller.behaviorId = "unrelated";
    EXPECT_FALSE(port.GetVector(caller, "Move").succeeded);
    caller.behaviorId = "game";
    EXPECT_FALSE(port.GetVector(caller, "Throttle").succeeded);
    EXPECT_FALSE(port.GetValue(caller, "Move").succeeded);
    EXPECT_FALSE(port.Query(caller, "Throttle", SagaEngine::Scripting::ScriptLogicalInputState::Held).succeeded);
    port.ClearEdges();
    const auto move = port.GetVector(caller, "Move");
    ASSERT_TRUE(move.succeeded);
    EXPECT_FLOAT_EQ(move.x, 0.25f);
    EXPECT_FLOAT_EQ(move.y, -0.5f);
    EXPECT_DOUBLE_EQ(port.GetValue(caller, "Throttle").value, 0.375);
    port.Poll({}, true, "");
    EXPECT_FLOAT_EQ(port.GetVector(caller, "Move").y, 0.f);
    EXPECT_DOUBLE_EQ(port.GetValue(caller, "Throttle").value, 0.0);
}

TEST(RuntimeScriptSessionTests, ContextPolicyIsScopedToBehaviorNameAndOperation)
{
    using namespace SagaRuntimeApp;
    ScopedFiles files;
    Play::ResolvedLocalLaunchEnvelope envelope;
    RuntimePlayArtifacts artifacts;
    WriteScriptInputLaunch(files, envelope, artifacts,
        R"({"schemaVersion":4,"behaviors":[{"behaviorId":"game","stateAccesses":[],)"
        R"("inputAccesses":[{"key":"Menu","operation":"PushContext","valueType":"Bool"},)"
        R"({"key":"Menu","operation":"IsContextActive","valueType":"Bool"}]}]})");
    RuntimeScriptContracts missing;
    ASSERT_FALSE(missing.Read(envelope, artifacts));
    EXPECT_EQ(missing.warnings.size(), 1U) << "the missing context is named once";
    EXPECT_TRUE(missing.inputContexts["game"].empty());

    artifacts.input.contexts.push_back({"Menu", 100, false, true});
    artifacts.input.contexts.push_back({"Other", 90, false, false});
    artifacts.input.actions.push_back({"Use", "Use", "Gameplay", {{"Keyboard", "E", "E", "Keyboard E"}}});
    artifacts.input.actions.push_back({"Confirm", "Confirm", "Gameplay",
        {{"Keyboard", "E", "E", "Keyboard E"}}, "Menu", true});
    RuntimeScriptContracts contracts;
    ASSERT_FALSE(contracts.Read(envelope, artifacts));
    RuntimeScriptInputPort port(std::move(contracts.inputReads), std::move(contracts.inputContexts));
    ASSERT_TRUE(port.Configure(artifacts.input));
    using Operation = RuntimeScriptInputPort::Operation;
    SagaEngine::Scripting::ScriptStateContext caller{};
    caller.behaviorId = "other";
    EXPECT_FALSE(port.Context(caller, "Menu", Operation::Push).succeeded);
    caller.behaviorId = "game";
    EXPECT_FALSE(port.Context(caller, "Other", Operation::Push).succeeded);
    EXPECT_FALSE(port.Context(caller, "Menu", Operation::IsActive).value);
    EXPECT_EQ(port.Poll({}, false, "Use").Presses(), std::vector<std::string>{"Use"});
    ASSERT_TRUE(port.Context(caller, "Menu", Operation::Push).value);
    EXPECT_FALSE(port.Context(caller, "Menu", Operation::Pop).succeeded);
    EXPECT_TRUE(port.Context(caller, "Menu", Operation::IsActive).value);
    EXPECT_EQ(port.Poll({}, false, "Confirm").Presses(), std::vector<std::string>{"Confirm"});
}

namespace
{
using ProfileOperation = RuntimeScriptInputPort::ProfileOp;
using ProfileStatus = RuntimeScriptInputPort::ProfileStatus;

Play::RuntimeInputMapArtifact ProfileMap()
{
    Play::RuntimeInputMapArtifact map;
    map.contexts = {{"Menu", 50, false, true}};
    map.actions = {
        {"Use", "Use", "Gameplay", {{"Keyboard", "E", "Use E", "Keyboard E"},
            {"Gamepad", "South", "A", "Gamepad South"}, {"Mouse", "Left", "LMB", "Mouse Left"}}},
        {"Jump", "Jump", "Gameplay", {{"Keyboard", "Space", "Space", "Keyboard Space"}}},
        {"Move", "Move", "Gameplay", {{"Keyboard", "W", "W", "Keyboard W", "PositiveY"},
            {"Keyboard", "S", "S", "Keyboard S", "NegativeY"},
            {"Gamepad", "LeftStick", "LS", "Gamepad LeftStick", "", 0.25f}}, "", true, "Axis2D"},
        {"Throttle", "Throttle", "Gameplay", {{"Gamepad", "RightTrigger", "RT", "Gamepad RT"}}, "", true, "Axis1D"},
        {"Confirm", "Confirm", "Gameplay", {{"Keyboard", "Q", "Q", "Keyboard Q"}}, "Menu"}};
    map.interactions = {{"QuickUse", "Tap", {"Use"}, 200}, {"LongUse", "Hold", {"Use"}, 200}};
    return map;
}
}

TEST(RuntimeScriptSessionTests, VerifiedKeyboardReadsShareMoveWithoutDispatchingExtraActions)
{
    using namespace SagaRuntimeApp;
    using namespace SagaEngine::Input;
    using State = SagaEngine::Scripting::ScriptLogicalInputState;
    ScopedFiles files;
    Play::ResolvedLocalLaunchEnvelope envelope;
    RuntimePlayArtifacts artifacts;
    WriteScriptInputLaunch(files, envelope, artifacts,
        R"({"schemaVersion":4,"behaviors":[{"behaviorId":"game","stateAccesses":[],)"
        R"("inputAccesses":[{"key":"W","operation":"Pressed","valueType":"Bool"},)"
        R"({"key":"W","operation":"Held","valueType":"Bool"},)"
        R"({"key":"W","operation":"Released","valueType":"Bool"},)"
        R"({"key":"w","operation":"Held","valueType":"Bool"},)"
        R"({"key":"Move","operation":"GetVector","valueType":"Vector2"},)"
        R"({"key":"Jump","operation":"Pressed","valueType":"Bool"},)"
        R"({"key":"Space","operation":"Pressed","valueType":"Bool"}]}]})");
    artifacts.input.contexts = {{"Global", 200, true, false}};
    artifacts.input.actions = {
        {"Move", "Move", "Gameplay", {{"Keyboard", "W", "W", "Keyboard W", "PositiveY"},
            {"Keyboard", "S", "S", "Keyboard S", "NegativeY"}}, "Global", true, "Axis2D"},
        {"Jump", "Jump", "Gameplay", {{"Keyboard", "Space", "Space", "Keyboard Space"}}, "Global"}};
    RuntimeScriptContracts contracts;
    ASSERT_FALSE(contracts.Read(envelope, artifacts));
    EXPECT_TRUE(contracts.warnings.empty());
    RuntimeScriptInputPort port(std::move(contracts.inputReads));
    ASSERT_TRUE(port.Configure(artifacts.input));
    EXPECT_EQ(port.EffectiveMap().actions.size(), 2U);
    SagaEngine::Scripting::ScriptStateContext caller{};
    caller.behaviorId = "game";
    RawInputFrame raw;
    const auto poll = [&]
    {
        const auto& input = port.Poll(raw, false, "");
        EXPECT_FALSE(input.ValueType("W"));
        EXPECT_FALSE(input.Held().contains("W"));
        port.Advance({input.Presses().begin(), input.Presses().end()}, input.Held(), input.Released());
        raw.Clear();
    };
    raw.keys = {{KeyCode::W, true}};
    poll();
    EXPECT_TRUE(port.Query(caller, "W", State::Pressed).value);
    EXPECT_TRUE(port.Query(caller, "w", State::Held).value);
    EXPECT_EQ(port.GetVector(caller, "Move").y, 1);
    EXPECT_FALSE(port.GetValue(caller, "W").succeeded);
    caller.behaviorId = "unrelated";
    EXPECT_FALSE(port.Query(caller, "W", State::Held).succeeded);
    caller.behaviorId = "game";
    port.ClearEdges();
    EXPECT_FALSE(port.Query(caller, "W", State::Pressed).value);
    EXPECT_TRUE(port.Query(caller, "W", State::Held).value);
    raw.keys = {{KeyCode::W, true, true}, {KeyCode::S, true}, {KeyCode::Space, true}};
    poll();
    EXPECT_FALSE(port.Query(caller, "W", State::Pressed).value);
    EXPECT_TRUE(port.Query(caller, "W", State::Held).value);
    EXPECT_EQ(port.GetVector(caller, "Move").y, 0);
    EXPECT_TRUE(port.Query(caller, "Space", State::Pressed).value);
    EXPECT_TRUE(port.Query(caller, "Jump", State::Pressed).value);
    raw.keys = {{KeyCode::W, false}};
    poll();
    EXPECT_TRUE(port.Query(caller, "W", State::Released).value);
    EXPECT_FALSE(port.Query(caller, "W", State::Held).value);
    EXPECT_EQ(port.GetVector(caller, "Move").y, -1);
    poll();
    EXPECT_FALSE(port.Query(caller, "W", State::Released).value);
}

TEST(RuntimeScriptSessionTests, UnboundKeysWorkWithoutAMapAndOnlyForButtonReads)
{
    using namespace SagaRuntimeApp;
    using namespace SagaEngine::Input;
    using State = SagaEngine::Scripting::ScriptLogicalInputState;
    ScopedFiles files;
    Play::ResolvedLocalLaunchEnvelope envelope;
    RuntimePlayArtifacts artifacts;
    WriteScriptInputLaunch(files, envelope, artifacts,
        R"({"schemaVersion":3,"behaviors":[{"behaviorId":"game","stateAccesses":[],)"
        R"("inputAccesses":[{"key":" E ","operation":"Pressed","valueType":"Bool"},)"
        R"({"key":" E ","operation":"Released","valueType":"Bool"},)"
        R"({"key":"Shift","operation":"Held","valueType":"Bool"},)"
        R"({"key":"F12","operation":"Pressed","valueType":"Bool"},)"
        R"({"key":"A","operation":"GetValue","valueType":"Double"},)"
        R"({"key":"D","operation":"GetVector","valueType":"Vector2"},)"
        R"({"key":"F13","operation":"Held","valueType":"Bool"}]}]})");
    RuntimeScriptContracts contracts;
    ASSERT_FALSE(contracts.Read(envelope, artifacts));
    EXPECT_EQ(contracts.warnings.size(), 3U);
    const auto& reads = contracts.inputReads.at("game");
    EXPECT_FALSE(reads.contains("A"));
    EXPECT_FALSE(reads.contains("D"));
    EXPECT_FALSE(reads.contains("F13"));
    RuntimeScriptInputPort port(std::move(contracts.inputReads));
    ASSERT_TRUE(port.Configure(artifacts.input));
    SagaEngine::Scripting::ScriptStateContext caller{};
    caller.behaviorId = "game";
    RawInputFrame raw;
    const auto poll = [&]
    {
        const auto& input = port.Poll(raw, false, "");
        EXPECT_TRUE(input.Presses().empty());
        port.Accumulate({}, {}, {});
        raw.Clear();
    };
    raw.keys = {{KeyCode::E, true}, {KeyCode::E, false}, {KeyCode::LShift, true}, {KeyCode::F12, true}};
    poll();
    raw.keys = {{KeyCode::RShift, true}, {KeyCode::LShift, false}};
    poll();
    EXPECT_TRUE(port.Query(caller, " E ", State::Pressed).value);
    EXPECT_TRUE(port.Query(caller, " E ", State::Released).value);
    EXPECT_FALSE(port.Query(caller, "E", State::Pressed).succeeded);
    EXPECT_TRUE(port.Query(caller, "F12", State::Pressed).value);
    EXPECT_TRUE(port.Query(caller, "Shift", State::Held).value);
    port.ClearEdges();
    raw.keys = {{KeyCode::RShift, false}};
    poll();
    EXPECT_FALSE(port.Query(caller, " E ", State::Pressed).value);
    EXPECT_FALSE(port.Query(caller, "Shift", State::Held).value);
}

TEST(RuntimeScriptSessionTests, AuthoredActionsAndInteractionsWinOverKeyNames)
{
    using namespace SagaRuntimeApp;
    using namespace SagaEngine::Input;
    using State = SagaEngine::Scripting::ScriptLogicalInputState;
    ScopedFiles files;
    Play::ResolvedLocalLaunchEnvelope envelope;
    RuntimePlayArtifacts artifacts;
    WriteScriptInputLaunch(files, envelope, artifacts,
        R"({"schemaVersion":4,"behaviors":[{"behaviorId":"game","stateAccesses":[],)"
        R"("inputAccesses":[{"key":"W","operation":"Pressed","valueType":"Bool"},)"
        R"({"key":"Space","operation":"Pressed","valueType":"Bool"},)"
        R"({"key":"Left","operation":"Held","valueType":"Bool"},)"
        R"({"key":"Q","operation":"Pressed","valueType":"Bool"}]}]})");
    artifacts.input.actions = {
        {"W", "Custom", "Gameplay", {{"Keyboard", "E", "E", "Keyboard E"}}},
        {"Left", "Axis", "Gameplay", {{"Keyboard", "A", "A", "Keyboard A", "NegativeX"}}, "", true, "Axis1D"},
        {"Q", "Empty", "Gameplay", {}}};
    artifacts.input.interactions = {{"Space", "Tap", {"W"}, 200}};
    RuntimeScriptContracts contracts;
    ASSERT_FALSE(contracts.Read(envelope, artifacts));
    EXPECT_EQ(contracts.warnings.size(), 1U);
    EXPECT_FALSE(contracts.inputReads.at("game").contains("Left"));
    RuntimeScriptInputPort port(std::move(contracts.inputReads));
    ASSERT_TRUE(port.Configure(artifacts.input));
    SagaEngine::Scripting::ScriptStateContext caller{};
    caller.behaviorId = "game";
    RawInputFrame raw;
    const auto poll = [&]
    {
        const auto& input = port.Poll(raw, false, "");
        port.Advance({input.Presses().begin(), input.Presses().end()}, input.Held(), input.Released());
    };
    raw.keys = {{KeyCode::W, true}, {KeyCode::Space, true}, {KeyCode::Q, true}, {KeyCode::Left, true}};
    poll();
    EXPECT_FALSE(port.Query(caller, "W", State::Pressed).value);
    EXPECT_FALSE(port.Query(caller, "Space", State::Pressed).value);
    EXPECT_FALSE(port.Query(caller, "Q", State::Pressed).value);
    raw.keys = {{KeyCode::E, true, false, {}, 1000}, {KeyCode::E, false, false, {}, 2000}};
    poll();
    EXPECT_TRUE(port.Query(caller, "W", State::Pressed).value);
    EXPECT_TRUE(port.Query(caller, "Space", State::Pressed).value);
}

TEST(RuntimeScriptSessionTests, RebindingMovesTheActionButNotTheKeyAndCaptureStaysPrivate)
{
    using namespace SagaEngine::Input;
    using State = SagaEngine::Scripting::ScriptLogicalInputState;
    using Op = RuntimeScriptInputPort::Operation;
    RuntimeScriptInputPort port({{"game", {"W", "Z", "T", "Move", "Use"}}},
                                {{"game", {{"Menu", {Op::Push, Op::Pop}}}}});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    SagaEngine::Scripting::ScriptStateContext caller{};
    caller.behaviorId = "game";
    RawInputFrame raw;
    const auto poll = [&]
    {
        const auto& input = port.Poll(raw, false, "");
        port.Advance({input.Presses().begin(), input.Presses().end()}, input.Held(), input.Released());
        raw.Clear();
    };
    ASSERT_EQ(port.Profile(ProfileOperation::Rebind, "Move", "Keyboard", "W", "Z").status, ProfileStatus::Ok);
    raw.keys = {{KeyCode::W, true}};
    poll();
    EXPECT_TRUE(port.Query(caller, "W", State::Pressed).value);
    EXPECT_EQ(port.GetVector(caller, "Move").y, 0);
    raw.keys = {{KeyCode::W, false}, {KeyCode::Z, true}};
    poll();
    EXPECT_TRUE(port.Query(caller, "Z", State::Pressed).value);
    EXPECT_EQ(port.GetVector(caller, "Move").y, 1);

    ASSERT_TRUE(port.Context(caller, "Menu", Op::Push).value);
    raw.keys = {{KeyCode::Z, false}, {KeyCode::W, true}};
    poll();
    EXPECT_FALSE(port.Query(caller, "W", State::Pressed).value);
    ASSERT_TRUE(port.Context(caller, "Menu", Op::Pop).value);
    poll();
    EXPECT_FALSE(port.Query(caller, "W", State::Held).value);
    raw.keys = {{KeyCode::W, false}};
    poll();

    ASSERT_EQ(port.Profile(ProfileOperation::BeginCapture, "Use", "Keyboard", "E").status, ProfileStatus::Waiting);
    raw.keys = {{KeyCode::T, true}};
    poll();
    EXPECT_EQ(port.Profile(ProfileOperation::Status).status, ProfileStatus::Ok);
    EXPECT_FALSE(port.Query(caller, "T", State::Pressed).value);
    poll();
    EXPECT_FALSE(port.Query(caller, "T", State::Held).value);
    raw.keys = {{KeyCode::T, false}, {KeyCode::T, true}};
    poll();
    EXPECT_TRUE(port.Query(caller, "Use", State::Pressed).value);
    EXPECT_TRUE(port.Query(caller, "T", State::Pressed).value);
    port.Poll({}, true, "");
    port.Clear();
    poll();
    EXPECT_FALSE(port.Query(caller, "T", State::Held).value);
}

TEST(RuntimeInputProfileTests, LocalZoneAcknowledgesRealFramesAndSavesAnEquivalentReplay)
{
    using namespace SagaEngine::Input;
    ScopedFiles files;
    const auto path = files.Root() / "session.sagainput";
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    SagaRuntimeApp::RuntimeZoneInput zone(port);
    ASSERT_TRUE(zone.Start(path)) << zone.Error();
    RawInputFrame raw;
    raw.keys = {{KeyCode::Space, true}, {KeyCode::Space, false}, {KeyCode::W, true}};
    raw.frameTimestampUs = 1000;
    port.Poll(raw, false, "");
    ASSERT_TRUE(zone.Step(60)) << zone.Error();
    port.Poll({}, true, "");
    // Simulate a catch-up burst larger than the zone's future tick window.
    for (unsigned n = 0; n < 15; ++n) ASSERT_TRUE(zone.Step(60)) << zone.Error();
    ASSERT_TRUE(zone.Finish()) << zone.Error();
    EXPECT_EQ(zone.Acknowledged(), 16u);
    EXPECT_EQ(port.CommandStream(), nullptr);
    ASSERT_TRUE(port.ConnectInput({"Move", "", {{"Jump", kButtonJump}}}, 1, [](auto) { return true; }));
    InputReplay replay;
    ASSERT_EQ(replay.Load(path, *port.CommandStream(), 60), ReplayResult::Ok);
    ASSERT_EQ(replay.Commands().size(), 16u);
    EXPECT_EQ(replay.Commands()[0].buttons, kButtonJump);
    EXPECT_EQ(replay.Commands()[0].moveY, kFixedScale);
    for (const auto& command : replay.Commands().subspan(1))
    {
        EXPECT_EQ(command.buttons, 0u);
        EXPECT_EQ(command.moveY, 0);
    }
}

TEST(RuntimeInputProfileTests, LocalZoneReplayMatchesLiveAuthorityAndSurfacesDivergence)
{
    using namespace SagaEngine::Input;
    ScopedFiles files;
    const auto path = files.Root() / "walk.sagainput";
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    SagaRuntimeApp::RuntimeZoneInput zone(port);
    ASSERT_TRUE(zone.Start(path)) << zone.Error();
    RawInputFrame raw;
    raw.keys = {{KeyCode::W, true}, {KeyCode::Space, true}, {KeyCode::Space, false}};
    port.Poll(raw, false, "");
    for (unsigned i = 0; i < 12; ++i) ASSERT_TRUE(zone.Step(60)) << zone.Error();
    ASSERT_TRUE(zone.Finish()) << zone.Error();
    const auto live = zone.Report();
    ASSERT_EQ(live.commands, 12u);
    ASSERT_EQ(live.hash.size(), 16u);
    EXPECT_NEAR(live.z, 1.2f, 0.00001f);
    EXPECT_EQ(live.clamped, 0u);
    ASSERT_TRUE(zone.Replay(path, live.hash)) << zone.Error();
    EXPECT_EQ(zone.Report().commands, live.commands);
    EXPECT_EQ(zone.Report().ticks, live.ticks);
    EXPECT_FLOAT_EQ(zone.Report().z, live.z);
    EXPECT_EQ(zone.Acknowledged(), 12u);
    EXPECT_EQ(port.CommandStream(), nullptr);

    auto wrong = live.hash;
    wrong.front() = wrong.front() == '0' ? '1' : '0';
    EXPECT_FALSE(zone.Replay(path, wrong));
    EXPECT_NE(zone.Error().find(live.hash), std::string::npos);
    EXPECT_NE(zone.Error().find(wrong), std::string::npos);
    EXPECT_EQ(port.CommandStream(), nullptr);
}

TEST(RuntimeInputProfileTests, LocalZoneReplayPreservesGapsAndDetectsDifferentPathsToSamePosition)
{
    using namespace SagaEngine::Input;
    ScopedFiles files;
    const auto path = files.Root() / "sparse.sagainput";
    const auto makeTape = [&](KeyCode first, KeyCode second, std::uint32_t start, std::uint32_t gap) {
        RuntimeScriptInputPort writer({});
        ASSERT_TRUE(writer.Configure(ProfileMap()));
        ASSERT_TRUE(writer.ConnectInput({"Move", "", {{"Jump", kButtonJump}}}, start, [](auto) { return true; }));
        ASSERT_TRUE(writer.StartInputRecording());
        RawInputFrame raw;
        raw.frameTimestampUs = start * 1000ull;
        raw.keys = {{first, true}};
        writer.Poll(raw, false, "");
        writer.StepNetworkInput(60);
        raw.frameTimestampUs += 10000;
        raw.keys = {{first, false}, {second, true}};
        writer.Poll(raw, false, "");
        writer.StepNetworkInput(60, start + gap);
        auto tape = writer.TakeInputRecording();
        ASSERT_TRUE(tape);
        ASSERT_EQ(tape->Save(path), ReplayResult::Ok);
    };

    RuntimeScriptInputPort reader({});
    ASSERT_TRUE(reader.Configure(ProfileMap()));
    SagaRuntimeApp::RuntimeZoneInput zone(reader);
    makeTape(KeyCode::W, KeyCode::S, 500, 9);
    ASSERT_TRUE(zone.Replay(path)) << zone.Error();
    EXPECT_EQ(zone.Report().commands, 2u);
    EXPECT_EQ(zone.Report().ticks, 10u);
    EXPECT_NEAR(zone.Report().z, 0.f, 0.00001f);
    const auto baseline = zone.Report().hash;
    makeTape(KeyCode::W, KeyCode::S, 900, 9);
    ASSERT_TRUE(zone.Replay(path, baseline)) << zone.Error();
    makeTape(KeyCode::S, KeyCode::W, 500, 9);
    ASSERT_TRUE(zone.Replay(path)) << zone.Error();
    EXPECT_NEAR(zone.Report().z, 0.f, 0.00001f);
    EXPECT_NE(zone.Report().hash, baseline);
    makeTape(KeyCode::W, KeyCode::S, 500, 1);
    ASSERT_TRUE(zone.Replay(path)) << zone.Error();
    EXPECT_NE(zone.Report().hash, baseline);
}

TEST(RuntimeInputProfileTests, LocalZoneRejectsBadCapturesBeforePlaybackAndKeepsOtherStreams)
{
    using namespace SagaEngine::Input;
    ScopedFiles files;
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    SagaRuntimeApp::RuntimeZoneInput zone(port);
    const auto bad = files.Write("bad.sagainput", "truncated");
    EXPECT_FALSE(zone.Replay(bad));
    EXPECT_EQ(zone.Error(), ReplayMessage(ReplayResult::InvalidFormat));
    EXPECT_EQ(port.CommandStream(), nullptr);
    EXPECT_TRUE(zone.Report().hash.empty());
    ASSERT_TRUE(port.ConnectInput({"Move", "", {}}, 1, [](auto) { return true; }));
    ASSERT_TRUE(port.StartInputRecording());
    port.StepNetworkInput(60);
    const auto file = files.Root() / "other.sagainput";
    auto tape = port.TakeInputRecording();
    ASSERT_TRUE(tape);
    ASSERT_EQ(tape->Save(file), ReplayResult::Ok);
    const auto* existing = port.CommandStream();
    EXPECT_FALSE(zone.Replay(file));
    EXPECT_EQ(port.CommandStream(), existing);
    port.DisconnectInput();
    EXPECT_FALSE(zone.Replay(file));
    EXPECT_EQ(zone.Error(), ReplayMessage(ReplayResult::LayoutMismatch));
    EXPECT_EQ(zone.Acknowledged(), 0u);
    EXPECT_EQ(port.CommandStream(), nullptr);
    std::ofstream corrupt(file, std::ios::binary | std::ios::in | std::ios::out);
    corrupt.seekp(32);
    corrupt.put(0);
    corrupt.close();
    EXPECT_FALSE(zone.Replay(file));
    EXPECT_EQ(zone.Error(), ReplayMessage(ReplayResult::ChecksumMismatch));
}

TEST(RuntimeInputProfileTests, LocalZoneReplayOptionsRejectAmbiguousSourcesAndInvalidHashes)
{
    SagaRuntimeApp::RuntimeInputOptions options;
    EXPECT_TRUE(options.Validate(false).empty());
    options.replayMap = "map.json";
    EXPECT_FALSE(options.Validate(false).empty());
    options.replayMap.clear();
    options.expectedHash = "0000000000000000";
    EXPECT_FALSE(options.Validate(false).empty());
    options.replay = "walk.sagainput";
    EXPECT_TRUE(options.Validate(false).empty());
    EXPECT_FALSE(options.Validate(true).empty());
    options.recording = "output.sagainput";
    EXPECT_FALSE(options.Validate(false).empty());
    options.recording.clear();
    for (auto invalid : {"1234", "00112233445566778", "001122334455667g"})
    {
        options.expectedHash = invalid;
        EXPECT_FALSE(options.Validate(false).empty());
    }
}

TEST(RuntimeInputProfileTests, LocalZoneReplaysFourDirectionMapsWithoutAnAxisAction)
{
    using namespace SagaEngine::Input;
    ScopedFiles files;
    const auto file = files.Root() / "directions.sagainput";
    Play::RuntimeInputMapArtifact map;
    map.actions = {
        {"MoveForward", "Forward", "Gameplay", {{"Keyboard", "W", "W", "Keyboard W"}}},
        {"MoveBack", "Back", "Gameplay", {{"Keyboard", "S", "S", "Keyboard S"}}},
        {"MoveLeft", "Left", "Gameplay", {{"Keyboard", "A", "A", "Keyboard A"}}},
        {"MoveRight", "Right", "Gameplay", {{"Keyboard", "D", "D", "Keyboard D"}}}};
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(map));
    SagaRuntimeApp::RuntimeZoneInput zone(port);
    ASSERT_TRUE(zone.Start(file)) << zone.Error();
    RawInputFrame raw;
    raw.keys = {{KeyCode::W, true}, {KeyCode::D, true}};
    port.Poll(raw, false, "");
    ASSERT_TRUE(zone.Step(60));
    EXPECT_EQ(zone.Acknowledged(), 0u);
    EXPECT_EQ(zone.Prediction().sequence, 1u);
    EXPECT_NEAR(zone.Prediction().x, .07071f, .00001f);
    EXPECT_NEAR(zone.Prediction().z, .07071f, .00001f);
    port.Poll({}, true, "");
    ASSERT_TRUE(zone.Step(60));
    ASSERT_TRUE(zone.Finish()) << zone.Error();
    EXPECT_NEAR(zone.Report().x, 0.07071f, 0.00001f);
    EXPECT_NEAR(zone.Report().z, 0.07071f, 0.00001f);
    EXPECT_EQ(zone.Prediction().confirmed, 2u);
    EXPECT_FLOAT_EQ(zone.Prediction().x, zone.Report().x);
    EXPECT_FLOAT_EQ(zone.Prediction().z, zone.Report().z);
    ASSERT_TRUE(zone.Replay(file, zone.Report().hash)) << zone.Error();
    EXPECT_EQ(zone.Prediction().confirmed, 2u);
    EXPECT_EQ(zone.Prediction().corrections, 0u);
    EXPECT_FLOAT_EQ(zone.Prediction().x, zone.Report().x);
    EXPECT_EQ(zone.Acknowledged(), 2u);
}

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

TEST(RuntimeInputProfileTests, LocalZoneRequiresKnownBindingsAndDoesNotOverwriteRecordings)
{
    ScopedFiles files;
    RuntimeScriptInputPort port({});
    SagaRuntimeApp::RuntimeZoneInput zone(port);
    EXPECT_FALSE(zone.Start());
    ASSERT_TRUE(port.Configure(ProfileMap()));
    const auto path = files.Write("existing.sagainput", "existing");
    EXPECT_FALSE(zone.Start(path));
    EXPECT_EQ(std::filesystem::file_size(path), 8u);
    EXPECT_EQ(port.CommandStream(), nullptr);
}

TEST(RuntimeInputProfileTests, TouchBindingsDriveZoneCommandsAndReplayWithoutMouseEmulation)
{
    using namespace SagaEngine::Input;
    Play::RuntimeInputMapArtifact map;
    map.actions = {
        {"Jump", "Jump", "Gameplay", {{"Touch", "Tap", "Tap", "Touch Tap"}}},
        {"Move", "Move", "Gameplay", {{"Touch", "Drag", "Drag", "Touch Drag", "", 0.f}}, "", true, "Axis2D"}};
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(map));
    std::vector<InputCommand> sent;
    ASSERT_TRUE(port.ConnectInput({"Move", "", {{"Jump", kButtonJump}}}, 7, [&](auto frame) {
        InputCommand cmd{};
        if (InputCommandSerializer::Deserialize(frame.subspan(8), cmd) !=
            InputCommandSerializer::DeserializeResult::Ok) return false;
        sent.push_back(cmd);
        return true;
    }));
    ASSERT_TRUE(port.StartInputRecording());
    RawInputFrame raw;
    raw.touches = {{5, 0, TouchPhase::Down, .1f, .1f, 1, 50}, {5, 0, TouchPhase::Up, .1f, .1f, 0, 60}};
    raw.frameTimestampUs = 70;
    EXPECT_EQ(port.Poll(raw, false, "").PreferredDevice(), "Touch");
    port.StepNetworkInput(60);
    raw.touches = {{5, 1, TouchPhase::Down, .1f, .1f, 1, 90}, {5, 1, TouchPhase::Move, .4f, .1f, 1, 100}};
    raw.frameTimestampUs = 110;
    port.Poll(raw, false, "");
    port.StepNetworkInput(60);
    port.Poll({}, true, "");
    port.StepNetworkInput(60);
    ASSERT_EQ(sent.size(), 3u);
    EXPECT_EQ(sent[0].buttons, kButtonJump);
    EXPECT_EQ(sent[1].buttons, 0u);
    EXPECT_EQ(sent[1].moveX, kFixedScale);
    EXPECT_EQ(sent[2].moveX, 0);
    auto capture = port.TakeInputRecording();
    ASSERT_TRUE(capture);
    ASSERT_EQ(capture->Play(*port.CommandStream(), 60), ReplayResult::Ok);
    for (const auto& original : sent)
    {
        const auto next = capture->Next();
        ASSERT_TRUE(next);
        EXPECT_EQ(ZoneInputFrames::Encode(*next), ZoneInputFrames::Encode(original));
    }
}

TEST(RuntimeInputProfileTests, NetworkStreamFollowsRebindAndIgnoresCaptureFocusLossAndInjection)
{
    using namespace SagaEngine::Input;
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    std::vector<InputCommand> sent;
    const auto send = [&](std::span<const std::uint8_t> frame) {
        InputCommand command{};
        if (InputCommandSerializer::Deserialize(frame.subspan(8), command) !=
            InputCommandSerializer::DeserializeResult::Ok) return false;
        sent.push_back(command);
        return true;
    };
    ASSERT_TRUE(port.ConnectInput({"Move", "", {{"QuickUse", kButtonInteract}}}, 20, send));
    ASSERT_EQ(port.Profile(ProfileOperation::Rebind, "Use", "Keyboard", "E", "R").status, ProfileStatus::Ok);
    RawInputFrame raw;
    raw.keys = {{KeyCode::R, true, false, {}, 100}, {KeyCode::R, false, false, {}, 200},
                {KeyCode::W, true, false, {}, 300}};
    raw.frameTimestampUs = 350;
    port.Poll(raw, false, "");
    port.StepNetworkInput(60);
    port.StepNetworkInput(60);
    ASSERT_EQ(sent.size(), 2u);
    EXPECT_EQ(sent[0].simulationTick, 20u);
    EXPECT_EQ(sent[0].clientTimeUs, 350u);
    EXPECT_TRUE(HasButton(sent[0], kButtonInteract));
    EXPECT_EQ(sent[1].buttons, 0u);
    EXPECT_EQ(sent[1].moveY, kFixedScale);
    port.Profile(ProfileOperation::BeginCapture, "Use", "Keyboard", "E");
    raw.keys = {{KeyCode::Q, true, false, {}, 400}};
    port.Poll(raw, false, "");
    port.StepNetworkInput(60);
    port.Poll({}, false, "Use");
    port.StepNetworkInput(60);
    port.Poll({}, true, "");
    port.StepNetworkInput(60);
    ASSERT_EQ(sent.size(), 5u);
    for (size_t n = 2; n < sent.size(); ++n)
    {
        EXPECT_EQ(sent[n].buttons, 0u);
        EXPECT_EQ(sent[n].moveY, 0);
    }
    EXPECT_TRUE(port.ReceiveInputAck(ZoneInputFrames::Acknowledge(5, 24)));
    EXPECT_EQ(port.CommandStream()->History().GetUnackedCount(), 0u);
    port.DisconnectInput();
    port.StepNetworkInput(60);
    EXPECT_EQ(sent.size(), 5u);
    sent.clear();
    ASSERT_TRUE(port.ConnectInput({"Move", "", {}}, 100, send, 64));
    for (int i = 0; i < 60; ++i) port.StepNetworkInput(60);
    ASSERT_EQ(sent.size(), 64u);
    EXPECT_EQ(sent.back().simulationTick, 163u);
}

TEST(RuntimeInputProfileTests, RecordsResolvedZoneTicksAcrossRebindResamplingAndSendRetries)
{
    using namespace SagaEngine::Input;
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    ASSERT_FALSE(port.StartInputRecording());
    std::vector<ZoneInputFrames::Command> sent;
    bool blocked = true;
    ASSERT_TRUE(port.ConnectInput({"Move", "", {{"QuickUse", kButtonInteract}}}, 90,
        [&](std::span<const uint8_t> frame) {
            if (blocked || frame.size() != ZoneInputFrames::Command{}.size()) return false;
            sent.emplace_back();
            std::copy(frame.begin(), frame.end(), sent.back().begin());
            return true;
        }, 64));
    ASSERT_TRUE(port.StartInputRecording());
    EXPECT_FALSE(port.StartInputRecording());
    ASSERT_EQ(port.Profile(ProfileOperation::Rebind, "Use", "Keyboard", "E", "R").status, ProfileStatus::Ok);
    RawInputFrame raw;
    raw.keys = {{KeyCode::R, true, false, {}, 100}, {KeyCode::R, false, false, {}, 200},
                {KeyCode::W, true, false, {}, 300}};
    raw.frameTimestampUs = 400;
    port.Poll(raw, false, "");
    port.StepNetworkInput(60);
    ASSERT_TRUE(sent.empty());
    ASSERT_EQ(port.Recording()->Commands().size(), 1u);
    blocked = false;
    port.Poll({}, true, "");
    for (int i = 1; i < 60; ++i) port.StepNetworkInput(60);
    ASSERT_EQ(sent.size(), 64u);
    ASSERT_TRUE(port.ReceiveInputAck(ZoneInputFrames::Acknowledge(64, 153)));
    auto recording = port.TakeInputRecording();
    ASSERT_TRUE(recording);
    EXPECT_FALSE(port.Recording());
    ASSERT_EQ(recording->Commands().size(), sent.size());
    EXPECT_TRUE(HasButton(recording->Commands().front(), kButtonInteract));
    EXPECT_EQ(recording->Commands().front().moveY, kFixedScale);
    EXPECT_EQ(recording->Commands()[1].moveY, 0);
    ASSERT_EQ(recording->Play(*port.CommandStream(), 64), ReplayResult::Ok);
    port.DisconnectInput();
    for (const auto& frame : sent)
    {
        const auto command = recording->Next();
        ASSERT_TRUE(command);
        EXPECT_EQ(ZoneInputFrames::Encode(*command), frame);
    }
    EXPECT_EQ(recording->Mode(), ReplayMode::Finished);
}

TEST(RuntimeInputProfileTests, ReloadsActiveProfileAndRestoresAuthoredLabelsBySlot)
{
    using Op = ProfileOperation;
    ScopedFiles files;
    const auto file = files.Root() / "nested" / "profiles.json";
    auto map = ProfileMap();
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(map, file));
    ASSERT_EQ(port.Profile(Op::Select, {}, {}, {}, "Player 2").status, ProfileStatus::Ok);
    ASSERT_EQ(port.Profile(Op::Rebind, "Use", "Keyboard", "E", "Q").status, ProfileStatus::Ok);
    EXPECT_EQ(port.EffectiveMap().actions.front().bindings.front().displayLabel, "Q");
    EXPECT_EQ(map.actions.front().bindings.front().displayLabel, "Use E");
    ASSERT_EQ(port.Profile(Op::Rebind, "Use", "Keyboard", "E", "R").status, ProfileStatus::Ok);
    ASSERT_EQ(port.Profile(Op::Rebind, "Move", "Keyboard", "W", "Z").status, ProfileStatus::Ok);
    std::swap(map.actions[2].bindings[0], map.actions[2].bindings[1]);
    RuntimeScriptInputPort loaded({});
    ASSERT_TRUE(loaded.Configure(map, file));
    EXPECT_EQ(loaded.Profile(Op::Active).value, "Player 2");
    EXPECT_EQ(loaded.Profile(Op::Binding, "Use", "Keyboard", "E").value, "R");
    EXPECT_EQ(loaded.EffectiveMap().actions[2].bindings[1].control, "Z");
    EXPECT_EQ(loaded.Profile(Op::Select, {}, {}, {}, "Default").status, ProfileStatus::Ok);
    EXPECT_EQ(loaded.Profile(Op::Binding, "Use", "Keyboard", "E").value, "E");
    EXPECT_EQ(loaded.Profile(Op::Select, {}, {}, {}, "Player 2").status, ProfileStatus::Ok);
    EXPECT_EQ(loaded.Profile(Op::ResetBinding, "Use", "Keyboard", "E").status, ProfileStatus::Ok);
    EXPECT_EQ(loaded.EffectiveMap().actions.front().bindings.front().displayLabel, "Use E");
    EXPECT_EQ(loaded.Profile(Op::Binding, "Move", "Keyboard", "W").value, "Z");
    EXPECT_EQ(loaded.Profile(Op::ResetProfile).status, ProfileStatus::Ok);
    ASSERT_TRUE(port.Configure(map, file));
    EXPECT_EQ(port.Profile(Op::Binding, "Move", "Keyboard", "W").value, "W");
}

TEST(RuntimeInputProfileTests, RejectsConflictsAndBadSlotsWithoutPublishingOrSaving)
{
    using Op = ProfileOperation;
    ScopedFiles files;
    const auto file = files.Root() / "profiles.json";
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap(), file));
    const auto revision = port.BindingRevision();
    EXPECT_EQ(port.Profile(Op::Select, {}, {}, {}, "../game").status, ProfileStatus::InvalidProfile);
    EXPECT_EQ(port.Profile(Op::Rebind, "QuickUse", "Keyboard", "E", "R").status, ProfileStatus::UnknownBinding);
    EXPECT_EQ(port.Profile(Op::Rebind, "Use", "Keyboard", "E", "Space").status, ProfileStatus::Conflict);
    EXPECT_EQ(port.Profile(Op::Rebind, "Use", "Keyboard", "E", "W").status, ProfileStatus::Conflict);
    EXPECT_EQ(port.Profile(Op::Rebind, "Move", "Keyboard", "W", "S").status, ProfileStatus::Conflict);
    EXPECT_EQ(port.Profile(Op::Rebind, "Use", "Keyboard", "E", "South").status, ProfileStatus::InvalidControl);
    EXPECT_EQ(port.Profile(Op::Rebind, "Throttle", "Gamepad", "RightTrigger", "LeftX").status,
              ProfileStatus::InvalidControl);
    EXPECT_EQ(port.BindingRevision(), revision);
    EXPECT_FALSE(std::filesystem::exists(file));
    EXPECT_EQ(port.Profile(Op::Binding, "Use", "Keyboard", "E").value, "E");
}

TEST(RuntimeInputProfileTests, HeldControlsDoNotTransferOrCompleteOldInteractions)
{
    using namespace SagaEngine::Input;
    using Op = ProfileOperation;
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    RawInputFrame raw;
    raw.keys = {{KeyCode::E, true, false, {}, 1000}, {KeyCode::R, true, false, {}, 2000}};
    const auto& current = port.Poll(raw, false, "");
    ASSERT_TRUE(current.Held().contains("Use"));
    ASSERT_EQ(port.Profile(Op::Rebind, "Use", "Keyboard", "E", "R").status, ProfileStatus::Ok);
    EXPECT_TRUE(current.Held().contains("Use"));
    const auto& next = port.Poll({}, false, "");
    EXPECT_TRUE(next.Released().contains("Use"));
    EXPECT_TRUE(next.Presses().empty());
    EXPECT_TRUE(next.Held().empty());
    raw.keys = {{KeyCode::R, false, false, {}, 3000}, {KeyCode::E, false, false, {}, 4000}};
    EXPECT_TRUE(port.Poll(raw, false, "").Presses().empty());
    raw.keys = {{KeyCode::R, true, false, {}, 5000}, {KeyCode::R, false, false, {}, 6000}};
    EXPECT_EQ(port.Poll(raw, false, "").Presses(), (std::vector<std::string>{"Use", "QuickUse"}));
}

TEST(RuntimeInputProfileTests, CaptureConsumesTheFrameAndWaitsForRelease)
{
    using namespace SagaEngine::Input;
    using Op = ProfileOperation;
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    ASSERT_EQ(port.Profile(Op::BeginCapture, "Use", "Keyboard", "E").status, ProfileStatus::Waiting);
    EXPECT_EQ(port.Profile(Op::Select, {}, {}, {}, "B").status, ProfileStatus::Busy);
    RawInputFrame raw;
    raw.keys = {{KeyCode::Q, true, true, {}, 1000}};
    raw.mouseButtons = {{MouseButton::Left, true, 0, 0, 1, 2000}};
    EXPECT_TRUE(port.Poll(raw, false, "Jump").Presses().empty());
    EXPECT_EQ(port.Profile(Op::Status).status, ProfileStatus::Waiting);
    raw.Clear();
    raw.keys = {{KeyCode::R, true, false, {}, 3000}, {KeyCode::Space, true, false, {}, 4000}};
    EXPECT_TRUE(port.Poll(raw, false, "").Presses().empty());
    EXPECT_EQ(port.Profile(Op::Status).status, ProfileStatus::Ok);
    EXPECT_EQ(port.Profile(Op::Binding, "Use", "Keyboard", "E").value, "R");
    EXPECT_TRUE(port.Poll({}, false, "").Held().empty());
    raw.keys = {{KeyCode::R, false, false, {}, 5000}, {KeyCode::R, true, false, {}, 6000}};
    EXPECT_EQ(port.Poll(raw, false, "").Presses(), std::vector<std::string>{"Use"});
    ASSERT_EQ(port.Profile(Op::BeginCapture, "Jump", "Keyboard", "Space").status, ProfileStatus::Waiting);
    raw.keys = {{KeyCode::Escape, true, false, {}, 7000}};
    EXPECT_TRUE(port.Poll(raw, false, "").Presses().empty());
    EXPECT_EQ(port.Profile(Op::Status).status, ProfileStatus::Cancelled);
    port.Profile(Op::BeginCapture, "Jump", "Keyboard", "Space");
    port.Poll({}, true, "");
    EXPECT_EQ(port.Profile(Op::Status).status, ProfileStatus::Cancelled);
}

TEST(RuntimeInputProfileTests, MouseAndPadCaptureAndAnalogProcessing)
{
    using namespace SagaEngine::Input;
    using Op = ProfileOperation;
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    RawInputFrame raw;
    port.Profile(Op::BeginCapture, "Use", "Mouse", "Left");
    raw.mouseButtons = {{MouseButton::Right, true, 0, 0, 1, 1}};
    port.Poll(raw, false, "");
    EXPECT_EQ(port.Profile(Op::Binding, "Use", "Mouse", "Left").value, "Right");
    port.Profile(Op::BeginCapture, "Use", "Gamepad", "South");
    raw.Clear();
    raw.gamepadButtons = {{7, GamepadButton::West, true, 2}};
    port.Poll(raw, false, "");
    EXPECT_EQ(port.Profile(Op::Binding, "Use", "Gamepad", "South").value, "West");
    EXPECT_EQ(port.Profile(Op::BeginCapture, "Move", "Gamepad", "LeftStick").status,
              ProfileStatus::InvalidControl);
    ASSERT_EQ(port.Profile(Op::Rebind, "Move", "Gamepad", "LeftStick", "RightStick").status,
              ProfileStatus::Ok);
    raw.Clear();
    raw.gamepadAxes = {{7, GamepadAxis::LeftX, 1.f, 3}, {7, GamepadAxis::RightX, 0.625f, 4}};
    const auto value = port.Poll(raw, false, "").Axis("Move");
    ASSERT_TRUE(value);
    EXPECT_FLOAT_EQ(value->x, 0.5f);
}

TEST(RuntimeInputProfileTests, PreservesActiveExclusiveContextAcrossEdits)
{
    using Op = ProfileOperation;
    using Context = RuntimeScriptInputPort::Operation;
    RuntimeScriptInputPort port({}, {{"game", {{"Menu", {Context::Push, Context::Pop}}}}});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    SagaEngine::Scripting::ScriptStateContext caller{};
    caller.behaviorId = "game";
    ASSERT_TRUE(port.Context(caller, "Menu", Context::Push).value);
    ASSERT_EQ(port.Profile(Op::Rebind, "Use", "Keyboard", "E", "Q").status, ProfileStatus::Ok);
    EXPECT_EQ(port.Poll({}, false, "Use").Presses(), std::vector<std::string>{"Confirm"});
    ASSERT_TRUE(port.Context(caller, "Menu", Context::Pop).value);
    EXPECT_EQ(port.Poll({}, false, "Use").Presses(), (std::vector<std::string>{"Use", "QuickUse"}));
}

TEST(RuntimeInputProfileTests, CaptureSeesPhysicalKeysWhenUiFiltersGameplay)
{
    using namespace SagaEngine::Input;
    using Op = ProfileOperation;
    RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(ProfileMap()));
    port.Profile(Op::BeginCapture, "Use", "Keyboard", "E");
    ASSERT_TRUE(port.Capturing());
    RawInputFrame raw;
    raw.keys = {{KeyCode::Space, true, false, {}, 100}};
    EXPECT_TRUE(port.Poll({}, false, "", &raw).Presses().empty());
    EXPECT_FALSE(port.Capturing());
    EXPECT_EQ(port.Profile(Op::Status).status, ProfileStatus::Conflict);
    EXPECT_EQ(port.Profile(Op::Binding, "Use", "Keyboard", "E").value, "E");
    port.Profile(Op::BeginCapture, "Use", "Keyboard", "E");
    raw.keys = {{KeyCode::Z, true, false, {}, 200}};
    EXPECT_TRUE(port.Poll({}, false, "", &raw).Presses().empty());
    EXPECT_EQ(port.Profile(Op::Binding, "Use", "Keyboard", "E").value, "Z");
    EXPECT_TRUE(port.Poll({}, false, "").Held().empty());
}

TEST(RuntimeInputProfileTests, StaleSessionCannotOverwriteNewerSettings)
{
    using Op = ProfileOperation;
    ScopedFiles files;
    const auto file = files.Root() / "shared.json";
    RuntimeScriptInputPort first({}), second({});
    ASSERT_TRUE(first.Configure(ProfileMap(), file));
    ASSERT_TRUE(second.Configure(ProfileMap(), file));
    ASSERT_EQ(first.Profile(Op::Rebind, "Use", "Keyboard", "E", "Q").status, ProfileStatus::Ok);
    EXPECT_EQ(second.Profile(Op::Rebind, "Use", "Keyboard", "E", "R").status, ProfileStatus::StorageError);
    EXPECT_EQ(second.Profile(Op::Binding, "Use", "Keyboard", "E").value, "E");
    ASSERT_TRUE(second.Configure(ProfileMap(), file));
    EXPECT_EQ(second.Profile(Op::Binding, "Use", "Keyboard", "E").value, "Q");
}

TEST(RuntimeInputProfileTests, DamagedFilesAndWriteFailuresKeepAuthoredMap)
{
    using Op = ProfileOperation;
    ScopedFiles files;
    RuntimeScriptInputPort port({});
    for (const std::string bytes : {"{", R"({"version":99,"profiles":{},"active":"Default"})",
        R"({"version":1,"active":"Default","profiles":{"Default":[{"action":"Use","device":"Keyboard","original":"E","control":"Space"}]}})"})
    {
        auto file = files.Write("bad.json", bytes);
        ASSERT_TRUE(port.Configure(ProfileMap(), file));
        EXPECT_EQ(port.Profile(Op::Status).status, ProfileStatus::StorageError);
        EXPECT_EQ(port.Profile(Op::ResetProfile).status, ProfileStatus::StorageError);
        EXPECT_EQ(RuntimeLaunchSession::ReadFile(file), bytes);
        EXPECT_EQ(port.Profile(Op::Binding, "Use", "Keyboard", "E").value, "E");
    }
    const auto parent = files.Root() / "blocked";
    ASSERT_TRUE(port.Configure(ProfileMap(), parent / "profiles.json"));
    files.Write("blocked", "ordinary file");
    EXPECT_EQ(port.Profile(Op::Rebind, "Use", "Keyboard", "E", "R").status, ProfileStatus::StorageError);
    EXPECT_EQ(port.Profile(Op::Binding, "Use", "Keyboard", "E").value, "E");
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

TEST(RuntimeScriptSessionTests, StoredObjectsWaitOutOfPlayAndTheirCopiesPlay)
{
    using Place = Play::RuntimeScenePlace;
    Play::RuntimeSceneArtifact scene;
    scene.schemaVersion = 3;
    Play::RuntimeSceneEntity start{.entityId = "start", .name = "Start", .kind = "PlayerStart"};
    start.transform.position = {5.0, 0.5, 2.0};
    scene.entities.push_back(start);
    scene.entities.push_back({.entityId = "crate", .name = "Crate", .kind = "Part",
                              .place = Place::ServerStorage});
    scene.entities.push_back({.entityId = "lid", .name = "Lid", .kind = "Part",
                              .place = Place::ServerStorage, .parentEntityId = "crate"});
    scene.entities.push_back({.entityId = "hero", .name = "Hero", .kind = "Character",
                              .place = Place::PlayerTemplate});

    // A server or a player: the template waits for players to join.
    RuntimeWorld shared(scene, false);
    EXPECT_TRUE(shared.IsActive(0));
    EXPECT_FALSE(shared.IsActive(1));
    EXPECT_FALSE(shared.IsVisible(1));
    EXPECT_FALSE(shared.IsActive(2));  // inside the stored crate
    EXPECT_FALSE(shared.IsActive(3));
    EXPECT_EQ(shared.Definitions()[1].place, Place::ServerStorage);
    EXPECT_EQ(shared.Definitions()[3].place, Place::PlayerTemplate);

    // A copy of the crate is in play, lid and all, and lives in the world.
    const auto copy = shared.Script().CloneEntity(shared.Handle("crate"));
    ASSERT_TRUE(copy.Succeeded());
    ASSERT_EQ(shared.EntityCount(), 6U);
    EXPECT_TRUE(shared.IsActive(4));
    EXPECT_TRUE(shared.IsVisible(4));
    EXPECT_TRUE(shared.IsActive(5));
    EXPECT_EQ(shared.Definitions()[4].place, Place::World);
    EXPECT_EQ(shared.Definitions()[5].place, Place::World);
    EXPECT_FALSE(shared.IsActive(1));  // the original stays stored

    // Offline, the template is the one player's character, at the start.
    RuntimeWorld single(scene, true);
    EXPECT_TRUE(single.IsActive(3));
    EXPECT_EQ(single.Definitions()[3].place, Place::World);
    const auto at = single.Script().GetPosition(single.Handle("hero"));
    ASSERT_TRUE(at.Succeeded());
    EXPECT_FLOAT_EQ(at.position.x, 5.0F);
    EXPECT_FLOAT_EQ(at.position.z, 2.0F);
    EXPECT_FALSE(single.IsActive(1));  // storage stays stored
}
