// SPDX-License-Identifier: MPL-2.0
/// @file CSharpGameplayProofTestsSupport.h
/// @brief The fixtures and helpers the tests split out of CSharpGameplayProofTests.cpp share.

#pragma once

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
#include <sys/wait.h>

namespace CSharpGameplayProofTestsSupport
{

using SagaEngine::ECS::ComponentRegistry;
using SagaEngine::ECS::TransformComponent;
using SagaEngine::Scripting::CSharpScriptHost;
using SagaEngine::Scripting::CSharpScriptHostOptions;

using SagaEngine::Scripting::ScriptClassId;
using SagaEngine::Scripting::ScriptEntityHandle;

using SagaEngine::Scripting::ScriptInstanceCreateRequest;
using SagaEngine::Scripting::ScriptInstanceHandle;
using SagaEngine::Scripting::ScriptLifecycleService;
using SagaEngine::Scripting::ScriptLogEvent;
using SagaEngine::Scripting::ScriptPackageLoadRequest;
using SagaEngine::Scripting::ScriptPackageValidationOptions;

using SagaEngine::Scripting::WorldStateScriptWorld;
using SagaEngine::Simulation::WorldState;

constexpr const char* kTransformReadCapability = "Gameplay.Transform.Read";
constexpr const char* kTransformWriteCapability = "Gameplay.Transform.Write";

inline void WriteFile(const std::filesystem::path& path, const std::string& contents)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path);
    output << contents;
}
[[nodiscard]] inline std::string ReadFile(const std::filesystem::path& path)
{
    std::ifstream input(path);
    std::ostringstream output;
    output << input.rdbuf();
    return output.str();
}

[[nodiscard]] inline std::filesystem::path TempProjectRoot(const char* name)
{
    const auto root = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "Scripts");
    WriteFile(root / "GameplayProof.sagaproj",
              R"({"schemaVersion":0,"projectId":"gameplay-proof","displayName":"Gameplay Proof"})");
    return root;
}

inline void SetEnvironment(const char* name, const std::filesystem::path& value)
{
#if defined(_WIN32)
    _putenv_s(name, value.string().c_str());
#else
    setenv(name, value.string().c_str(), 1);
#endif
}

inline void SetEnvironment(const char* name, const char* value)
{
#if defined(_WIN32)
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

inline void SetEnvironment(const char* name, const std::string& value)
{
    SetEnvironment(name, value.c_str());
}

[[nodiscard]] inline std::string ShellQuote(std::string_view value)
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

[[nodiscard]] inline std::string ShellQuote(const std::filesystem::path& path)
{
    const auto value = path.string();
    return ShellQuote(std::string_view(value));
}

[[nodiscard]] inline int RunCommand(const std::string& command)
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

[[nodiscard]] inline std::filesystem::path SagaScriptExecutable()
{
#if defined(_WIN32)
    constexpr const char* kWrapper = "sagascript.cmd";
#else
    constexpr const char* kWrapper = "sagascript";
#endif
    return std::filesystem::path(SAGA_SOURCE_ROOT) / "Tools" / "SagaScript" / kWrapper;
}

[[nodiscard]] inline std::filesystem::path RuntimeBridgeAssembly()
{
    return std::filesystem::path(SAGA_SCRIPT_RUNTIME_BRIDGE_ASSEMBLY);
}

[[nodiscard]] inline std::filesystem::path DotnetExecutable()
{
    return std::filesystem::path(SAGA_DOTNET_EXECUTABLE);
}

[[nodiscard]] inline CSharpScriptHostOptions HostOptions(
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

[[nodiscard]] inline ScriptPackageLoadRequest MakePackageRequest(
    const std::filesystem::path& root)
{
    ScriptPackageLoadRequest request;
    request.packageRoot = root;
    request.scriptArtifactManifest = "Build/Manifests/script_artifacts.json";
    request.packageId = "editorless.gameplay.proof";
    return request;
}

[[nodiscard]] inline std::string DescribeDiagnostics(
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

[[nodiscard]] inline nlohmann::json JsonStringArray(
    const std::vector<std::string>& values)
{
    nlohmann::json array = nlohmann::json::array();
    for (const auto& value : values)
    {
        array.push_back(value);
    }
    return array;
}

inline void WriteJson(const std::filesystem::path& path, const nlohmann::json& value)
{
    std::ofstream output(path);
    output << value.dump(2) << "\n";
}

[[nodiscard]] inline nlohmann::json ReadJson(const std::filesystem::path& path)
{
    std::ifstream input(path);
    nlohmann::json value;
    input >> value;
    return value;
}

inline void SetGrantedCapabilities(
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

inline void ConfigureDotnetEnvironment()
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

[[nodiscard]] inline bool CompileProjectSources(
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

[[nodiscard]] inline bool CompileProject(
    const std::filesystem::path& root,
    const std::string& source,
    const char* assemblyName)
{
    WriteFile(root / "Scripts" / "GameplayProof.cs", source);
    return CompileProjectSources(root, assemblyName);
}


inline void EnsureTransformRegistered()
{
    auto& registry = ComponentRegistry::Instance();
    if (!registry.IsRegistered<TransformComponent>())
    {
        registry.Register<TransformComponent>(TransformComponent::kTypeId, "TransformComponent");
    }
}

[[nodiscard]] inline ScriptInstanceCreateRequest MakeInstanceRequest(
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

[[nodiscard]] inline bool HasLog(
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

} // namespace CSharpGameplayProofTestsSupport
