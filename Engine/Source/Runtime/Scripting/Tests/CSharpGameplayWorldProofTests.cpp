// SPDX-License-Identifier: MPL-2.0
/// @file CSharpGameplayWorldProofTests.cpp
/// @brief C# gameplay proof tests for game objects, ancestor queries, client
///        requests, loading scenes and creating objects.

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
using SagaEngine::Scripting::ISagaScriptRuntimePort;

using SagaEngine::Scripting::ScriptHostDiagnostics::CapabilityGrantMissing;
using SagaEngine::Scripting::ScriptHostOperationResult;

using SagaEngine::Scripting::ScriptStateContext;

constexpr const char* kCreateEntityCapability = "Gameplay.World.CreateEntity";

constexpr const char* kCreateScriptId =
    "script://gameplay/editorless-create-entity-proof";

[[nodiscard]] std::string CreateEntitySource()
{
    return R"csharp(
namespace Game;

using SagaEngine.Scripting;

[SagaScriptId("script://gameplay/editorless-create-entity-proof")]
public sealed class EditorlessCreateEntityScript : SagaScript
{
    [BlockCallable]
    [BlockCategory("Gameplay")]
    [BlockName("Create Entity")]
    [ServerOnly]
    [RequiresCapability("Gameplay.World.CreateEntity")]
    [RequiresCapability("Gameplay.Transform.Read")]
    [RequiresCapability("Gameplay.Transform.Write")]
    public void CreateEntityBlock()
    {
    }

    public override void OnStart()
    {
        if (!Context.World.TryCreateEntity("proof-spawn", out var entity))
        {
            Context.Log.Error("CreateProof:CreateFailed");
            return;
        }

        entity.TrySetPosition(7.0F, 8.0F, 9.0F);
        if (entity.TryGetPosition(out var position))
        {
            Context.Log.Info("CreateProof:Position:" + Format(position.X));
        }
    }

    private static string Format(float value)
    {
        return value.ToString("R", System.Globalization.CultureInfo.InvariantCulture);
    }
}
)csharp";
}

} // namespace

TEST(CSharpGameplayProofTests, GameObjectReadsLocalAndEffectiveFlagsThroughTheBridge)
{
    const auto root = TempProjectRoot("saga_csharp_hierarchy_flags_proof");
    const auto source = R"csharp(
namespace Game;
using SagaEngine.Scripting;

[SagaScriptId("script://gameplay/flags")]
public sealed class FlagReader : SagaBehavior
{
    [BlockCallable, BlockCategory("Gameplay"), BlockName("Read Flags"), ServerOnly]
    [RequiresCapability("Gameplay.Entity.Active")]
    public void ReadBlock() { }

    public override void OnStart()
    {
        if (Self.Active && Self.Visible && Self.ActiveInHierarchy && !Self.VisibleInHierarchy)
            Log.Info("Flags:hidden");
    }

    public override void OnUpdate(float dt)
    {
        if (Self.ActiveInHierarchy && Self.VisibleInHierarchy) Log.Info("Flags:shown");
    }
}
)csharp";
    ASSERT_TRUE(CompileProject(root, source, "HierarchyFlagsProof"));
    // This editorless fixture uses the binding compiler. In the editor the
    // project worker also requests appearance access for Self.Visible.
    // Model that request in both manifests before issuing the grants.
    const auto addVisibilityRequest = [&](const char* file, const char* entries)
    {
        const auto path = root / "Build" / "Manifests" / file;
        auto manifest = ReadJson(path);
        auto& scripts = manifest.at(entries);
        ASSERT_EQ(scripts.size(), 1u);
        auto& script = scripts.at(0);
        ASSERT_EQ(script.at("scriptId"), "script://gameplay/flags");
        auto& requested = script.at("requestedCapabilities");
        ASSERT_EQ(requested, JsonStringArray({"Gameplay.Entity.Active"}));
        requested.push_back("World.Appearance.ReadWrite");
        WriteJson(path, manifest);
    };
    addVisibilityRequest("script_artifacts.json", "artifacts");
    addVisibilityRequest("script_capabilities.json", "scripts");
    SetGrantedCapabilities(root, {"Gameplay.Entity.Active", "World.Appearance.ReadWrite"});
    WorldState state;
    WorldStateScriptWorld world(state);
    const auto room = world.AddEntity("room", "Room");
    const auto lamp = world.AddEntity("lamp", "Lamp");
    ASSERT_TRUE(world.SetParent(lamp, room));
    ASSERT_TRUE(world.SetVisible(room, false).Succeeded());
    std::vector<ScriptLogEvent> logs;
    CSharpScriptHost host(HostOptions(world, logs));
    ScriptPackageValidationOptions validation;
    validation.expectedPackageDestination = "server";
    ScriptLifecycleService service(host, {}, validation);
    const auto load = service.LoadPackage(MakePackageRequest(root));
    ASSERT_TRUE(load.Succeeded()) << DescribeDiagnostics(load.diagnostics);
    const auto reader = service.CreateInstance(MakeInstanceRequest(
        load.package, "script://gameplay/flags", "Game.FlagReader", lamp));
    ASSERT_TRUE(reader.Succeeded()) << DescribeDiagnostics(reader.diagnostics);
    ASSERT_TRUE(service.StartInstance(reader.instance).Succeeded());
    EXPECT_TRUE(HasLog(logs, "Flags:hidden"));
    ASSERT_TRUE(world.SetVisible(room, true).Succeeded());
    ASSERT_TRUE(service.UpdateInstance(reader.instance, 0.1).Succeeded());
    EXPECT_TRUE(HasLog(logs, "Flags:shown"));
}

