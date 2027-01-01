// SPDX-License-Identifier: MPL-2.0
/// @file ScriptLifecycleServiceTests.cpp
/// @brief Unit tests for editor-independent SagaScript lifecycle hosting.

#include <SagaEngine/Scripting/ScriptLifecycleService.hpp>
#include "ScriptLifecycleServiceTestsSupport.h"

#include "SagaShared/Diagnostics/DiagnosticCategory.hpp"
#include "SagaShared/Diagnostics/DiagnosticSeverity.hpp"
#include "SagaShared/Diagnostics/DiagnosticSource.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>
using namespace ScriptLifecycleServiceTestsSupport;

namespace
{
using SagaEngine::Scripting::ScriptHostDiagnostics::ArtifactMissing;
using SagaEngine::Scripting::ScriptHostDiagnostics::CapabilityGrantMissing;
using SagaEngine::Scripting::ScriptHostDiagnostics::CapabilityGrantUnexpected;

using SagaEngine::Scripting::ScriptHostDiagnostics::InvalidArtifactPath;

using SagaEngine::Scripting::ScriptHostDiagnostics::InvalidInstanceHandle;

using SagaEngine::Scripting::ScriptHostDiagnostics::ManifestMissing;
using SagaEngine::Scripting::ScriptHostDiagnostics::PackageDestinationMismatch;
using SagaEngine::Scripting::ScriptHostDiagnostics::UnsupportedTargetFramework;

[[nodiscard]] std::string ReadText(const std::filesystem::path& path)
{
    std::ifstream input(path);
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

[[nodiscard]] bool ContainsForbiddenToken(const std::string& text)
{
    const std::vector<std::string> forbidden = {
        "SagaEditor",
        "Editor/",
        "Qt",
        "CoreCLR",
        "hostfxr",
        "nethost",
        "Roslyn",
        "Microsoft.CodeAnalysis",
    };

    return std::any_of(
        forbidden.begin(),
        forbidden.end(),
        [&text](const std::string& token) {
            return text.find(token) != std::string::npos;
        });
}

} // namespace

TEST(ScriptLifecycleServiceTests, LifecycleOrderIsDeterministic)
{
    MockScriptHost host;
    host.availableClasses.insert("Game.PlayerController");
    ScriptLifecycleService service(host);

    const auto package = service.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_order"));
    ASSERT_TRUE(package.Succeeded());

    const auto instance =
        service.CreateInstance(package.package, ScriptClassId{"Game.PlayerController"});
    ASSERT_TRUE(instance.Succeeded());

    EXPECT_TRUE(service.StartInstance(instance.instance).Succeeded());
    EXPECT_TRUE(service.UpdateInstance(instance.instance, 0.016).Succeeded());
    EXPECT_TRUE(service.DestroyInstance(instance.instance).Succeeded());

    ASSERT_EQ(host.lifecycleCalls.size(), 4u);
    EXPECT_EQ(host.lifecycleCalls[0].method, ScriptLifecycleMethod::OnCreate);
    EXPECT_EQ(host.lifecycleCalls[1].method, ScriptLifecycleMethod::OnStart);
    EXPECT_EQ(host.lifecycleCalls[2].method, ScriptLifecycleMethod::OnUpdate);
    EXPECT_EQ(host.lifecycleCalls[3].method, ScriptLifecycleMethod::OnDestroy);
}

TEST(ScriptLifecycleServiceTests, OnUpdateReceivesDeltaTime)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    ASSERT_TRUE(service.UpdateInstance(ScriptInstanceHandle{42}, 0.033).Succeeded());

    ASSERT_EQ(host.lifecycleCalls.size(), 1u);
    EXPECT_EQ(host.lifecycleCalls[0].method, ScriptLifecycleMethod::OnUpdate);
    EXPECT_DOUBLE_EQ(host.lifecycleCalls[0].deltaTimeSeconds, 0.033);
}

