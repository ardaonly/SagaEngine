// SPDX-License-Identifier: MPL-2.0
/// @file ScriptLifecycleServiceTestsSupport.h
/// @brief The fixtures and helpers the tests split out of ScriptLifecycleServiceTests.cpp share.

#pragma once

#include <SagaEngine/Scripting/ScriptLifecycleService.hpp>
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

namespace ScriptLifecycleServiceTestsSupport
{

using SagaEngine::Scripting::ISagaScriptHost;
using SagaEngine::Scripting::ScriptClassId;
using SagaEngine::Scripting::ScriptDiagnostic;

using SagaEngine::Scripting::ScriptHostDiagnostics::ClassMissing;

using SagaEngine::Scripting::ScriptHostDiagnostics::LifecycleFailed;

using SagaEngine::Scripting::ScriptHostOperationResult;
using SagaEngine::Scripting::ScriptInstanceCreateResult;
using SagaEngine::Scripting::ScriptInstanceHandle;
using SagaEngine::Scripting::ScriptLifecycleInvocation;
using SagaEngine::Scripting::ScriptLifecycleMethod;
using SagaEngine::Scripting::ScriptLifecycleService;
using SagaEngine::Scripting::ScriptPackageValidationOptions;
using SagaEngine::Scripting::ScriptPackageHandle;
using SagaEngine::Scripting::ScriptPackageLoadRequest;
using SagaEngine::Scripting::ScriptPackageLoadResult;

/// Recorded lifecycle invocation for deterministic mock assertions.
struct RecordedLifecycleCall
{
    ScriptLifecycleMethod method = ScriptLifecycleMethod::OnCreate; ///< Called lifecycle method.
    ScriptInstanceHandle instance; ///< Target instance passed to the host.
    double deltaTimeSeconds = 0.0; ///< Delta time received by the host.
};

constexpr const char* kDllArtifactHash =
    "sha256:0343b13708cd52d33ecbb1043b5ae145e73a532bdccf7de6925db5cce6054fd3";

[[nodiscard]] inline ScriptDiagnostic MakeDiagnostic(
    std::string code,
    std::string title,
    std::string message)
{
    ScriptDiagnostic diagnostic;
    diagnostic.diagnostic.severity =
        SagaShared::Diagnostics::DiagnosticSeverity::Error;
    diagnostic.diagnostic.category =
        SagaShared::Diagnostics::DiagnosticCategory::Script;
    diagnostic.diagnostic.source =
        SagaShared::Diagnostics::DiagnosticSource::Runtime;
    diagnostic.diagnostic.code.value = std::move(code);
    diagnostic.diagnostic.title = std::move(title);
    diagnostic.diagnostic.message = std::move(message);
    return diagnostic;
}

/// Deterministic test host that simulates script package and lifecycle behavior.
class MockScriptHost final : public ISagaScriptHost
{
public:
    std::unordered_set<std::string> availableClasses; ///< Classes that can be instantiated.
    std::optional<ScriptLifecycleMethod> failingMethod; ///< Lifecycle method that should fail.
    std::vector<RecordedLifecycleCall> lifecycleCalls; ///< Ordered lifecycle calls received.
    std::size_t loadPackageCallCount = 0; ///< Number of package loads received.

    [[nodiscard]] ScriptPackageLoadResult LoadPackage(
        const ScriptPackageLoadRequest& request) override
    {
        ++loadPackageCallCount;
        lastLoadRequest = request;

        ScriptPackageLoadResult result;
        result.succeeded = true;
        result.package.value = nextPackageHandle_++;
        return result;
    }

    [[nodiscard]] ScriptInstanceCreateResult CreateInstance(
        const ScriptPackageHandle package,
        const ScriptClassId& classId) override
    {
        lastPackage = package;
        lastClassId = classId;

        ScriptInstanceCreateResult result;
        if (availableClasses.find(classId.value) == availableClasses.end())
        {
            result.succeeded = false;
            result.diagnostics.push_back(MakeDiagnostic(
                ClassMissing,
                "Script class not found",
                "The requested script class is not available in the loaded package."));
            result.diagnostics.front().scriptId = classId.value;
            return result;
        }

        result.succeeded = true;
        result.instance.value = nextInstanceHandle_++;
        return result;
    }

    [[nodiscard]] ScriptHostOperationResult InvokeLifecycle(
        const ScriptLifecycleInvocation& invocation) override
    {
        lifecycleCalls.push_back(RecordedLifecycleCall{
            invocation.method,
            invocation.instance,
            invocation.deltaTimeSeconds,
        });

        ScriptHostOperationResult result;
        if (failingMethod.has_value() && *failingMethod == invocation.method)
        {
            result.succeeded = false;
            result.diagnostics.push_back(MakeDiagnostic(
                LifecycleFailed,
                "Script lifecycle failed",
                "The mock script host failed the requested lifecycle method."));
            result.diagnostics.front().metadata["lifecycleMethod"] =
                std::string(SagaEngine::Scripting::ToString(invocation.method));
            return result;
        }

        result.succeeded = true;
        return result;
    }

    ScriptPackageLoadRequest lastLoadRequest; ///< Last package load request received.
    ScriptPackageHandle lastPackage;          ///< Last package handle passed to CreateInstance.
    ScriptClassId lastClassId;                ///< Last class id passed to CreateInstance.

private:
    std::uint64_t nextPackageHandle_ = 100;  ///< Deterministic package handle source.
    std::uint64_t nextInstanceHandle_ = 200; ///< Deterministic instance handle source.
};

inline void WriteFile(const std::filesystem::path& path, const std::string& contents)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path);
    output << contents;
}

