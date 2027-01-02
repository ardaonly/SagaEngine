// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeSessionScriptTests.cpp
/// @brief Runtime session tests for the script session.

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
namespace
{
using ProfileOperation = RuntimeScriptInputPort::ProfileOp;
using ProfileStatus = RuntimeScriptInputPort::ProfileStatus;

} // namespace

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

} // namespace

TEST(RuntimeScriptSessionTests, CloneImagesHaveNoPhysicsOrScriptsEvenOnChildren)
{
    Play::RuntimeSceneArtifact scene;
    Play::RuntimeSceneEntity bee{.entityId = "bee", .name = "Bee"};
    bee.scriptBehaviors.emplace_back();
    bee.collider.emplace();
    bee.rigidBody.emplace();
    bee.triggerVolume.emplace();
    bee.meshRenderer.emplace();
    scene.entities.push_back(bee);
    bee.entityId = "wing";
    bee.parentEntityId = "bee";
    scene.entities.push_back(bee);
    RuntimeWorld world(scene, true);
    int width = 0;
    const auto source = world.Handle("bee");
    ASSERT_TRUE(world.Script().CloneBatch(source, 1, true, width).Succeeded());
    ASSERT_EQ(width, 2);
    ASSERT_TRUE(world.Script().CloneBatch(source, 1, false, width).Succeeded());
    ASSERT_EQ(world.EntityCount(), 6U);
    for (std::size_t i = 2; i < 4; ++i)
    {
        const auto& image = world.Definitions()[i];
        EXPECT_TRUE(image.meshRenderer.has_value());
        EXPECT_TRUE(image.scriptBehaviors.empty());
        EXPECT_FALSE(image.collider.has_value());
        EXPECT_FALSE(image.rigidBody.has_value());
        EXPECT_FALSE(image.triggerVolume.has_value());
        const auto& body = world.Definitions()[i + 2];
        EXPECT_EQ(body.scriptBehaviors.size(), 1U);
        EXPECT_TRUE(body.collider.has_value());
        EXPECT_TRUE(body.rigidBody.has_value());
    }
}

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
