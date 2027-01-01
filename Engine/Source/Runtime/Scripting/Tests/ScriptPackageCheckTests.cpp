// SPDX-License-Identifier: MPL-2.0
/// @file ScriptPackageCheckTests.cpp
/// @brief Script lifecycle tests for the package checks: hashes, authority and
///        the capability manifest.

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
using SagaEngine::Scripting::ScriptHostDiagnostics::ArtifactHashMismatch;

using SagaEngine::Scripting::ScriptHostDiagnostics::CapabilityManifestInvalid;
using SagaEngine::Scripting::ScriptHostDiagnostics::CapabilityManifestMismatch;
using SagaEngine::Scripting::ScriptHostDiagnostics::CapabilityManifestMissing;
using SagaEngine::Scripting::ScriptHostDiagnostics::InvalidArtifactHash;

using SagaEngine::Scripting::ScriptHostDiagnostics::InvalidAuthority;
using SagaEngine::Scripting::ScriptHostDiagnostics::InvalidCapabilityMetadata;

constexpr const char* kDllArtifactSha256 =
    "0343b13708cd52d33ecbb1043b5ae145e73a532bdccf7de6925db5cce6054fd3";

[[nodiscard]] std::string Sha256Hash(const std::string& hex)
{
    return "sha256:" + hex;
}

} // namespace

TEST(ScriptLifecycleServiceTests, MissingArtifactHashDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto result = service.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_missing_hash",
        "server",
        "ServerOnly",
        ""));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, InvalidArtifactHash);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, ArtifactHashWithoutSha256PrefixDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto result = service.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_bad_hash_prefix",
        "server",
        "ServerOnly",
        "abc123"));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, InvalidArtifactHash);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, MalformedSha256ArtifactHashDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto result = service.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_malformed_sha256_hash",
        "server",
        "ServerOnly",
        "sha256:not-hex"));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, InvalidArtifactHash);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, ChangedAssemblyHashDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto request =
        MakeValidPackageRequest("saga_script_lifecycle_hash_mismatch");
    WriteFile(
        request.packageRoot / "Build" / "Artifacts" / "Scripts" /
            "Game.scripts.dll",
        "changed-dll");

    const auto result = service.LoadPackage(request);

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics[0].diagnostic.code.value,
        ArtifactHashMismatch);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, UppercaseArtifactHashIsAccepted)
{
    std::string uppercaseHash = kDllArtifactSha256;
    std::transform(
        uppercaseHash.begin(),
        uppercaseHash.end(),
        uppercaseHash.begin(),
        [](const unsigned char character) {
            return static_cast<char>(std::toupper(character));
        });

    MockScriptHost host;
    ScriptLifecycleService service(host);
    const auto manifestHash = Sha256Hash(uppercaseHash);

    const auto result = service.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_uppercase_hash",
        "server",
        "ServerOnly",
        manifestHash.c_str()));

    ASSERT_TRUE(result.Succeeded());
    EXPECT_EQ(host.loadPackageCallCount, 1u);
}

