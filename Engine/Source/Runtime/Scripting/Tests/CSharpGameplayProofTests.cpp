// SPDX-License-Identifier: MPL-2.0
/// @file CSharpGameplayProofTests.cpp
/// @brief Editorless proof tests for CLI-compiled C# gameplay scripts.

#include <SagaEngine/Client/Gameplay/ZoneGameplaySession.h>
#include "CSharpGameplayProofTestsSupport.h"
#include <SagaEngine/ECS/ComponentRegistry.h>
#include <SagaEngine/ECS/Components/TransformComponent.h>
#include <SagaEngine/Scripting/CSharpScriptHost.hpp>
#include <SagaEngine/Scripting/ScriptLifecycleService.hpp>
#include <SagaEngine/Scripting/WorldStateScriptWorld.hpp>
#include <SagaEngine/Simulation/WorldState.h>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#if !defined(_WIN32)
#include <sys/wait.h>
#endif
using namespace CSharpGameplayProofTestsSupport;

namespace
{
constexpr const char* kSelfScriptId = "script://gameplay/editorless-proof";

[[nodiscard]] std::string SelfMovementSource()
{
    return R"csharp(
namespace Game;

using SagaEngine.Scripting;

[SagaScriptId("script://gameplay/editorless-proof")]
public sealed class EditorlessSelfMovementScript : SagaScript
{
    [BlockCallable]
    [BlockCategory("Gameplay")]
    [BlockName("Move Self")]
    [ServerOnly]
    [RequiresCapability("Gameplay.Transform.Read")]
    [RequiresCapability("Gameplay.Transform.Write")]
    public void MoveSelfBlock()
    {
    }

    public override void OnCreate()
    {
        Context.Log.Info("SelfProof:Create");
    }

    public override void OnStart()
    {
        Context.Self.TrySetPosition(1.0F, 2.0F, 3.0F);
        Context.Log.Info("SelfProof:Start");
    }

    public override void OnUpdate(float deltaTime)
    {
        if (!Context.Self.TryGetPosition(out var position))
        {
            Context.Log.Error("SelfProof:ReadFailed");
            return;
        }

        Context.Self.TrySetPosition(
            position.X + deltaTime * 2.0F,
            position.Y + 1.0F,
            position.Z - deltaTime);
        Context.Log.Info("SelfProof:Update:" + Format(deltaTime));
    }

    private static string Format(float value)
    {
        return value.ToString("R", System.Globalization.CultureInfo.InvariantCulture);
    }
}
)csharp";
}

} // namespace

TEST(CSharpGameplayProofTests, EditorlessCompiledScriptMutatesSelfPosition)
{
    EnsureTransformRegistered();
    const auto root = TempProjectRoot("saga_csharp_gameplay_self_proof");
    ASSERT_TRUE(CompileProject(root, SelfMovementSource(), "SelfGameplayProof"));
    SetGrantedCapabilities(
        root,
        {kTransformReadCapability, kTransformWriteCapability});

    WorldState worldState;
    WorldStateScriptWorld scriptWorld(worldState);
    const auto self = scriptWorld.CreateEntity("self").entity;
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(scriptWorld, logs));
    ScriptPackageValidationOptions validationOptions;
    validationOptions.expectedPackageDestination = "server";
    ScriptLifecycleService service(host, {}, validationOptions);

    const auto load = service.LoadPackage(MakePackageRequest(root));
    ASSERT_TRUE(load.Succeeded()) << DescribeDiagnostics(load.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        load.package,
        kSelfScriptId,
        "Game.EditorlessSelfMovementScript",
        self));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    ASSERT_TRUE(service.StartInstance(instance.instance).Succeeded());
    ASSERT_TRUE(service.UpdateInstance(instance.instance, 0.25).Succeeded());
    ASSERT_TRUE(service.UpdateInstance(instance.instance, 0.75).Succeeded());

    const auto position = scriptWorld.GetPosition(self);
    ASSERT_TRUE(position.Succeeded()) << DescribeDiagnostics(position.diagnostics);
    EXPECT_FLOAT_EQ(position.position.x, 3.0F);
    EXPECT_FLOAT_EQ(position.position.y, 4.0F);
    EXPECT_FLOAT_EQ(position.position.z, 2.0F);
    EXPECT_TRUE(HasLog(logs, "SelfProof:Create"));
    EXPECT_TRUE(HasLog(logs, "SelfProof:Start"));
    EXPECT_TRUE(HasLog(logs, "SelfProof:Update:0.25"));
    EXPECT_TRUE(HasLog(logs, "SelfProof:Update:0.75"));
}


