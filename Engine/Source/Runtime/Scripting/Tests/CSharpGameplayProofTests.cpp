// SPDX-License-Identifier: MPL-2.0
/// @file CSharpGameplayProofTests.cpp
/// @brief Editorless proof tests for CLI-compiled C# gameplay scripts.

#include <SagaEngine/Client/Gameplay/ZoneGameplaySession.h>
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

namespace
{

using SagaEngine::ECS::ComponentRegistry;
using SagaEngine::ECS::TransformComponent;
using SagaEngine::Scripting::CSharpScriptHost;
using SagaEngine::Scripting::CSharpScriptHostOptions;
using SagaEngine::Scripting::ISagaScriptRuntimePort;
using SagaEngine::Scripting::ScriptClassId;
using SagaEngine::Scripting::ScriptEntityHandle;
using SagaEngine::Scripting::ScriptHostDiagnostics::CapabilityGrantMissing;
using SagaEngine::Scripting::ScriptHostOperationResult;
using SagaEngine::Scripting::ScriptInstanceCreateRequest;
using SagaEngine::Scripting::ScriptInstanceHandle;
using SagaEngine::Scripting::ScriptLifecycleService;
using SagaEngine::Scripting::ScriptLogEvent;
using SagaEngine::Scripting::ScriptPackageLoadRequest;
using SagaEngine::Scripting::ScriptPackageValidationOptions;
using SagaEngine::Scripting::ScriptStateContext;
using SagaEngine::Scripting::WorldStateScriptWorld;
using SagaEngine::Simulation::WorldState;

constexpr const char* kCreateEntityCapability = "Gameplay.World.CreateEntity";
constexpr const char* kTransformReadCapability = "Gameplay.Transform.Read";
constexpr const char* kTransformWriteCapability = "Gameplay.Transform.Write";
constexpr const char* kSelfScriptId = "script://gameplay/editorless-proof";
constexpr const char* kCreateScriptId =
    "script://gameplay/editorless-create-entity-proof";

void WriteFile(const std::filesystem::path& path, const std::string& contents)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path);
    output << contents;
}
[[nodiscard]] std::string ReadFile(const std::filesystem::path& path)
{
    std::ifstream input(path);
    std::ostringstream output;
    output << input.rdbuf();
    return output.str();
}

[[nodiscard]] std::filesystem::path TempProjectRoot(const char* name)
{
    const auto root = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "Scripts");
    WriteFile(root / "GameplayProof.sagaproj",
              R"({"schemaVersion":0,"projectId":"gameplay-proof","displayName":"Gameplay Proof"})");
    return root;
}

void SetEnvironment(const char* name, const std::filesystem::path& value)
{
#if defined(_WIN32)
    _putenv_s(name, value.string().c_str());
#else
    setenv(name, value.string().c_str(), 1);
#endif
}