TEST(ScriptLifecycleServiceTests, MissingAuthorityDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto result = service.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_missing_authority",
        "server",
        ""));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, InvalidAuthority);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, ClientAuthorityInServerPackageDoesNotReachHost)
{
    MockScriptHost host;
    ScriptPackageValidationOptions options;
    options.expectedPackageDestination = "server";
    ScriptLifecycleService service(host, {}, options);

    const auto result = service.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_client_authority_in_server",
        "server",
        "ClientOnly"));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, InvalidAuthority);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, ServerAuthorityInClientPackageDoesNotReachHost)
{
    MockScriptHost host;
    ScriptPackageValidationOptions options;
    options.expectedPackageDestination = "client";
    ScriptLifecycleService service(host, {}, options);

    const auto result = service.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_server_authority_in_client",
        "client",
        "ServerOnly"));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, InvalidAuthority);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, MalformedCapabilityMetadataDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto result = service.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_malformed_capabilities",
        "server",
        "ServerOnly",
        kDllArtifactHash,
        "net10.0",
        "\"Gameplay.Inventory.Write\""));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics[0].diagnostic.code.value,
        InvalidCapabilityMetadata);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, MalformedCapabilityArrayDoesNotEmitGrantDiagnostics)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto request = MakeValidPackageRequest(
        "saga_script_lifecycle_malformed_capability_array");
    WriteFile(
        request.packageRoot / "Manifests" / "script_artifacts.json",
        ScriptArtifactManifestJson(
            "Build/Artifacts/Scripts/Game.scripts.dll",
            "Build/Artifacts/Scripts/Game.scripts.runtimeconfig.json",
            "server",
            "ServerOnly",
            kDllArtifactHash,
            "net10.0",
            "[123]",
            "[]"));

    const auto result = service.LoadPackage(request);

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics[0].diagnostic.code.value,
        InvalidCapabilityMetadata);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, MissingCapabilityManifestDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);
    const auto root = TempPackageRoot(
        "saga_script_lifecycle_missing_capability_manifest");
    WriteFile(
        root / "Manifests" / "script_artifacts.json",
        ScriptArtifactManifestJson());
    WriteFile(root / "Build" / "Artifacts" / "Scripts" / "Game.scripts.dll", "dll");
    WriteFile(
        root / "Build" / "Artifacts" / "Scripts" /
            "Game.scripts.runtimeconfig.json",
        R"({"runtimeOptions":{"tfm":"net10.0"}})");

    const auto result = service.LoadPackage(MakePackageRequest(root));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics[0].diagnostic.code.value,
        CapabilityManifestMissing);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, MalformedCapabilityManifestDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);
    const auto root = TempPackageRoot(
        "saga_script_lifecycle_malformed_capability_manifest");
    WriteFile(
        root / "Manifests" / "script_artifacts.json",
        ScriptArtifactManifestJson());
    WriteFile(
        root / "Manifests" / "script_capabilities.json",
        R"({"schemaVersion":1,"scripts":{}})");
    WriteFile(root / "Build" / "Artifacts" / "Scripts" / "Game.scripts.dll", "dll");
    WriteFile(
        root / "Build" / "Artifacts" / "Scripts" /
            "Game.scripts.runtimeconfig.json",
        R"({"runtimeOptions":{"tfm":"net10.0"}})");

    const auto result = service.LoadPackage(MakePackageRequest(root));

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics[0].diagnostic.code.value,
        CapabilityManifestInvalid);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, MissingCapabilityEntryDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto request =
        MakeValidPackageRequest("saga_script_lifecycle_missing_capability_entry");
    WriteFile(
        request.packageRoot / "Manifests" / "script_capabilities.json",
        ScriptCapabilityManifestJson("script://game/missing"));

    const auto result = service.LoadPackage(request);

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics[0].diagnostic.code.value,
        CapabilityManifestMismatch);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, DuplicateCapabilityEntriesDoNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto request =
        MakeValidPackageRequest("saga_script_lifecycle_duplicate_capability_entry");
    WriteFile(
        request.packageRoot / "Manifests" / "script_capabilities.json",
        "{\n"
        "  \"schemaVersion\": 1,\n"
        "  \"scripts\": [\n"
        "    {\n"
        "      \"scriptId\": \"script://game/player\",\n"
        "      \"authority\": \"ServerOnly\",\n"
        "      \"packageDestinationIntent\": \"server\",\n"
        "      \"requestedCapabilities\": [],\n"
        "      \"grantedCapabilities\": []\n"
        "    },\n"
        "    {\n"
        "      \"scriptId\": \"script://game/player\",\n"
        "      \"authority\": \"ServerOnly\",\n"
        "      \"packageDestinationIntent\": \"server\",\n"
        "      \"requestedCapabilities\": [],\n"
        "      \"grantedCapabilities\": []\n"
        "    }\n"
        "  ]\n"
        "}\n");

    const auto result = service.LoadPackage(request);

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics[0].diagnostic.code.value,
        CapabilityManifestMismatch);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, CapabilityAuthorityMismatchDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto request =
        MakeValidPackageRequest("saga_script_lifecycle_capability_authority_mismatch");
    WriteFile(
        request.packageRoot / "Manifests" / "script_capabilities.json",
        ScriptCapabilityManifestJson(
            "script://game/player",
            "server",
            "ClientOnly"));

    const auto result = service.LoadPackage(request);

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics[0].diagnostic.code.value,
        CapabilityManifestMismatch);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, CapabilityDestinationMismatchDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto request =
        MakeValidPackageRequest("saga_script_lifecycle_capability_destination_mismatch");
    WriteFile(
        request.packageRoot / "Manifests" / "script_capabilities.json",
        ScriptCapabilityManifestJson(
            "script://game/player",
            "client",
            "ServerOnly"));

    const auto result = service.LoadPackage(request);

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics[0].diagnostic.code.value,
        CapabilityManifestMismatch);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, RequestedCapabilityMismatchDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto request = MakeValidPackageRequest(
        "saga_script_lifecycle_requested_capability_mismatch",
        "server",
        "ServerOnly",
        kDllArtifactHash,
        "net10.0",
        "[\"Gameplay.Inventory.Write\"]");
    WriteFile(
        request.packageRoot / "Manifests" / "script_capabilities.json",
        ScriptCapabilityManifestJson());

    const auto result = service.LoadPackage(request);

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics[0].diagnostic.code.value,
        CapabilityManifestMismatch);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, GrantedCapabilityMismatchDoesNotReachHost)
{
    MockScriptHost host;
    ScriptLifecycleService service(host);

    const auto request = MakeValidPackageRequest(
        "saga_script_lifecycle_granted_capability_mismatch",
        "server",
        "ServerOnly",
        kDllArtifactHash,
        "net10.0",
        "[]",
        "[\"Gameplay.Inventory.Write\"]");
    WriteFile(
        request.packageRoot / "Manifests" / "script_capabilities.json",
        ScriptCapabilityManifestJson());

    const auto result = service.LoadPackage(request);

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(
        result.diagnostics[0].diagnostic.code.value,
        CapabilityManifestMismatch);
    EXPECT_EQ(host.loadPackageCallCount, 0u);
}