TEST(ScriptLifecycleServiceTests, MissingClassProducesDeterministicDiagnostic)
{
    MockScriptHost host;
    std::vector<ScriptDiagnostic> diagnostics;
    ScriptLifecycleService service(
        host,
        [&diagnostics](const ScriptDiagnostic& diagnostic) {
            diagnostics.push_back(diagnostic);
        });

    const auto package = service.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_missing_class"));
    ASSERT_TRUE(package.Succeeded());

    const auto instance =
        service.CreateInstance(package.package, ScriptClassId{"Game.Missing"});

    ASSERT_FALSE(instance.Succeeded());
    ASSERT_EQ(instance.diagnostics.size(), 1u);
    EXPECT_EQ(instance.diagnostics[0].diagnostic.code.value, ClassMissing);
    ASSERT_EQ(diagnostics.size(), 1u);
    EXPECT_EQ(diagnostics[0].diagnostic.code.value, ClassMissing);
}

TEST(ScriptLifecycleServiceTests, ValidPackageLoadReachesHost)
{
    MockScriptHost host;
    ScriptPackageValidationOptions options;
    options.expectedPackageDestination = "server";
    ScriptLifecycleService service(host, {}, options);

    const auto request =
        MakeValidPackageRequest("saga_script_lifecycle_valid_package");
    const auto result = service.LoadPackage(request);

    ASSERT_TRUE(result.Succeeded());
    EXPECT_TRUE(result.package.IsValid());
    EXPECT_EQ(host.loadPackageCallCount, 1u);
    EXPECT_EQ(host.lastLoadRequest.packageRoot, request.packageRoot);
}

TEST(ScriptLifecycleServiceTests, EmptyCapabilityGrantsReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto result = service.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_empty_capability_grants",
        "server",
        "ServerOnly",
        kDllArtifactHash,
        "net10.0",
        "[]",
        "[]"));

    ASSERT_TRUE(result.Succeeded());
    EXPECT_EQ(host.loadPackageCallCount, 1u);
}

TEST(ScriptLifecycleServiceTests, ExactCapabilityGrantsReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto result = service.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_exact_capability_grants",
        "server",
        "ServerOnly",
        kDllArtifactHash,
        "net10.0",
        "[\"Gameplay.Inventory.Write\"]",
        "[\"Gameplay.Inventory.Write\"]"));

    ASSERT_TRUE(result.Succeeded());
    EXPECT_EQ(host.loadPackageCallCount, 1u);
}