[[nodiscard]] std::string HighLevelMoverSource()
{
    return R"csharp(
namespace Game;

using SagaEngine.Scripting;

[SagaScriptId("script://gameplay/high-level-proof")]
public sealed class HighLevelMover : SagaBehavior
{
    // The legacy compile pipeline packages only scripts with a block binding.
    [BlockCallable]
    [BlockCategory("Gameplay")]
    [BlockName("Rise")]
    [ServerOnly]
    [RequiresCapability("Gameplay.Transform.Read")]
    [RequiresCapability("Gameplay.Transform.Write")]
    public void RiseBlock()
    {
    }

    public override void OnUpdate(float dt)
    {
        Self.Position += Vector3.Up * dt;
        Self.Move(2 * dt, 0, 0);
        Log.Info("HighLevel:" + Time.Frame);
    }
}
)csharp";
}

TEST(CSharpGameplayProofTests, CompiledHighLevelBehaviorMovesSelf)
{
    EnsureTransformRegistered();
    const auto root = TempProjectRoot("saga_csharp_gameplay_high_level_proof");
    ASSERT_TRUE(CompileProject(root, HighLevelMoverSource(), "HighLevelGameplayProof"));
    SetGrantedCapabilities(root, {kTransformReadCapability, kTransformWriteCapability});

    WorldState worldState;
    WorldStateScriptWorld scriptWorld(worldState);
    const auto self = scriptWorld.CreateEntity("self").entity;
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(scriptWorld, logs));
    ScriptPackageValidationOptions validationOptions;
    validationOptions.expectedPackageDestination = "server";
    ScriptLifecycleService service(host, {}, validationOptions);

    const auto load = service.LoadPackage(MakePackageRequest(root));
    ASSERT_TRUE(load.Succeeded()) << DescribeDiagnostics(load.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        load.package, "script://gameplay/high-level-proof", "Game.HighLevelMover", self));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);
    ASSERT_TRUE(service.StartInstance(instance.instance).Succeeded());
    const std::vector<ScriptInstanceHandle> batch{instance.instance};
    ASSERT_TRUE(service.UpdateInstances(batch, 0.25).Succeeded());
    ASSERT_TRUE(service.UpdateInstances(batch, 0.75).Succeeded());

    const auto position = scriptWorld.GetPosition(self);
    ASSERT_TRUE(position.Succeeded()) << DescribeDiagnostics(position.diagnostics);
    EXPECT_FLOAT_EQ(position.position.x, 2.0F);
    EXPECT_FLOAT_EQ(position.position.y, 1.0F);
    EXPECT_TRUE(HasLog(logs, "HighLevel:1"));
    EXPECT_TRUE(HasLog(logs, "HighLevel:2"));
}