TEST(ScriptLifecycleServiceTests, SharedDestinationIsAcceptedForClientAndServer)
{
    MockScriptHost serverHost;
    ScriptPackageValidationOptions serverOptions;
    serverOptions.expectedPackageDestination = "server";
    ScriptLifecycleService serverService(serverHost, {}, serverOptions);

    const auto serverResult = serverService.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_shared_server",
        "shared",
        "SharedPure"));

    ASSERT_TRUE(serverResult.Succeeded());
    EXPECT_EQ(serverHost.loadPackageCallCount, 1u);

    MockScriptHost clientHost;
    ScriptPackageValidationOptions clientOptions;
    clientOptions.expectedPackageDestination = "client";
    ScriptLifecycleService clientService(clientHost, {}, clientOptions);

    const auto clientResult = clientService.LoadPackage(MakeValidPackageRequest(
        "saga_script_lifecycle_shared_client",
        "shared",
        "SharedPure"));

    ASSERT_TRUE(clientResult.Succeeded());
    EXPECT_EQ(clientHost.loadPackageCallCount, 1u);
}

TEST(ScriptLifecycleServiceTests, LifecycleFailureProducesDeterministicDiagnostic)
{
    MockScriptHost host;
    host.failingMethod = ScriptLifecycleMethod::OnStart;
    ScriptLifecycleService service(host);

    const auto result = service.StartInstance(ScriptInstanceHandle{7});

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, LifecycleFailed);
    ASSERT_EQ(host.lifecycleCalls.size(), 2u);
    EXPECT_EQ(host.lifecycleCalls[0].method, ScriptLifecycleMethod::OnCreate);
    EXPECT_EQ(host.lifecycleCalls[1].method, ScriptLifecycleMethod::OnStart);
}