TEST(CSharpGameplayProofTests, AncestorQueriesKeepProximityAcrossBehaviorRemovalAndReparenting)
{
    const auto root = TempProjectRoot("saga_csharp_gameplay_parents_proof");
    const auto source = R"csharp(
namespace Game;
using SagaEngine.Scripting;

[SagaScriptId("script://gameplay/vehicle")]
public sealed class Vehicle : SagaBehavior
{
    [BlockCallable, BlockCategory("Gameplay"), BlockName("Vehicle"), ServerOnly]
    public void VehicleBlock() { }
}

[SagaScriptId("script://gameplay/seat")]
public sealed class Seat : SagaBehavior
{
    [BlockCallable, BlockCategory("Gameplay"), BlockName("Seat"), ServerOnly]
    [RequiresCapability("Gameplay.World.FindEntity")]
    public void SeatBlock() { }

    public override void OnUpdate(float dt)
    {
        var owner = Self.FindInParents<Vehicle, TransformComponent>();
        var vehicles = Self.QueryInParents<Vehicle>();
        var chain = Self.QueryInParents<TransformComponent>();
        if (Self.FindInParents<Seat>().IsValid || !Self.FindInParents<Seat>(true).Is(Self)) return;
        if (Time.Frame == 1 && chain.Count == 19 && vehicles.Count == 2 &&
            owner.Is(World.Find("inner")) && owner.Behavior<Vehicle>() != null &&
            vehicles[0].Is(owner) && vehicles[1].Is(World.Find("outer")) &&
            chain[0].Is(owner) && chain[18].Is(vehicles[1]) &&
            !Self.FindInParents<Vehicle, LocalLightComponent>().IsValid &&
            !vehicles[1].FindInParents<TransformComponent>().IsValid &&
            Self.QueryInChildren<TransformComponent>().Count == 0)
            Log.Info("Parents:nearest");
        if (Time.Frame == 2 && chain.Count == 19 && vehicles.Count == 1 &&
            owner.Is(World.Find("outer")) && vehicles[0].Is(owner))
            Log.Info("Parents:removed");
        if (Time.Frame == 3 && chain.Count == 1 && vehicles.Count == 0 && !owner.IsValid)
            Log.Info("Parents:moved");
    }
}
)csharp";
    ASSERT_TRUE(CompileProject(root, source, "ParentQueryGameplayProof"));
    SetGrantedCapabilities(root, {"Gameplay.World.FindEntity"}, "script://gameplay/seat");
    WorldState state;
    WorldStateScriptWorld world(state);
    const auto outer = world.AddEntity("outer", "Outer");
    auto parent = outer;
    for (int i = 0; i < 17; ++i)
    {
        const auto part = world.AddEntity("part" + std::to_string(i), "Part");
        ASSERT_TRUE(world.SetParent(part, parent));
        parent = part;
    }
    const auto inner = world.AddEntity("inner", "Inner");
    const auto seat = world.AddEntity("seat", "Seat");
    ASSERT_TRUE(world.SetParent(inner, parent));
    ASSERT_TRUE(world.SetParent(seat, inner));

    std::vector<ScriptLogEvent> logs;
    CSharpScriptHost host(HostOptions(world, logs));
    ScriptPackageValidationOptions validation;
    validation.expectedPackageDestination = "server";
    ScriptLifecycleService service(host, {}, validation);
    const auto load = service.LoadPackage(MakePackageRequest(root));
    ASSERT_TRUE(load.Succeeded()) << DescribeDiagnostics(load.diagnostics);
    const auto vehicle = [&](ScriptEntityHandle entity) {
        return service.CreateInstance(MakeInstanceRequest(
            load.package, "script://gameplay/vehicle", "Game.Vehicle", entity));
    };
    const auto first = vehicle(outer);
    const auto second = vehicle(inner);
    const auto observer = service.CreateInstance(MakeInstanceRequest(
        load.package, "script://gameplay/seat", "Game.Seat", seat));
    for (const auto* instance : {&first, &second, &observer})
    {
        ASSERT_TRUE(instance->Succeeded()) << DescribeDiagnostics(instance->diagnostics);
        ASSERT_TRUE(service.StartInstance(instance->instance).Succeeded());
    }
    const std::vector<ScriptInstanceHandle> batch{observer.instance};
    ASSERT_TRUE(service.UpdateInstances(batch, 0.1).Succeeded());
    EXPECT_TRUE(HasLog(logs, "Parents:nearest"));
    ASSERT_TRUE(service.DestroyInstance(second.instance).Succeeded());
    ASSERT_TRUE(service.UpdateInstances(batch, 0.1).Succeeded());
    EXPECT_TRUE(HasLog(logs, "Parents:removed"));
    const auto other = world.AddEntity("other", "Other");
    ASSERT_TRUE(world.SetParent(seat, other));
    ASSERT_TRUE(service.UpdateInstances(batch, 0.1).Succeeded());
    EXPECT_TRUE(HasLog(logs, "Parents:moved"));
}