[[nodiscard]] inline std::filesystem::path TempPackageRoot(const char* name)
{
    const auto root = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    return root;
}

[[nodiscard]] inline std::string ScriptArtifactManifestJson(
    const char* assemblyPath = "Build/Artifacts/Scripts/Game.scripts.dll",
    const char* runtimeConfigPath =
        "Build/Artifacts/Scripts/Game.scripts.runtimeconfig.json",
    const char* destination = "server",
    const char* authority = "ServerOnly",
    const char* hash = kDllArtifactHash,
    const char* targetFramework = "net10.0",
    const char* requestedCapabilities = "[]",
    const char* grantedCapabilities = "[]")
{
    std::ostringstream manifest;
    manifest
        << "{\n"
        << "  \"schemaVersion\": 1,\n"
        << "  \"toolName\": \"sagascript\",\n"
        << "  \"toolchainVersion\": \"0.0.8-dev\",\n"
        << "  \"targetFramework\": \"" << targetFramework << "\",\n"
        << "  \"sourceHash\": \"sha256:test\",\n"
        << "  \"artifacts\": [\n"
        << "    {\n"
        << "      \"artifactId\": \"artifact://scripts/game/player\",\n"
        << "      \"scriptId\": \"script://game/player\",\n"
        << "      \"assemblyPath\": \"" << assemblyPath << "\",\n"
        << "      \"runtimeConfigPath\": \"" << runtimeConfigPath << "\",\n"
        << "      \"hash\": \"" << hash << "\",\n"
        << "      \"authority\": \"" << authority << "\",\n"
        << "      \"packageDestinationIntent\": \"" << destination << "\",\n"
        << "      \"requestedCapabilities\": " << requestedCapabilities << ",\n"
        << "      \"grantedCapabilities\": " << grantedCapabilities << ",\n"
        << "      \"bindingIds\": [],\n"
        << "      \"sourceFiles\": []\n"
        << "    }\n"
        << "  ],\n"
        << "  \"diagnosticSummary\": {\n"
        << "    \"errorCount\": 0,\n"
        << "    \"warningCount\": 0,\n"
        << "    \"hasBlockingDiagnostics\": false\n"
        << "  }\n"
        << "}\n";
    return manifest.str();
}

[[nodiscard]] inline std::string ScriptCapabilityManifestJson(
    const char* scriptId = "script://game/player",
    const char* destination = "server",
    const char* authority = "ServerOnly",
    const char* requestedCapabilities = "[]",
    const char* grantedCapabilities = "[]")
{
    std::ostringstream manifest;
    manifest
        << "{\n"
        << "  \"schemaVersion\": 1,\n"
        << "  \"toolName\": \"sagascript\",\n"
        << "  \"toolchainVersion\": \"0.0.8-dev\",\n"
        << "  \"sourceHash\": \"sha256:test\",\n"
        << "  \"scripts\": [\n"
        << "    {\n"
        << "      \"scriptId\": \"" << scriptId << "\",\n"
        << "      \"authority\": \"" << authority << "\",\n"
        << "      \"packageDestinationIntent\": \"" << destination << "\",\n"
        << "      \"requestedCapabilities\": " << requestedCapabilities << ",\n"
        << "      \"grantedCapabilities\": " << grantedCapabilities << "\n"
        << "    }\n"
        << "  ],\n"
        << "  \"diagnosticSummary\": {\n"
        << "    \"errorCount\": 0,\n"
        << "    \"warningCount\": 0,\n"
        << "    \"hasBlockingDiagnostics\": false\n"
        << "  }\n"
        << "}\n";
    return manifest.str();
}

[[nodiscard]] inline ScriptPackageLoadRequest MakePackageRequest(
    const std::filesystem::path& packageRoot)
{
    ScriptPackageLoadRequest request;
    request.packageRoot = packageRoot;
    request.scriptArtifactManifest = "Manifests/script_artifacts.json";
    request.packageId = "test.package";
    return request;
}

[[nodiscard]] inline ScriptPackageLoadRequest MakeValidPackageRequest(
    const char* name,
    const char* destination = "server",
    const char* authority = "ServerOnly",
    const char* hash = kDllArtifactHash,
    const char* targetFramework = "net10.0",
    const char* requestedCapabilities = "[]",
    const char* grantedCapabilities = "[]")
{
    const auto root = TempPackageRoot(name);
    const char* capabilityAuthority =
        authority[0] == '\0' ? "ServerOnly" : authority;
    const char* capabilityRequested =
        requestedCapabilities[0] == '[' ? requestedCapabilities : "[]";
    const char* capabilityGranted =
        grantedCapabilities[0] == '[' ? grantedCapabilities : "[]";
    WriteFile(
        root / "Manifests" / "script_artifacts.json",
        ScriptArtifactManifestJson(
            "Build/Artifacts/Scripts/Game.scripts.dll",
            "Build/Artifacts/Scripts/Game.scripts.runtimeconfig.json",
            destination,
            authority,
            hash,
            targetFramework,
            requestedCapabilities,
            grantedCapabilities));
    WriteFile(
        root / "Manifests" / "script_capabilities.json",
        ScriptCapabilityManifestJson(
            "script://game/player",
            destination,
            capabilityAuthority,
            capabilityRequested,
            capabilityGranted));
    WriteFile(root / "Build" / "Artifacts" / "Scripts" / "Game.scripts.dll", "dll");
    WriteFile(
        root / "Build" / "Artifacts" / "Scripts" /
            "Game.scripts.runtimeconfig.json",
        R"({"runtimeOptions":{"tfm":"net10.0"}})");
    return MakePackageRequest(root);
}

} // namespace ScriptLifecycleServiceTestsSupport