TEST(ScriptLifecycleServiceTests, MissingCapabilityGrantDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto result = service.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_missing_capability_grant",
        "server",
        "ServerOnly",
        kDllArtifactHash,
        "net10.0",
        "[\"Gameplay.Inventory.Write\"]",
        "[]"));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics[0].diagnostic.code.value,
        CapabilityGrantMissing);
    EXPECT_EQ(
        result.diagnostics[0].metadata.at("capability"),
        "Gameplay.Inventory.Write");
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, UnexpectedCapabilityGrantDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto result = service.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_unexpected_capability_grant",
        "server",
        "ServerOnly",
        kDllArtifactHash,
        "net10.0",
        "[]",
        "[\"Gameplay.Inventory.Write\"]"));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics[0].diagnostic.code.value,
        CapabilityGrantUnexpected);
    EXPECT_EQ(
        result.diagnostics[0].metadata.at("capability"),
        "Gameplay.Inventory.Write");
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, MultipleCapabilityGrantFailuresAreDeterministic)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto result = service.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_multiple_capability_grant_failures",
        "server",
        "ServerOnly",
        kDllArtifactHash,
        "net10.0",
        "[\"Gameplay.Quest.Read\",\"Gameplay.Inventory.Write\"]",
        "[\"Gameplay.World.Time.Read\",\"Gameplay.Inventory.Read\"]"));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 4u);
    EXPECT_EQ(
        result.diagnostics[0].diagnostic.code.value,
        CapabilityGrantMissing);
    EXPECT_EQ(
        result.diagnostics[0].metadata.at("capability"),
        "Gameplay.Inventory.Write");
    EXPECT_EQ(
        result.diagnostics[1].diagnostic.code.value,
        CapabilityGrantMissing);
    EXPECT_EQ(
        result.diagnostics[1].metadata.at("capability"),
        "Gameplay.Quest.Read");
    EXPECT_EQ(
        result.diagnostics[2].diagnostic.code.value,
        CapabilityGrantUnexpected);
    EXPECT_EQ(
        result.diagnostics[2].metadata.at("capability"),
        "Gameplay.Inventory.Read");
    EXPECT_EQ(
        result.diagnostics[3].diagnostic.code.value,
        CapabilityGrantUnexpected);
    EXPECT_EQ(
        result.diagnostics[3].metadata.at("capability"),
        "Gameplay.World.Time.Read");
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, MissingManifestDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);
    const auto request = MakePackageRequest(
        TempPackageRoot("saga_script_lifecycle_missing_manifest"));

    const auto result = service.LoadPackage(request);

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, ManifestMissing);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, MissingScriptAssemblyDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);
    const auto root = TempPackageRoot("saga_script_lifecycle_missing_assembly");
    WriteFile(
        root / "Manifests" / "script_artifacts.json",
        ScriptArtifactManifestJson());
    WriteFile(
        root / "Manifests" / "script_capabilities.json",
        ScriptCapabilityManifestJson());
    WriteFile(
        root / "Build" / "Artifacts" / "Scripts" /
            "Game.scripts.runtimeconfig.json",
        R"({"runtimeOptions":{"tfm":"net10.0"}})");

    const auto result = service.LoadPackage(MakePackageRequest(root));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, ArtifactMissing);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, EscapingArtifactPathDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);
    const auto root = TempPackageRoot("saga_script_lifecycle_escaping_path");
    WriteFile(
        root / "Manifests" / "script_artifacts.json",
        ScriptArtifactManifestJson(
            "../outside/Game.scripts.dll",
            "Build/Artifacts/Scripts/Game.scripts.runtimeconfig.json"));
    WriteFile(
        root / "Manifests" / "script_capabilities.json",
        ScriptCapabilityManifestJson());
    WriteFile(
        root / "Build" / "Artifacts" / "Scripts" /
            "Game.scripts.runtimeconfig.json",
        R"({"runtimeOptions":{"tfm":"net10.0"}})");

    const auto result = service.LoadPackage(MakePackageRequest(root));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, InvalidArtifactPath);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, PackageDestinationMismatchDoesNotReachHost)
{
    MockScriptHost host;
    ScriptPackageValidationOptions options;
    options.expectedPackageDestination = "server";
    ScriptLifecycleService service(host, {}, options);

    const auto result = service.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_destination_mismatch",
        "client"));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics[0].diagnostic.code.value,
        PackageDestinationMismatch);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, UnsupportedTargetFrameworkDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto result = service.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_unsupported_tfm",
        "server",
        "ServerOnly",
        kDllArtifactHash,
        "net8.0"));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics[0].diagnostic.code.value,
        UnsupportedTargetFramework);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, InvalidInstanceHandleIsRejectedSafely)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto result = service.UpdateInstance(ScriptInstanceHandle{}, 1.0);

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, InvalidInstanceHandle);
    EXPECT_TRUE(host.lifecycleCalls.empty());
}

TEST(ScriptLifecycleServiceTests, EngineScriptingBoundaryHasNoEditorOrRuntimeHostDependency)
{
    const auto root = std::filesystem::path(SAGA_SOURCE_ROOT);
    const std::vector<std::filesystem::path> files = {
        root / "Engine" / "Source" / "Runtime" / "Scripting" / "Public" / "SagaEngine" / "Scripting" /
            "ISagaScriptHost.hpp",
        root / "Engine" / "Source" / "Runtime" / "Scripting" / "Public" / "SagaEngine" / "Scripting" /
            "ScriptLifecycleService.hpp",
        root / "Engine" / "Source" / "Runtime" / "Scripting" / "Private" / "SagaEngine" / "Scripting" /
            "ScriptLifecycleService.cpp",
        root / "Engine" / "Source" / "Runtime" / "Scripting" / "Public" / "SagaEngine" / "Scripting" /
            "ScriptPackageValidator.hpp",
        root / "Engine" / "Source" / "Runtime" / "Scripting" / "Private" / "SagaEngine" / "Scripting" /
            "ScriptPackageValidator.cpp",
    };

    for (const auto& file : files)
    {
        ASSERT_TRUE(std::filesystem::exists(file)) << file.generic_string();
        EXPECT_FALSE(ContainsForbiddenToken(ReadText(file)))
            << "Forbidden dependency token found in " << file.generic_string();
    }
}