TEST(CSharpGameplayProofTests, ClientBehaviorRequestsUseWithoutChangingTheReplica)
{
    const auto root = TempProjectRoot("saga_csharp_use_proof");
    const auto source = R"csharp(
namespace Game;
using SagaEngine.Scripting;

[SagaScriptId("script://gameplay/use-door")]
public sealed class UseDoor : SagaBehavior
{
    [BlockCallable, BlockCategory("Gameplay"), BlockName("Use door"), ClientOnly]
    [RequiresCapability("Gameplay.World.FindEntity")]
    [RequiresCapability("Gameplay.Interaction.Request")]
    public void UseBlock() { }

    public override void OnStart()
    {
        if (World.Find("door").RequestUse()) Log.Info("Door:requested");
    }
}
)csharp";
    ASSERT_TRUE(CompileProject(root, source, "ClientUseProof"));
    WorldState state;
    WorldStateScriptWorld world(state);
    const auto player = state.CreateEntity();
    const auto old = state.CreateEntity();
    ASSERT_TRUE(state.DestroyEntity(old));
    const auto door = state.CreateEntity();
    ASSERT_EQ(door.id, old.id);
    const auto self = world.BindReplica(player, "player", "Player");
    ASSERT_NE(world.BindReplica(door, "door", "Door").value, 0u);
    const auto before = state.Hash();

    std::vector<uint8_t> frame;
    SagaEngine::Client::Gameplay::ZoneGameplaySession session([&](const auto& bytes) {
        frame = bytes;
        return true;
    });
    const auto grant = SagaEngine::Gameplay::GameplayBinding{{player.id, player.version}, 91}.Encode();
    SagaEngine::Networking::Packet packet;
    ASSERT_TRUE(SagaEngine::Networking::Packet::Deserialize(grant.data(), grant.size(), packet));
    ASSERT_TRUE(session.ReceiveBinding(packet));
    namespace Cmd = SagaEngine::Gameplay::Commands;
    world.SetUseRequestHandler([&](auto key) { return session.InteractWith(key, Cmd::InteractKind::UseObject); });

    std::vector<ScriptLogEvent> logs;
    CSharpScriptHost host(HostOptions(world, logs));
    ScriptPackageValidationOptions validation;
    validation.expectedPackageDestination = "client";
    ScriptLifecycleService service(host, {}, validation);
    SetGrantedCapabilities(root, {"Gameplay.World.FindEntity"});
    const auto denied = service.LoadPackage(MakePackageRequest(root));
    ASSERT_FALSE(denied.Succeeded());
    ASSERT_FALSE(denied.diagnostics.empty());
    EXPECT_EQ(denied.diagnostics.front().diagnostic.code.value, CapabilityGrantMissing);
    EXPECT_TRUE(frame.empty());

    SetGrantedCapabilities(root, {"Gameplay.World.FindEntity", "Gameplay.Interaction.Request"});
    const auto load = service.LoadPackage(MakePackageRequest(root));
    ASSERT_TRUE(load.Succeeded()) << DescribeDiagnostics(load.diagnostics);
    const auto behavior = service.CreateInstance(MakeInstanceRequest(
        load.package, "script://gameplay/use-door", "Game.UseDoor", self));
    ASSERT_TRUE(behavior.Succeeded()) << DescribeDiagnostics(behavior.diagnostics);
    const auto start = service.StartInstance(behavior.instance);
    ASSERT_TRUE(start.Succeeded()) << DescribeDiagnostics(start.diagnostics);
    ASSERT_TRUE(HasLog(logs, "Door:requested"));
    EXPECT_EQ(state.Hash(), before);
    constexpr auto header = SagaEngine::Networking::kServerPacketFrameHeaderSize;
    ASSERT_GT(frame.size(), header);
    EXPECT_EQ(frame[2], static_cast<uint8_t>(SagaEngine::Networking::PacketType::AuthorityRequest));
    Cmd::ByteReader reader(frame.data() + header, frame.size() - header);
    Cmd::Interact request;
    ASSERT_TRUE(Cmd::Interact::Decode(reader, request));
    EXPECT_EQ(request.kind, Cmd::InteractKind::UseObject);
    EXPECT_EQ(request.targetEntity, door.id);
    EXPECT_EQ(request.targetGeneration, door.version);
    EXPECT_EQ(request.sessionRevision, 91u);
    EXPECT_EQ(request.sequence, 1u);
}