TEST(CSharpGameplayProofTests, BehaviorSystemAndGameObjectShareLiveEcsState)
{
    const auto root = TempProjectRoot("saga_csharp_gameplay_ecs_proof");
    const auto source = R"csharp(
namespace Game;
using SagaEngine.Scripting;

[SagaScriptId("script://gameplay/door")]
public sealed class Door : SagaBehavior
{
    [BlockCallable, BlockCategory("Gameplay"), BlockName("Door"), ServerOnly]
    [RequiresCapability("Gameplay.Transform.Write")]
    public void DoorBlock() { }

    public override void OnStart() => Self.Position = new Vector3(2, 0, 0);
}

[SagaScriptId("script://gameplay/doors")]
public sealed class Doors : SagaSystem
{
    [BlockCallable, BlockCategory("Gameplay"), BlockName("Doors"), ServerOnly]
    [RequiresCapability("Gameplay.World.FindEntity")]
    [RequiresCapability("Gameplay.Transform.Read")]
    [RequiresCapability("Gameplay.Transform.Write")]
    public void DoorsBlock() { }

    private GameObject previous;
    public override void OnUpdate(float dt)
    {
        var door = World.Find("door");
        var attached = World.Query<Door, TransformComponent>();
        var house = World.Find("house");
        var inside = house.QueryInChildren<Door, TransformComponent>();
        if (Time.Frame == 1)
        {
            previous = door;
            if (inside.Count != 1 || !inside[0].Is(door) ||
                house.QueryInChildren<TransformComponent>().Count != 18 ||
                house.QueryInChildren<TransformComponent>(includeSelf: true).Count != 19 ||
                house.QueryInChildren<Door, LocalLightComponent>().Count != 0 ||
                door.QueryInChildren<Door>(includeSelf: true).Count != 1 ||
                World.Find("extra17").QueryInChildren<Door>(includeSelf: true).Count != 0 ||
                World.Find("missing").QueryInChildren<TransformComponent>(true).Count != 0 ||
                World.Query<Door>().Count != 1 || attached.Count != 1 ||
                World.Query<TransformComponent, TintComponent>().Count != 20 ||
                !door.Has<TransformComponent>() || door.Has<LocalLightComponent>() ||
                !door.Parent.IsValid || door.Parent.Position.X != 10 ||
                attached[0].WorldPosition.X != 12 || attached[0].Position.X != 2) return;
            var rows = attached.Positions();
            rows[0] = new Vector3(4, 0, 0);
            attached.SetPositions(rows);
            if (door.WorldPosition.X == 14) Log.Info("Ecs:shared");
        }
        else if (!previous.IsValid && door.IsValid && !door.Parent.IsValid &&
                 inside.Count == 0 && previous.QueryInChildren<TransformComponent>(true).Count == 0 &&
                 house.QueryInChildren<TransformComponent>().Count == 17 &&
                 attached.Count == 0 && World.Query<Door>().Count == 0 &&
                 World.Query<TransformComponent>().Count == 20 && door.Position.X == 7)
        {
            Log.Info("Ecs:rebound");
        }
    }
}
)csharp";
    ASSERT_TRUE(CompileProject(root, source, "SharedEcsGameplayProof"));
    SetGrantedCapabilities(root, {kTransformWriteCapability}, "script://gameplay/door");
    SetGrantedCapabilities(root, {"Gameplay.World.FindEntity", kTransformReadCapability,
        kTransformWriteCapability}, "script://gameplay/doors");

    WorldState state;
    WorldStateScriptWorld world(state);
    const auto parent = world.AddEntity("house", "House");
    const auto door = world.AddEntity("door", "Door");
    ASSERT_TRUE(world.SetParent(door, parent));
    ASSERT_TRUE(world.SetPosition(parent, {10, 0, 0}).Succeeded());
    for (int i = 0; i < 18; ++i)
    {
        const auto extra = world.AddEntity("extra" + std::to_string(i), "Extra");
        if (i < 17) ASSERT_TRUE(world.SetParent(extra, parent));
    }
    std::vector<ScriptLogEvent> logs;
    CSharpScriptHost host(HostOptions(world, logs));
    ScriptPackageValidationOptions validation;
    validation.expectedPackageDestination = "server";
    ScriptLifecycleService service(host, {}, validation);
    const auto load = service.LoadPackage(MakePackageRequest(root));
    ASSERT_TRUE(load.Succeeded()) << DescribeDiagnostics(load.diagnostics);
    const auto behavior = service.CreateInstance(MakeInstanceRequest(
        load.package, "script://gameplay/door", "Game.Door", door));
    const auto system = service.CreateInstance(MakeInstanceRequest(
        load.package, "script://gameplay/doors", "Game.Doors", parent));
    ASSERT_TRUE(behavior.Succeeded()) << DescribeDiagnostics(behavior.diagnostics);
    ASSERT_TRUE(system.Succeeded()) << DescribeDiagnostics(system.diagnostics);
    ASSERT_TRUE(service.StartInstance(behavior.instance).Succeeded());
    ASSERT_TRUE(service.StartInstance(system.instance).Succeeded());
    const std::vector<ScriptInstanceHandle> batch{system.instance};
    const auto first = service.UpdateInstances(batch, 0.1);
    ASSERT_TRUE(first.Succeeded()) << DescribeDiagnostics(first.diagnostics);
    EXPECT_TRUE(HasLog(logs, "Ecs:shared"));
    const auto old = *world.EcsEntity(door);
    EXPECT_FLOAT_EQ(state.GetComponent<TransformComponent>(old)->transform.position.x, 4);
    ASSERT_TRUE(state.DestroyEntity(old));
    const auto replacement = world.AddEntity("door", "Replacement");
    EXPECT_EQ(world.EcsEntity(replacement)->id, old.id);
    ASSERT_TRUE(world.SetPosition(replacement, {7, 0, 0}).Succeeded());
    const auto second = service.UpdateInstances(batch, 0.1);
    ASSERT_TRUE(second.Succeeded()) << DescribeDiagnostics(second.diagnostics);
    EXPECT_TRUE(HasLog(logs, "Ecs:rebound"));
}