void SetEnvironment(const char* name, const char* value)
{
#if defined(_WIN32)
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

void SetEnvironment(const char* name, const std::string& value)
{
    SetEnvironment(name, value.c_str());
}

[[nodiscard]] std::string ShellQuote(std::string_view value)
{
#if defined(_WIN32)
    std::string quoted = "\"";
    for (const char character : value)
    {
        if (character == '"')
        {
            quoted += "\\\"";
        }
        else
        {
            quoted.push_back(character);
        }
    }
    quoted.push_back('"');
    return quoted;
#else
    std::string quoted = "'";
    for (const char character : value)
    {
        if (character == '\'')
        {
            quoted += "'\\''";
        }
        else
        {
            quoted.push_back(character);
        }
    }
    quoted.push_back('\'');
    return quoted;
#endif
}

[[nodiscard]] std::string ShellQuote(const std::filesystem::path& path)
{
    const auto value = path.string();
    return ShellQuote(std::string_view(value));
}

[[nodiscard]] int RunCommand(const std::string& command)
{
#if defined(_WIN32)
    // cmd.exe drops the first and last quote of a command that starts with
    // one, so wrap the whole line in an extra pair.
    return std::system(("\"" + command + "\"").c_str());
#else
    const int status = std::system(command.c_str());
    if (status == -1)
    {
        return status;
    }
    if (WIFEXITED(status))
    {
        return WEXITSTATUS(status);
    }
    return status;
#endif
}

[[nodiscard]] std::filesystem::path SagaScriptExecutable()
{
#if defined(_WIN32)
    constexpr const char* kWrapper = "sagascript.cmd";
#else
    constexpr const char* kWrapper = "sagascript";
#endif
    return std::filesystem::path(SAGA_SOURCE_ROOT) / "Tools" / "SagaScript" / kWrapper;
}

[[nodiscard]] std::filesystem::path RuntimeBridgeAssembly()
{
    return std::filesystem::path(SAGA_SCRIPT_RUNTIME_BRIDGE_ASSEMBLY);
}

[[nodiscard]] std::filesystem::path DotnetExecutable()
{
    return std::filesystem::path(SAGA_DOTNET_EXECUTABLE);
}

[[nodiscard]] CSharpScriptHostOptions HostOptions(
    WorldStateScriptWorld& world,
    std::vector<ScriptLogEvent>& logs)
{
    CSharpScriptHostOptions options;
    options.runtimeBridgeAssembly = RuntimeBridgeAssembly();
    options.dotnetRoot = std::filesystem::path(SAGA_DOTNET_ROOT);
    options.world = &world;
    options.logSink = [&logs](const ScriptLogEvent& event)
    {
        logs.push_back(event);
    };
    return options;
}

[[nodiscard]] ScriptPackageLoadRequest MakePackageRequest(
    const std::filesystem::path& root)
{
    ScriptPackageLoadRequest request;
    request.packageRoot = root;
    request.scriptArtifactManifest = "Build/Manifests/script_artifacts.json";
    request.packageId = "editorless.gameplay.proof";
    return request;
}

[[nodiscard]] std::string DescribeDiagnostics(
    const std::vector<SagaEngine::Scripting::ScriptDiagnostic>& diagnostics)
{
    std::ostringstream output;
    for (const auto& diagnostic : diagnostics)
    {
        output << diagnostic.diagnostic.code.value << ": "
               << diagnostic.diagnostic.message;
        for (const auto& [key, value] : diagnostic.metadata)
        {
            output << " " << key << "=" << value;
        }
        output << "\n";
    }
    return output.str();
}

[[nodiscard]] nlohmann::json JsonStringArray(
    const std::vector<std::string>& values)
{
    nlohmann::json array = nlohmann::json::array();
    for (const auto& value : values)
    {
        array.push_back(value);
    }
    return array;
}

void WriteJson(const std::filesystem::path& path, const nlohmann::json& value)
{
    std::ofstream output(path);
    output << value.dump(2) << "\n";
}

[[nodiscard]] nlohmann::json ReadJson(const std::filesystem::path& path)
{
    std::ifstream input(path);
    nlohmann::json value;
    input >> value;
    return value;
}

void SetGrantedCapabilities(
    const std::filesystem::path& root,
    const std::vector<std::string>& grants,
    std::string_view scriptId = {})
{
    const auto granted = JsonStringArray(grants);

    const auto artifactsPath =
        root / "Build" / "Manifests" / "script_artifacts.json";
    auto artifacts = ReadJson(artifactsPath);
    for (auto& artifact : artifacts["artifacts"])
    {
        if (scriptId.empty() || artifact.at("scriptId").get<std::string>() == scriptId)
            artifact["grantedCapabilities"] = granted;
    }
    WriteJson(artifactsPath, artifacts);

    const auto capabilitiesPath =
        root / "Build" / "Manifests" / "script_capabilities.json";
    auto capabilities = ReadJson(capabilitiesPath);
    for (auto& script : capabilities["scripts"])
    {
        if (scriptId.empty() || script.at("scriptId").get<std::string>() == scriptId)
            script["grantedCapabilities"] = granted;
    }
    WriteJson(capabilitiesPath, capabilities);
}

void ConfigureDotnetEnvironment()
{
    SetEnvironment("SAGASCRIPT_RUNTIME_BRIDGE_ASSEMBLY", RuntimeBridgeAssembly());
#if defined(SAGA_MANAGED_TOOL_STAGE)
    // The wrapper's default stage path assumes another build folder layout.
    SetEnvironment("SAGA_MANAGED_TOOL_STAGE", std::filesystem::path(SAGA_MANAGED_TOOL_STAGE));
#endif
    SetEnvironment("DOTNET_ROOT", std::filesystem::path(SAGA_DOTNET_ROOT));
    SetEnvironment("DOTNET_CLI_HOME", "/tmp/sagascript-dotnet-home-native");
    SetEnvironment("NUGET_PACKAGES", std::filesystem::path(SAGA_NUGET_PACKAGES));
    SetEnvironment("DOTNET_CLI_TELEMETRY_OPTOUT", "1");

    const auto dotnetDirectory = DotnetExecutable().parent_path().string();
    const char* currentPath = std::getenv("PATH");
#if defined(_WIN32)
    constexpr const char* kPathSeparator = ";";
#else
    constexpr const char* kPathSeparator = ":";
#endif
    SetEnvironment(
        "PATH",
        dotnetDirectory + kPathSeparator +
            (currentPath == nullptr ? "" : currentPath));
}

[[nodiscard]] bool CompileProjectSources(
    const std::filesystem::path& root,
    const char* assemblyName)
{
    ConfigureDotnetEnvironment();

    const auto manifests = root / "Build" / "Manifests";
    const auto artifacts = root / "Build" / "Artifacts" / "Scripts";
    const auto diagnostics =
        root / "Build" / "Reports" / "sagascript_diagnostics.json";
    const auto stdoutPath = root / "Build" / "Reports" / "sagascript.stdout";
    const auto stderrPath = root / "Build" / "Reports" / "sagascript.stderr";
    std::filesystem::create_directories(stdoutPath.parent_path());

    const std::string command =
        ShellQuote(SagaScriptExecutable()) +
        " compile --source " + ShellQuote(root / "Scripts") +
        " --out " + ShellQuote(manifests) +
        " --artifacts-out " + ShellQuote(artifacts) +
        " --project-root " + ShellQuote(root) +
        " --diagnostics " + ShellQuote(diagnostics) +
        " --assembly-name " + ShellQuote(std::string_view(assemblyName)) +
        " --json > " + ShellQuote(stdoutPath) +
        " 2> " + ShellQuote(stderrPath);

    const auto exitCode = RunCommand(command);
    if (exitCode != 0)
    {
        ADD_FAILURE()
            << "stdout:\n" << ReadFile(stdoutPath)
            << "\nstderr:\n" << ReadFile(stderrPath)
            << "\ndiagnostics:\n" << ReadFile(diagnostics);
        return false;
    }

    return true;
}

[[nodiscard]] bool CompileProject(
    const std::filesystem::path& root,
    const std::string& source,
    const char* assemblyName)
{
    WriteFile(root / "Scripts" / "GameplayProof.cs", source);
    return CompileProjectSources(root, assemblyName);
}


void EnsureTransformRegistered()
{
    auto& registry = ComponentRegistry::Instance();
    if (!registry.IsRegistered<TransformComponent>())
    {
        registry.Register<TransformComponent>(TransformComponent::kTypeId, "TransformComponent");
    }
}

[[nodiscard]] ScriptInstanceCreateRequest MakeInstanceRequest(
    const SagaEngine::Scripting::ScriptPackageHandle package,
    const char* scriptId,
    const char* classId,
    const ScriptEntityHandle self = {})
{
    ScriptInstanceCreateRequest request;
    request.package = package;
    request.scriptId = scriptId;
    request.classId = ScriptClassId{classId};
    request.selfEntity = self;
    return request;
}

[[nodiscard]] bool HasLog(
    const std::vector<ScriptLogEvent>& logs,
    std::string_view message)
{
    return std::any_of(
        logs.begin(),
        logs.end(),
        [message](const ScriptLogEvent& event)
        {
            return event.message == message;
        });
}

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