TEST(CSharpGameplayProofTests, LoadSceneReachesTheRuntimeAndSharedValuesOutliveTheScene)
{
    const auto root = TempProjectRoot("saga_csharp_load_scene_proof");
    ASSERT_TRUE(CompileProject(root, R"csharp(
namespace Game;
using SagaEngine.Scripting;

[SagaScriptId("script://gameplay/goal")]
public sealed class Goal : SagaBehavior
{
    [BlockCallable, BlockCategory("Gameplay"), BlockName("Go"), ServerOnly]
    [RequiresCapability("Gameplay.World.LoadScene")]
    public void GoBlock() { }

    public override void OnStart()
    {
        Shared.Change("visits", 1);
        Log.Info("Visits:" + Shared.Get("visits"));
        Log.Info("Level2:" + World.LoadScene("Level2"));
        Log.Info("Level9:" + World.LoadScene("Level9"));
    }
}
)csharp", "LoadSceneProof"));
    SetGrantedCapabilities(root, {"Gameplay.World.LoadScene"});

    class ScenePort final : public ISagaScriptRuntimePort
    {
    public:
        ScriptHostOperationResult RequestExit(const ScriptStateContext&) override { return {}; }
        ScriptHostOperationResult LoadScene(const ScriptStateContext&, const std::string& scene) override
        {
            asked.push_back(scene);
            ScriptHostOperationResult result;
            result.succeeded = scene == "Level2";
            return result;
        }
        std::vector<std::string> asked;
    } port;
    WorldState firstState, secondState;
    WorldStateScriptWorld first(firstState), second(secondState);
    std::vector<ScriptLogEvent> logs;
    auto options = HostOptions(first, logs);
    options.runtimePort = &port;
    CSharpScriptHost host(options);
    ScriptPackageValidationOptions validation;
    validation.expectedPackageDestination = "server";
    ScriptLifecycleService service(host, {}, validation);
    const auto load = service.LoadPackage(MakePackageRequest(root));
    ASSERT_TRUE(load.Succeeded()) << DescribeDiagnostics(load.diagnostics);
    const auto start = [&]
    {
        const auto created = service.CreateInstance(
            MakeInstanceRequest(load.package, "script://gameplay/goal", "Game.Goal"));
        EXPECT_TRUE(created.Succeeded()) << DescribeDiagnostics(created.diagnostics);
        EXPECT_TRUE(service.StartInstance(created.instance).Succeeded());
        return created.instance;
    };

    const auto instance = start();
    EXPECT_EQ(port.asked, (std::vector<std::string>{"Level2", "Level9"}));
    EXPECT_TRUE(HasLog(logs, "Visits:1"));
    EXPECT_TRUE(HasLog(logs, "Level2:True"));
    EXPECT_TRUE(HasLog(logs, "Level9:False"));
    // A scene cannot change under a behavior that still runs.
    EXPECT_FALSE(host.BeginScene(&second));
    ASSERT_TRUE(service.DestroyInstance(instance).Succeeded());
    ASSERT_TRUE(host.BeginScene(&second));
    (void)start();
    EXPECT_TRUE(HasLog(logs, "Visits:2"));
}

TEST(CSharpGameplayProofTests, EditorlessCompiledScriptCanCreateEntityWhenGranted)
{
    EnsureTransformRegistered();
    const auto root = TempProjectRoot("saga_csharp_gameplay_create_proof");
    ASSERT_TRUE(CompileProject(root, CreateEntitySource(), "CreateGameplayProof"));
    SetGrantedCapabilities(
        root,
        {kCreateEntityCapability, kTransformReadCapability, kTransformWriteCapability});

    WorldState worldState;
    WorldStateScriptWorld scriptWorld(worldState);
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(scriptWorld, logs));
    ScriptPackageValidationOptions validationOptions;
    validationOptions.expectedPackageDestination = "server";
    ScriptLifecycleService service(host, {}, validationOptions);

    const auto load = service.LoadPackage(MakePackageRequest(root));
    ASSERT_TRUE(load.Succeeded()) << DescribeDiagnostics(load.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        load.package,
        kCreateScriptId,
        "Game.EditorlessCreateEntityScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    ASSERT_TRUE(service.StartInstance(instance.instance).Succeeded());

    const auto transformType = ComponentRegistry::Instance().GetId<TransformComponent>();
    const auto entities = worldState.Query({transformType});
    ASSERT_EQ(entities.size(), 1u);
    const auto* transform = worldState.GetComponent<TransformComponent>(entities[0]);
    ASSERT_NE(transform, nullptr);
    EXPECT_FLOAT_EQ(transform->transform.position.x, 7.0F);
    EXPECT_FLOAT_EQ(transform->transform.position.y, 8.0F);
    EXPECT_FLOAT_EQ(transform->transform.position.z, 9.0F);
    EXPECT_TRUE(HasLog(logs, "CreateProof:Position:7"));
}

TEST(CSharpGameplayProofTests, EditorlessCompiledScriptCreateEntityDeniedWithoutGrant)
{
    EnsureTransformRegistered();
    const auto root = TempProjectRoot("saga_csharp_gameplay_denied_proof");
    ASSERT_TRUE(CompileProject(root, CreateEntitySource(), "DeniedGameplayProof"));
    SetGrantedCapabilities(
        root,
        {kTransformReadCapability, kTransformWriteCapability});

    WorldState worldState;
    WorldStateScriptWorld scriptWorld(worldState);
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(scriptWorld, logs));
    ScriptPackageValidationOptions validationOptions;
    validationOptions.expectedPackageDestination = "server";
    ScriptLifecycleService service(host, {}, validationOptions);

    const auto load = service.LoadPackage(MakePackageRequest(root));

    ASSERT_FALSE(load.Succeeded());
    ASSERT_EQ(load.diagnostics.size(), 1u) << DescribeDiagnostics(load.diagnostics);
    EXPECT_EQ(load.diagnostics[0].diagnostic.code.value, CapabilityGrantMissing);
    EXPECT_EQ(load.diagnostics[0].metadata.at("capability"), kCreateEntityCapability);
    EXPECT_EQ(worldState.EntityCount(), 0u);
    EXPECT_TRUE(logs.empty());
}
